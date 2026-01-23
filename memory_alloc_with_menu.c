#include <ncurses.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <string.h>
#include <time.h>
#include <errno.h>

// Linked list node for storing PIDs
typedef struct pid_node {
    pid_t pid;
    struct pid_node *next;
} pid_node_t;

pid_node_t *pid_list = NULL;
volatile sig_atomic_t child_should_exit = 0;

// Signal handler for child processes
void child_signal_handler(int sig) {
    if (sig == SIGUSR1) {
        child_should_exit = 1;
    }
}

// Function to add PID to linked list
void add_pid(pid_t pid) {
    pid_node_t *new_node = malloc(sizeof(pid_node_t));
    if (new_node) {
        new_node->pid = pid;
        new_node->next = pid_list;
        pid_list = new_node;
    }
}

// Function to terminate all child processes and clean up
void cleanup_processes() {
    pid_node_t *current = pid_list;
    while (current) {
        // Send SIGUSR1 to tell child to exit gracefully
        kill(current->pid, SIGUSR1);
        current = current->next;
    }
    
    // Wait for all children to terminate
    int status;
    while (waitpid(-1, &status, WNOHANG) > 0);
    
    // If any children are still running after a short delay, force kill them
    usleep(500000); // Wait 500ms
    
    current = pid_list;
    while (current) {
        // Check if process is still alive
        if (kill(current->pid, 0) == 0 || errno == EPERM) {
            // Process exists, send SIGTERM as backup
            kill(current->pid, SIGTERM);
        }
        current = current->next;
    }
    
    // Final wait
    while (waitpid(-1, &status, WNOHANG) > 0);
    
    // Free the linked list
    while (pid_list) {
        pid_node_t *temp = pid_list;
        pid_list = pid_list->next;
        free(temp);
    }
}

// Child process function
void child_process(size_t total_mb) {
    const size_t increment_mb = 10;
    const size_t increment_bytes = increment_mb * 1024 * 1024;
    size_t allocated = 0;
    int null_count = 0;
    void **blocks = NULL;
    size_t block_count = 0;
    
    // Set up signal handler for graceful exit
    struct sigaction sa;
    sa.sa_handler = child_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGUSR1, &sa, NULL);
    
    // Block SIGUSR1 initially so we can use sigwaitinfo
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigprocmask(SIG_BLOCK, &set, NULL);
    
    // Allocate memory in increments until target reached or failure condition met
    while (allocated < total_mb * 1024 * 1024 && null_count < 10 && !child_should_exit) {
        void *block = malloc(increment_bytes);
        if (block == NULL) {
            null_count++;
            // Sleep for 100ms, but check for exit signal during sleep
            struct timespec ts = {0, 100000000}; // 100ms in nanoseconds
            while (ts.tv_sec > 0 || ts.tv_nsec > 0) {
                if (child_should_exit) break;
                struct timespec remaining;
                if (nanosleep(&ts, &remaining) == 0) {
                    break;
                }
                ts = remaining;
            }
            continue;
        }
        
        // Reset null counter on successful allocation
        null_count = 0;
        allocated += increment_bytes;
        
        // Store the pointer so we don't lose it
        void **temp = realloc(blocks, (block_count + 1) * sizeof(void*));
        if (temp) {
            blocks = temp;
            blocks[block_count] = block;
            block_count++;
        } else {
            free(block);
            null_count++;
        }
        
        // Sleep for 100ms, but check for exit signal
        struct timespec ts = {0, 100000000}; // 100ms
        while (ts.tv_sec > 0 || ts.tv_nsec > 0) {
            if (child_should_exit) break;
            struct timespec remaining;
            if (nanosleep(&ts, &remaining) == 0) {
                break;
            }
            ts = remaining;
        }
    }
    
    // Now wait for SIGUSR1 signal to exit
    // But first, check if we should already exit
    if (!child_should_exit) {
        // Wait for the signal
        int sig;
        sigwait(&set, &sig);
    }
    
    // Clean up allocated memory before exiting
    for (size_t i = 0; i < block_count; i++) {
        free(blocks[i]);
    }
    free(blocks);
    exit(0);
}

int main() {
    // Initialize ncurses
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    
    // Hide cursor
    curs_set(0);
    
    int choice = 0;
    int highlight = 0;
    const char *choices[] = {"Allocate 10MB", "Allocate 100MB", "Allocate 1000MB", "Exit"};
    int n_choices = sizeof(choices) / sizeof(choices[0]);
    
    // Main menu loop
    while (1) {
        clear();
        
        mvprintw(2, 2, "Memory Allocation Menu");
        mvprintw(3, 2, "Use arrow keys to navigate, Enter to select");
        
        // Count active processes
        int active_count = 0;
        pid_node_t *current = pid_list;
        while (current) {
            // Check if process is still alive
            if (kill(current->pid, 0) == 0 || errno == EPERM) {
                active_count++;
            }
            current = current->next;
        }
        mvprintw(4, 2, "Active processes: %d", active_count);
        
        // Display menu options
        for (int i = 0; i < n_choices; i++) {
            if (i == highlight) {
                attron(A_REVERSE);
                mvprintw(6 + i, 4, "%s", choices[i]);
                attroff(A_REVERSE);
            } else {
                mvprintw(6 + i, 4, "%s", choices[i]);
            }
        }
        
        refresh();
        
        int ch = getch();
        switch (ch) {
            case KEY_UP:
                highlight = (highlight - 1 + n_choices) % n_choices;
                break;
            case KEY_DOWN:
                highlight = (highlight + 1) % n_choices;
                break;
            case '\n': // Enter key
                choice = highlight;
                if (choice == 3) { // Exit option
                    endwin();
                    cleanup_processes();
                    return 0;
                } else {
                    // Spawn child process
                    pid_t pid = fork();
                    if (pid == 0) {
                        // Child process
                        endwin(); // End ncurses in child
                        size_t mb = (choice == 0) ? 10 : (choice == 1) ? 100 : 1000;
                        child_process(mb);
                    } else if (pid > 0) {
                        // Parent process
                        add_pid(pid);
                    }
                    // Continue showing menu after spawning
                }
                break;
            case 'q':
            case 'Q':
                // Allow quick exit with Q/q
                endwin();
                cleanup_processes();
                return 0;
        }
    }
    
    endwin();
    cleanup_processes();
    return 0;
}