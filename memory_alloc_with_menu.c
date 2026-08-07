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
#include <fcntl.h>

// Structure to pass data to threads
typedef struct {
    size_t total_mb;
    volatile sig_atomic_t should_read_memory; // Set by main to tell thread to read through its memory
    volatile sig_atomic_t should_exit;        // Set by main to tell thread to stop
    volatile sig_atomic_t should_free_memory; // Set by main to tell thread to free memory and exit
} thread_data_t;

// Linked list node for storing thread IDs
typedef struct thread_node {
    pthread_t thread;
    thread_data_t *data;
    struct thread_node *next;
} thread_node_t;

thread_node_t *thread_list = NULL;
pthread_mutex_t list_mutex = PTHREAD_MUTEX_INITIALIZER;

// Function declarations
void add_thread(pthread_t thread, thread_data_t *data);
void cleanup_threads();
void *memory_allocation_thread(void *arg);
void show_threads_submenu();
void show_thread_options_submenu(thread_node_t *thread_node);

// Function to create the main menu window and menu
void create_main_menu(MENU **out_menu, WINDOW **out_menu_win, ITEM ***out_items, const char *choices[]) {
    // Create menu items
    ITEM **my_items = (ITEM **)calloc(6, sizeof(ITEM *));
    for(int i = 0; i < 5; i++) {
        my_items[i] = new_item(choices[i], NULL);
    }
    my_items[5] = (ITEM *)NULL;

    MENU *my_menu = new_menu((ITEM **)my_items);
    set_menu_mark(my_menu, " * ");

    WINDOW *menu_win = newwin(10, 40, 4, 4);
    keypad(menu_win, TRUE);

    set_menu_win(my_menu, menu_win);
    set_menu_sub(my_menu, derwin(menu_win, 6, 38, 3, 1));

    box(menu_win, 0, 0);
    wrefresh(menu_win);
    post_menu(my_menu);

    *out_menu = my_menu;
    *out_menu_win = menu_win;
    *out_items = my_items;
}

// Function to destroy the main menu window and menu
void destroy_main_menu(MENU *my_menu, WINDOW *menu_win, ITEM **my_items) {
    unpost_menu(my_menu);
    free_menu(my_menu);
    for(int i = 0; i < 5; i++)
        free_item(my_items[i]);
    free(my_items);
    delwin(menu_win);
}

// Function to redraw the main menu area
void redraw_main_menu(MENU *my_menu, WINDOW *menu_win) {
    erase();
    refresh();
    mvprintw(1, 2, "Memory Allocation Menu");
    mvprintw(2, 2, "Use arrow keys to navigate, Enter to select");
    werase(menu_win);
    box(menu_win, 0, 0);
    post_menu(my_menu);
    wrefresh(menu_win);
    refresh();
}

// Function to redraw the thread submenu after resize
void redraw_thread_submenu(MENU *thread_menu, WINDOW *thread_menu_win) {
    werase(thread_menu_win);
    box(thread_menu_win, 0, 0);
    mvwprintw(thread_menu_win, 1, 1, "Active Threads:");
    post_menu(thread_menu);
    wrefresh(thread_menu_win);
}

// Function to redraw the thread options submenu after resize
void redraw_thread_options_submenu(MENU *option_menu, WINDOW *option_menu_win, thread_node_t *thread_node) {
    werase(option_menu_win);
    box(option_menu_win, 0, 0);
    mvwprintw(option_menu_win, 1, 1, "Options for Thread %lu:", (unsigned long)thread_node->thread);
    post_menu(option_menu);
    wrefresh(option_menu_win);
}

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

// Function to show submenu for active threads
void show_threads_submenu() {
    pthread_mutex_lock(&list_mutex);

    // Count active threads
    int active_count = 0;
    thread_node_t *current = thread_list;
    while (current) {
        active_count++;
        current = current->next;
    }

    // Create menu items for active threads plus "Back to Main Menu"
    ITEM **thread_items = (ITEM **)calloc(active_count + 2, sizeof(ITEM *)); // +1 for back option, +1 for NULL

    // Add thread info to menu items
    current = thread_list;
    int idx = 0;
    while (current) {
        char *item_name = malloc(256);
        snprintf(item_name, 256, "Thread %lu - %zu MB", (unsigned long)current->thread, current->data->total_mb);
        thread_items[idx] = new_item(item_name, NULL);
        current = current->next;
        idx++;
    }

    // Add "Back to Main Menu" option
    char *back_item_name = malloc(256);
    strcpy(back_item_name, "Back to Main Menu");
    thread_items[idx] = new_item(back_item_name, NULL);
    thread_items[idx + 1] = (ITEM *)NULL;

    // Calculate window sizes dynamically based on item count
    int menu_rows = active_count + 4;   // title line + top/bottom padding + items
    int sub_rows = active_count + 1;    // items + bottom padding
    int menu_cols = 60;
    int sub_cols = 58;

    // Create the thread menu
    MENU *thread_menu = new_menu((ITEM **)thread_items);
    set_menu_mark(thread_menu, " * ");
    set_menu_format(thread_menu, sub_rows, 1);

    // Create a window for the thread menu
    WINDOW *thread_menu_win = newwin(menu_rows, menu_cols, 2, 2);
    keypad(thread_menu_win, TRUE);

    // Set main window and sub-window for the menu
    set_menu_win(thread_menu, thread_menu_win);
    set_menu_sub(thread_menu, derwin(thread_menu_win, sub_rows, sub_cols, 3, 1));

    // Display the menu
    box(thread_menu_win, 0, 0);
    mvwprintw(thread_menu_win, 1, 1, "Active Threads:");
    wrefresh(thread_menu_win);
    post_menu(thread_menu);

    int ch;
    while (1) {
        ch = wgetch(thread_menu_win);
        if (ch == KEY_RESIZE) {
            resize_term(0, 0);
            redraw_thread_submenu(thread_menu, thread_menu_win);
            continue;
        }
        switch(ch) {
            case KEY_DOWN:
            case 'j':
                menu_driver(thread_menu, REQ_DOWN_ITEM);
                break;
            case KEY_UP:
            case 'k':
                menu_driver(thread_menu, REQ_UP_ITEM);
                break;
            case '\n': // Enter key
            {
                ITEM *cur_item = current_item(thread_menu);
                const char *selected_item_name = item_name(cur_item);

                if (strcmp(selected_item_name, "Back to Main Menu") == 0) {
                    // Clean up and return to main menu
                    unpost_menu(thread_menu);
                    free_menu(thread_menu);
                    for(int i = 0; i < active_count + 1; i++) {
                        free((char*)item_name(thread_items[i])); // Free the dynamically allocated names
                        free_item(thread_items[i]);
                    }
                    free(thread_items);
                    delwin(thread_menu_win);
                    pthread_mutex_unlock(&list_mutex);
                    return;
                } else {
                    // Parse thread ID from the item name
                    unsigned long thread_id;
                    size_t mb_allocated;
                    if (sscanf(selected_item_name, "Thread %lu - %zu MB", &thread_id, &mb_allocated) == 2) {
                        // Find the corresponding thread in our list
                        current = thread_list;
                        while (current) {
                            if ((unsigned long)current->thread == thread_id) {
                                break;
                            }
                            current = current->next;
                        }

                        if (current) {
                            // Show options for this thread
                            show_thread_options_submenu(current);
                            // Clear and redraw the thread menu after returning from options submenu
                            redraw_thread_submenu(thread_menu, thread_menu_win);
                            break;
                        }
                    }
                }
                break;
            }
        }
        wrefresh(thread_menu_win);
    }

    // Clean up (unreachable, but for safety)
    unpost_menu(thread_menu);
    free_menu(thread_menu);
    for(int i = 0; i < active_count + 1; i++) {
        char *item_text = (char*)item_name(thread_items[i]);
        if (item_text) {
            free(item_text);
        }
        free_item(thread_items[i]);
    }
    free(thread_items);
    delwin(thread_menu_win);
    pthread_mutex_unlock(&list_mutex);
}

// Function to show options for a specific thread
void show_thread_options_submenu(thread_node_t *thread_node) {
    const char *options[] = {
        "Exit Thread",
        "Read Thread Memory",
        "Back to Thread List",
        (char *)NULL
    };

    // Create menu items for thread options
    ITEM **option_items = (ITEM **)calloc(4, sizeof(ITEM *)); // 3 options + 1 NULL
    for(int i = 0; i < 3; i++) {
        option_items[i] = new_item(options[i], NULL);
    }
    option_items[3] = (ITEM *)NULL;

    // Create the option menu
    MENU *option_menu = new_menu((ITEM **)option_items);
    set_menu_mark(option_menu, " * ");

    // Create a window for the option menu
    WINDOW *option_menu_win = newwin(10, 50, 4, 4);
    keypad(option_menu_win, TRUE);

    // Set main window and sub-window for the menu
    set_menu_win(option_menu, option_menu_win);
    set_menu_sub(option_menu, derwin(option_menu_win, 6, 48, 3, 1));

    // Display the menu
    box(option_menu_win, 0, 0);
    mvwprintw(option_menu_win, 1, 1, "Options for Thread %lu:", (unsigned long)thread_node->thread);
    wrefresh(option_menu_win);
    post_menu(option_menu);

    int ch;
    while (1) {
        ch = wgetch(option_menu_win);
        if (ch == KEY_RESIZE) {
            resize_term(0, 0);
            redraw_thread_options_submenu(option_menu, option_menu_win, thread_node);
            continue;
        }
        switch(ch) {
            case KEY_DOWN:
            case 'j':
                menu_driver(option_menu, REQ_DOWN_ITEM);
                break;
            case KEY_UP:
            case 'k':
                menu_driver(option_menu, REQ_UP_ITEM);
                break;
            case '\n': // Enter key
            {
                ITEM *cur_item = current_item(option_menu);
                const char *option_name = item_name(cur_item);

                if (strcmp(option_name, "Back to Thread List") == 0) {
                    // Clean up and return to thread list
                    unpost_menu(option_menu);
                    free_menu(option_menu);
                    for(int i = 0; i < 3; i++)
                        free_item(option_items[i]);
                    free(option_items);
                    delwin(option_menu_win);
                    return;
                } else if (strcmp(option_name, "Exit Thread") == 0) {
                    // Signal the thread to exit and free memory
                    thread_node->data->should_free_memory = 1;
                    thread_node->data->should_exit = 1;

                    // Remove the node from the linked list
                    thread_node_t *prev = NULL;
                    thread_node_t *curr = thread_list;
                    while (curr) {
                        if (curr == thread_node) {
                            if (prev) {
                                prev->next = curr->next;
                            } else {
                                thread_list = curr->next;
                            }
                            break;
                        }
                        prev = curr;
                        curr = curr->next;
                    }

                    // Wait for the thread to finish and free its data
                    void *result;
                    pthread_join(thread_node->thread, &result);
                    free(thread_node->data);
                    free(thread_node);

                    // Print confirmation
                    mvwprintw(option_menu_win, 2, 1, "Thread exited and removed.");
                    wrefresh(option_menu_win);
                    wgetch(option_menu_win);
                    // Clear the confirmation line
                    mvwprintw(option_menu_win, 2, 1, "                                    ");
                    wrefresh(option_menu_win);
                } else if (strcmp(option_name, "Read Thread Memory") == 0) {
                    // Signal the thread to read through all its allocated memory
                    // This forces page-ins if memory was swapped out
                    thread_node->data->should_read_memory = 1;

                    // Print confirmation
                    mvwprintw(option_menu_win, 2, 1, "Thread signaled to read memory.");
                    wrefresh(option_menu_win);
                    wgetch(option_menu_win);
                    // Clear the confirmation line
                    mvwprintw(option_menu_win, 2, 1, "                                    ");
                    wrefresh(option_menu_win);
                }
                break;
            }
        }
        wrefresh(option_menu_win);
    }

    // Clean up (unreachable, but for safety)
    unpost_menu(option_menu);
    free_menu(option_menu);
    for(int i = 0; i < 3; i++)
        free_item(option_items[i]);
    free(option_items);
    delwin(option_menu_win);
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

    // Open /dev/urandom for reading random data
    int urandom_fd = open("/dev/urandom", O_RDONLY);
    if (urandom_fd < 0) {
        // If we can't open /dev/urandom, we'll still allocate memory but won't fill it with random data
        urandom_fd = -1;
    }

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

        // Fill the allocated block with random data from /dev/urandom
        if (urandom_fd >= 0) {
            size_t bytes_written = 0;
            while (bytes_written < increment_bytes) {
                ssize_t result = read(urandom_fd, (char*)block + bytes_written,
                                     increment_bytes - bytes_written);
                if (result <= 0) {
                    // If we can't read more data, break out of the loop
                    break;
                }
                bytes_written += result;
            }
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

    // Close /dev/urandom if it was opened
    if (urandom_fd >= 0) {
        close(urandom_fd);
    }

    // Wait until we're told to read memory, free memory, or exit
    while (!data->should_free_memory && !data->should_exit) {
        if (data->should_read_memory) {
            // Read one byte from every 4KB page to force page-ins from swap
            for (size_t i = 0; i < block_count; i++) {
                volatile char *ptr = (volatile char *)blocks[i];
                for (size_t j = 0; j < increment_bytes; j += 4096) {
                    volatile char dummy = ptr[j];
                    (void)dummy;
                }
            }
            data->should_read_memory = 0;
        }

        // Sleep for 100ms, but check for flags during sleep
        struct timespec ts = {0, 100000000}; // 100ms
        while (ts.tv_sec > 0 || ts.tv_nsec > 0) {
            if (data->should_exit || data->should_free_memory || data->should_read_memory)
                break;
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

    // Define menu items
    const char *choices[] = {
        "Allocate 10MB",
        "Allocate 100MB",
        "Allocate 1000MB",
        "View Active Threads",
        "Exit",
        (char *)NULL
    };

    // Create the main menu
    MENU *my_menu = NULL;
    WINDOW *menu_win = NULL;
    ITEM **my_items = NULL;
    create_main_menu(&my_menu, &menu_win, &my_items, choices);

    mvprintw(1, 2, "Memory Allocation Menu");
    mvprintw(2, 2, "Use arrow keys to navigate, Enter to select");
    mvprintw(3, 2, "Active threads: 0");

    refresh();
    wrefresh(menu_win);

    int ch;
    while (1) {
        ch = wgetch(menu_win);
        if (ch == KEY_RESIZE) {
            resize_term(0, 0);
            // Recreate the menu window with new dimensions
            destroy_main_menu(my_menu, menu_win, my_items);
            create_main_menu(&my_menu, &menu_win, &my_items, choices);
            redraw_main_menu(my_menu, menu_win);
            continue;
        }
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
                    destroy_main_menu(my_menu, menu_win, my_items);
                    endwin();
                    cleanup_threads();
                    return 0;
                } else if (strcmp(selected_item_name, "View Active Threads") == 0) {
                    // Show submenu for active threads
                    show_threads_submenu();
                    redraw_main_menu(my_menu, menu_win);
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
                            data->should_read_memory = 0;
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
        refresh();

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

    // Clean up (unreachable, but for safety)
    destroy_main_menu(my_menu, menu_win, my_items);
    endwin();
    cleanup_threads();
    return 0;
}
