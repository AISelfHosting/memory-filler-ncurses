#define _POSIX_C_SOURCE 200809L
#include <ncurses.h>
#include <menu.h>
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
    volatile sig_atomic_t should_free_memory;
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

    // Signal all threads to free their memory and exit
    pthread_mutex_lock(&list_mutex);
    current = thread_list;
    while (current) {
        if (current->data) {
            current->data->should_free_memory = 1;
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

    // Wait until we're told to free memory
    while (!data->should_free_memory && !data->should_exit) {
        struct timespec ts = {0, 100000000}; // 100ms
        nanosleep(&ts, NULL);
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

    // Define menu items
    const char *choices[] = {
        "Allocate 10MB",
        "Allocate 100MB",
        "Allocate 1000MB",
        "Exit",
        (char *)NULL
    };

    // Create menu items
    ITEM **my_items = (ITEM **)calloc(5, sizeof(ITEM *));
    for(int i = 0; i < 4; i++) {
        my_items[i] = new_item(choices[i], NULL);
    }
    my_items[4] = (ITEM *)NULL;

    // Create the menu
    MENU *my_menu = new_menu((ITEM **)my_items);

    // Position the menu
    set_menu_mark(my_menu, " * ");

    // Create a window for the menu
    WINDOW *menu_win = newwin(10, 40, 4, 4);
    keypad(menu_win, TRUE);

    // Set main window and sub-window for the menu
    set_menu_win(my_menu, menu_win);
    set_menu_sub(my_menu, derwin(menu_win, 6, 38, 3, 1));

    // Display the menu
    box(menu_win, 0, 0);
    refresh();
    post_menu(my_menu);

    mvprintw(1, 2, "Memory Allocation Menu");
    mvprintw(2, 2, "Use arrow keys to navigate, Enter to select");

    wrefresh(menu_win);

    int ch;
    while ((ch = wgetch(menu_win)) != 'q' && ch != 'Q') {
        switch(ch) {
            case KEY_DOWN:
            case 'j':
                menu_driver(my_menu, REQ_DOWN_ITEM);
                break;
            case KEY_UP:
            case 'k':
                menu_driver(my_menu, REQ_UP_ITEM);
                break;
            case '\n': // Enter key
            {
                ITEM *cur_item = current_item(my_menu);
                const char *selected_item_name = item_name(cur_item);

                if (strcmp(selected_item_name, "Exit") == 0) {
                    unpost_menu(my_menu);
                    free_menu(my_menu);
                    for(int i = 0; i < 4; i++)
                        free_item(my_items[i]);
                    free(my_items);
                    delwin(menu_win);
                    endwin();
                    cleanup_threads();
                    return 0;
                } else {
                    // Determine which option was selected and create thread
                    size_t mb_to_allocate = 0;

                    if (strcmp(selected_item_name, "Allocate 10MB") == 0) {
                        mb_to_allocate = 10;
                    } else if (strcmp(selected_item_name, "Allocate 100MB") == 0) {
                        mb_to_allocate = 100;
                    } else if (strcmp(selected_item_name, "Allocate 1000MB") == 0) {
                        mb_to_allocate = 1000;
                    }

                    if (mb_to_allocate > 0) {
                        // Create a new thread for memory allocation
                        pthread_t thread;
                        thread_data_t *data = malloc(sizeof(thread_data_t));
                        if (data) {
                            data->total_mb = mb_to_allocate;
                            data->should_exit = 0;
                            data->should_free_memory = 0;

                            if (pthread_create(&thread, NULL, memory_allocation_thread, data) == 0) {
                                add_thread(thread, data);
                            } else {
                                free(data);
                            }
                        }
                    }
                }
                break;
            }
        }
        wrefresh(menu_win);

        // Update active threads count
        pthread_mutex_lock(&list_mutex);
        int active_count = 0;
        thread_node_t *current = thread_list;
        while (current) {
            active_count++;
            current = current->next;
        }
        pthread_mutex_unlock(&list_mutex);

        // Clear and update the active threads line
        mvprintw(3, 2, "                                           "); // Clear line
        mvprintw(3, 2, "Active threads: %d", active_count);
        refresh();
    }

    // Clean up
    unpost_menu(my_menu);
    free_menu(my_menu);
    for(int i = 0; i < 4; i++)
        free_item(my_items[i]);
    free(my_items);
    delwin(menu_win);
    endwin();
    cleanup_threads();
    return 0;
}