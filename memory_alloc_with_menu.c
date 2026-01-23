#define _POSIX_C_SOURCE 200809L
#include <ncurses.h>
#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <sys/time.h>

// Structure to pass data to threads
typedef struct {
    size_t total_mb;
    volatile sig_atomic_t should_exit;
} thread_data_t;

// Linked list node for storing thread IDs
typedef struct thread_node {
    pthread_t thread;
    thread_data_t *data;
    struct thread_node *next;
} thread_node_t;

thread_node_t *thread_list = NULL;
pthread_mutex_t list_mutex = PTHREAD_MUTEX_INITIALIZER;

// Function to add thread to linked list
void add_thread(pthread_t thread, thread_data_t *data) {
    thread_node_t *new_node = malloc(sizeof(thread_node_t));
    if (new_node) {
        new_node->thread = thread;
        new_node->data = data;
        pthread_mutex_lock(&list_mutex);
        new_node->next = thread_list;
        thread_list = new_node;
        pthread_mutex_unlock(&list_mutex);
    }
}

// Function to terminate all threads and clean up
void cleanup_threads() {
    thread_node_t *current;

    // Signal all threads to exit
    pthread_mutex_lock(&list_mutex);
    current = thread_list;
    while (current) {
        if (current->data) {
            current->data->should_exit = 1;
        }
        current = current->next;
    }
    pthread_mutex_unlock(&list_mutex);

    // Wait for all threads to finish
    current = thread_list;
    while (current) {
        void *result;
        pthread_join(current->thread, &result);
        current = current->next;
    }

    // Free the linked list
    pthread_mutex_lock(&list_mutex);
    while (thread_list) {
        thread_node_t *temp = thread_list;
        thread_list = thread_list->next;
        if (temp->data) {
            free(temp->data);
        }
        free(temp);
    }
    pthread_mutex_unlock(&list_mutex);
}

// Thread function for memory allocation
void *memory_allocation_thread(void *arg) {
    thread_data_t *data = (thread_data_t *)arg;
    const size_t increment_mb = 10;
    const size_t increment_bytes = increment_mb * 1024 * 1024;
    size_t allocated = 0;
    int null_count = 0;
    void **blocks = NULL;
    size_t block_count = 0;

    // Allocate memory in increments until target reached or failure condition met
    while (allocated < data->total_mb * 1024 * 1024 && null_count < 10 && !data->should_exit) {
        void *block = malloc(increment_bytes);
        if (block == NULL) {
            null_count++;
            // Sleep for 100ms, but check for exit flag during sleep
            struct timespec ts = {0, 100000000}; // 100ms in nanoseconds
            while (ts.tv_sec > 0 || ts.tv_nsec > 0) {
                if (data->should_exit) break;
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

        // Sleep for 100ms, but check for exit flag
        struct timespec ts = {0, 100000000}; // 100ms
        while (ts.tv_sec > 0 || ts.tv_nsec > 0) {
            if (data->should_exit) break;
            struct timespec remaining;
            if (nanosleep(&ts, &remaining) == 0) {
                break;
            }
            ts = remaining;
        }
    }

    // Clean up allocated memory before exiting
    for (size_t i = 0; i < block_count; i++) {
        free(blocks[i]);
    }
    free(blocks);

    return NULL;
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

        // Count active threads
        int active_count = 0;
        pthread_mutex_lock(&list_mutex);
        thread_node_t *current = thread_list;
        while (current) {
            // Since we're using pthreads, we count all threads in our list
            active_count++;
            current = current->next;
        }
        pthread_mutex_unlock(&list_mutex);

        mvprintw(4, 2, "Active threads: %d", active_count);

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
                    cleanup_threads();
                    return 0;
                } else {
                    // Create a new thread for memory allocation
                    pthread_t thread;
                    thread_data_t *data = malloc(sizeof(thread_data_t));
                    if (data) {
                        data->total_mb = (choice == 0) ? 10 : (choice == 1) ? 100 : 1000;
                        data->should_exit = 0;

                        if (pthread_create(&thread, NULL, memory_allocation_thread, data) == 0) {
                            add_thread(thread, data);
                        } else {
                            free(data);
                        }
                    }
                    // Continue showing menu after spawning thread
                }
                break;
            case 'q':
            case 'Q':
                // Allow quick exit with Q/q
                endwin();
                cleanup_threads();
                return 0;
        }
    }

    endwin();
    cleanup_threads();
    return 0;
}