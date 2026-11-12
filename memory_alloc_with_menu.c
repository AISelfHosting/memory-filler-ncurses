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
#include <sys/sysinfo.h>

// ---------------------------------------------------------------------------
// Data structures
// ---------------------------------------------------------------------------

// Thread state
typedef enum {
    STATE_INITIAL,     // Thread created, not yet allocating
    STATE_ALLOCATING,  // Currently allocating memory
    STATE_FILLED,      // Target reached, memory is held
    STATE_READING,     // Reading through memory (forcing page-ins)
    STATE_FREED,       // Memory freed, thread about to exit
    STATE_EXITING,     // In the process of exiting
    STATE_ERROR        // Allocation failures exceeded the threshold
} thread_state_t;

// Thread description (used for UI display)
typedef struct thread_desc {
    char name[32];             // Readable name, e.g. "MF-10M-1"
    size_t total_mb;           // Target size in MB
    size_t allocated_mb;       // Amount allocated so far in MB
    thread_state_t state;      // Current state
    time_t created_at;         // Creation timestamp
    int malloc_failures;       // Number of failed malloc attempts
} thread_desc_t;

// Structure to pass data to threads
typedef struct {
    size_t total_mb;
    volatile sig_atomic_t should_read_memory; // Set by main to tell thread to read through its memory
    volatile sig_atomic_t should_exit;        // Set by main to tell thread to stop
    volatile sig_atomic_t should_free_memory; // Set by main to tell thread to free memory and exit
    thread_desc_t *desc;                      // Thread description for UI display
} thread_data_t;

// Linked list node for storing thread IDs
typedef struct thread_node {
    pthread_t thread;
    thread_data_t *data;
    struct thread_node *next;
} thread_node_t;

thread_node_t *thread_list = NULL;
pthread_mutex_t list_mutex = PTHREAD_MUTEX_INITIALIZER;

// Global allocation counter used to build unique thread names
static int alloc_counter = 0;
static pthread_mutex_t counter_mutex = PTHREAD_MUTEX_INITIALIZER;

// Transient message shown above the status bar (cleared on the next screen draw)
static char transient_message[128] = "";

// ---------------------------------------------------------------------------
// Function declarations
// ---------------------------------------------------------------------------

void add_thread(pthread_t thread, thread_data_t *data);
void cleanup_threads(void);
void *memory_allocation_thread(void *arg);
void show_threads_submenu(void);
void show_thread_options_submenu(thread_node_t *thread_node);
void create_main_menu(MENU **out_menu, WINDOW **out_menu_win, ITEM ***out_items, const char *choices[]);
void destroy_main_menu(MENU *my_menu, WINDOW *menu_win, ITEM **my_items);
void init_colors(void);
void draw_header_lines(const char *help_line);
void draw_thread_table(void);
void update_status_bar(int active_threads, size_t total_allocated_mb);
int show_confirmation(const char *message);
void generate_thread_name(const char *size_label, char *buffer, size_t size);
const char *size_label_from_mb(size_t mb);
const char *state_to_str(thread_state_t state);

// ---------------------------------------------------------------------------
// Naming helpers
// ---------------------------------------------------------------------------

// Generate a unique, human readable thread name such as "MF-10M-1".
// The sequence number is global, so every allocation gets a distinct name
// even when several allocations of the same size are running.
void generate_thread_name(const char *size_label, char *buffer, size_t size)
{
    pthread_mutex_lock(&counter_mutex);
    int id = ++alloc_counter;
    pthread_mutex_unlock(&counter_mutex);

    snprintf(buffer, size, "MF-%s-%d", size_label, id);
}

// Map an allocation size in MB to a short label, e.g. 10 -> "10M", 1000 -> "1G".
// Note: uses a static buffer, so it is only safe to call from the main thread.
const char *size_label_from_mb(size_t mb)
{
    if (mb < 1000) {
        static char buf[8];
        snprintf(buf, sizeof(buf), "%zuM", mb);
        return buf;
    }
    return "1G";
}

// Convert a thread state to a short display string.
const char *state_to_str(thread_state_t state)
{
    switch (state) {
        case STATE_INITIAL:    return "Starting";
        case STATE_ALLOCATING: return "Allocating";
        case STATE_FILLED:     return "Ready";
        case STATE_READING:    return "Reading";
        case STATE_FREED:      return "Freed";
        case STATE_EXITING:    return "Exiting";
        case STATE_ERROR:      return "ERROR";
        default:               return "Unknown";
    }
}

// Color pair to use for a thread state (0 = default color).
static int state_color_pair(thread_state_t state)
{
    switch (state) {
        case STATE_ALLOCATING:
        case STATE_READING:
            return 4; // yellow
        case STATE_FILLED:
            return 5; // green
        case STATE_ERROR:
            return 6; // red
        default:
            return 0;
    }
}

// ---------------------------------------------------------------------------
// Colors
// ---------------------------------------------------------------------------

// Initialize color pairs if the terminal supports color.
void init_colors(void)
{
    if (has_colors()) {
        start_color();
        use_default_colors();

        // Color pair 1: light blue title (drawn with A_BOLD for a bright blue)
        init_pair(1, COLOR_BLUE, -1);
        // Color pair 2: normal text
        init_pair(2, COLOR_WHITE, -1);
        // Color pair 3: thread names
        init_pair(3, COLOR_BLUE, -1);
        // Color pair 4: allocating/reading state
        init_pair(4, COLOR_YELLOW, -1);
        // Color pair 5: ready/filled state
        init_pair(5, COLOR_GREEN, -1);
        // Color pair 6: error state
        init_pair(6, COLOR_RED, -1);
        // Color pair 7: status bar
        init_pair(7, COLOR_BLACK, COLOR_CYAN);
    }
}

// Draw a title line in light blue (bold blue), or plain text without color.
static void draw_title_line(WINDOW *win, int row, int col, const char *text)
{
    if (has_colors()) {
        wattron(win, COLOR_PAIR(1) | A_BOLD);
        mvwprintw(win, row, col, "%s", text);
        wattroff(win, COLOR_PAIR(1) | A_BOLD);
    } else {
        mvwprintw(win, row, col, "%s", text);
    }
}

// ---------------------------------------------------------------------------
// Dialog helpers
// ---------------------------------------------------------------------------

// Show a yes/no confirmation dialog. Returns 1 if the user answered yes.
int show_confirmation(const char *message)
{
    int width = (int)strlen(message) + 8;
    if (width < 30) {
        width = 30;
    }
    if (width > COLS - 4) {
        width = COLS - 4;
    }
    int height = 5;
    int y = (LINES - height) / 2;
    int x = (COLS - width) / 2;

    WINDOW *win = newwin(height, width, y, x);
    box(win, 0, 0);
    mvwprintw(win, 1, 2, "%s", message);
    mvwprintw(win, 3, 2, "(y)es  (n)o");
    wrefresh(win);

    int ch = wgetch(win);
    delwin(win);

    // Clear the area the dialog occupied so no remnants are left behind
    for (int r = y; r < y + height; r++) {
        mvwprintw(stdscr, r, x, "%-*s", width, "");
    }
    refresh();

    return (ch == 'y' || ch == 'Y');
}

// Set the transient message shown above the status bar.
static void set_transient_message(const char *msg)
{
    snprintf(transient_message, sizeof(transient_message), "%s", msg);
}

// Show a message on a line inside a window, wait for a key, then clear the line.
static void show_message_and_wait(WINDOW *win, int row, const char *msg)
{
    char line[64];
    snprintf(line, sizeof(line), "%-53s", msg);
    mvwprintw(win, row, 1, "%s", line);
    wrefresh(win);
    wgetch(win);
    snprintf(line, sizeof(line), "%53s", " ");
    mvwprintw(win, row, 1, "%s", line);
    wrefresh(win);
}

// ---------------------------------------------------------------------------
// Main screen drawing
// ---------------------------------------------------------------------------

// Draw the title and hotkey help lines at the top of the screen.
void draw_header_lines(const char *help_line)
{
    draw_title_line(stdscr, 1, 2, "Memory Allocation Menu");
    mvprintw(2, 2, "%s", help_line);
}

// Draw the active thread table to the right of the main menu.
// Each row shows the thread name, its current state and its target size.
void draw_thread_table(void)
{
    const int name_col = 48;
    const int state_col = 60;
    const int mb_col = 72;

    pthread_mutex_lock(&list_mutex);

    mvprintw(4, name_col, "Active Threads:");
    int row = 5;

    thread_node_t *current = thread_list;
    while (current && row < LINES - 3) {
        thread_desc_t *desc = current->data->desc;

        if (desc) {
            if (has_colors()) {
                attron(COLOR_PAIR(3));
                mvprintw(row, name_col, "%-10s", desc->name);
                attroff(COLOR_PAIR(3));
            } else {
                mvprintw(row, name_col, "%-10s", desc->name);
            }

            int pair = state_color_pair(desc->state);
            if (pair && has_colors()) {
                attron(COLOR_PAIR(pair));
                mvprintw(row, state_col, "%-10s", state_to_str(desc->state));
                attroff(COLOR_PAIR(pair));
            } else {
                mvprintw(row, state_col, "%-10s", state_to_str(desc->state));
            }

            mvprintw(row, mb_col, "%4zu MB", desc->total_mb);
        } else {
            // Fallback for threads without a description
            mvprintw(row, name_col, "Thread %-6lu %4zu MB",
                     (unsigned long)current->thread, current->data->total_mb);
        }

        current = current->next;
        row++;
    }

    pthread_mutex_unlock(&list_mutex);
}

// Convert a size given in memory units to megabytes.
static long size_in_mb(unsigned long units, unsigned int unit_size)
{
    return (long)((unsigned long long)units * unit_size / (1024 * 1024));
}

// Draw the status bar at the bottom of the screen with live system statistics.
void update_status_bar(int active_threads, size_t total_allocated_mb)
{
    char status[160];
    struct sysinfo info;

    if (sysinfo(&info) == 0) {
        long total_mb = size_in_mb(info.totalram, info.mem_unit);
        long free_mb = size_in_mb(info.freeram, info.mem_unit);
        long swap_total_mb = size_in_mb(info.totalswap, info.mem_unit);
        long swap_free_mb = size_in_mb(info.freeswap, info.mem_unit);
        snprintf(status, sizeof(status),
                 "Mem: %ld/%ld MB | Swap: %ld/%ld MB | Threads: %d | Allocated: %zu MB",
                 total_mb, free_mb, swap_total_mb, swap_free_mb,
                 active_threads, total_allocated_mb);
    } else {
        snprintf(status, sizeof(status),
                 "Threads: %d | Allocated: %zu MB", active_threads, total_allocated_mb);
    }

    if (has_colors()) {
        attron(COLOR_PAIR(7));
        mvprintw(LINES - 1, 0, "%-*s", COLS, status);
        attroff(COLOR_PAIR(7));
    } else {
        mvprintw(LINES - 1, 0, "%-*s", COLS, status);
    }
}

// ---------------------------------------------------------------------------
// Main menu
// ---------------------------------------------------------------------------

// Function to create the main menu window and menu
void create_main_menu(MENU **out_menu, WINDOW **out_menu_win, ITEM ***out_items, const char *choices[]) {
    // Create menu items
    ITEM **my_items = (ITEM **)calloc(6, sizeof(ITEM *));
    for (int i = 0; i < 5; i++) {
        my_items[i] = new_item(choices[i], NULL);
    }
    my_items[5] = (ITEM *)NULL;

    MENU *my_menu = new_menu((ITEM **)my_items);
    set_menu_mark(my_menu, " > ");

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
    for (int i = 0; i < 5; i++) {
        free_item(my_items[i]);
    }
    free(my_items);
    delwin(menu_win);
}

// ---------------------------------------------------------------------------
// Thread list management
// ---------------------------------------------------------------------------

// Count active threads and total allocated MB.
// The caller must hold list_mutex.
static void get_thread_stats(int *active_count, size_t *total_allocated_mb)
{
    *active_count = 0;
    *total_allocated_mb = 0;
    thread_node_t *current = thread_list;
    while (current) {
        (*active_count)++;
        if (current->data->desc) {
            *total_allocated_mb += current->data->desc->allocated_mb;
        }
        current = current->next;
    }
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

// Function to terminate all threads and clean up
void cleanup_threads(void) {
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
        thread_list = temp->next;
        if (temp->data) {
            free(temp->data->desc);
            free(temp->data);
        }
        free(temp);
    }
    pthread_mutex_unlock(&list_mutex);
}

// ---------------------------------------------------------------------------
// Thread submenu
// ---------------------------------------------------------------------------

// Draw the thread menu title line in light blue.
static void draw_thread_menu_title(WINDOW *win, int active_count)
{
    char title[48];
    snprintf(title, sizeof(title), "Active Threads (%d):", active_count);
    draw_title_line(win, 1, 2, title);
}

// Redraw the thread submenu window after a resize.
static void redraw_thread_submenu(MENU *thread_menu, WINDOW *thread_menu_win,
                                  int active_count, size_t total_allocated_mb) {
    // Redraw the background so only the thread list is visible
    erase();
    draw_header_lines("Arrows/j/k: Navigate | Enter: Select | q/Esc: Back to main menu");
    update_status_bar(active_count, total_allocated_mb);
    refresh();

    // Unpost first so post_menu() below actually redraws the items
    unpost_menu(thread_menu);
    werase(thread_menu_win);
    box(thread_menu_win, 0, 0);
    draw_thread_menu_title(thread_menu_win, active_count);
    post_menu(thread_menu);
    wrefresh(thread_menu_win);
}

// Find the thread node that matches a menu item text.
// Must be called while holding list_mutex.
static thread_node_t *find_thread_by_item(const char *item_text)
{
    char name_buf[20];
    unsigned long thread_id;

    // Named threads: the first token is the thread name (e.g. "MF-10M-1")
    if (sscanf(item_text, "%19s", name_buf) == 1 && strncmp(name_buf, "MF-", 3) == 0) {
        thread_node_t *node = thread_list;
        while (node) {
            if (node->data->desc && strcmp(node->data->desc->name, name_buf) == 0) {
                return node;
            }
            node = node->next;
        }
        return NULL;
    }

    // Legacy items without a description: match by raw thread ID
    if (sscanf(item_text, "Thread %lu", &thread_id) == 1) {
        thread_node_t *node = thread_list;
        while (node) {
            if ((unsigned long)node->thread == thread_id) {
                return node;
            }
            node = node->next;
        }
    }

    return NULL;
}

// Function to show submenu for active threads
void show_threads_submenu(void) {
    pthread_mutex_lock(&list_mutex);

    // The menu is rebuilt on every pass so it always matches the current
    // thread table (e.g. after a thread has been exited).
    while (1) {
        // Count active threads and total allocated memory
        int active_count = 0;
        size_t total_allocated = 0;
        get_thread_stats(&active_count, &total_allocated);

        // Create menu items for active threads plus "Back to Main Menu"
        ITEM **thread_items = (ITEM **)calloc(active_count + 2, sizeof(ITEM *)); // +1 for back option, +1 for NULL

        // Add thread info to menu items: name, state, size and creation time
        thread_node_t *current = thread_list;
        int idx = 0;
        while (current) {
            char *item_text = malloc(128);
            thread_desc_t *desc = current->data->desc;

            if (desc) {
                char time_buf[9];
                strftime(time_buf, sizeof(time_buf), "%H:%M:%S", localtime(&desc->created_at));
                snprintf(item_text, 128, "%-12s %-10s %5zu MB  %s",
                         desc->name, state_to_str(desc->state),
                         desc->total_mb, time_buf);
            } else {
                snprintf(item_text, 128, "Thread %lu - %zu MB",
                         (unsigned long)current->thread, current->data->total_mb);
            }
            thread_items[idx++] = new_item(item_text, NULL);
            current = current->next;
        }

        // Add "Back to Main Menu" option
        char *back_item_name = malloc(256);
        strcpy(back_item_name, "Back to Main Menu");
        thread_items[idx++] = new_item(back_item_name, NULL);
        thread_items[idx] = (ITEM *)NULL;

        // Calculate window sizes dynamically based on item count.
        // The window is wide enough to show name, state, size and creation time.
        int menu_rows = active_count + 5;   // borders + title + padding + items
        int sub_rows = active_count + 1;    // items
        int menu_cols = 75;
        int sub_cols = 73;

        // Create the thread menu
        MENU *thread_menu = new_menu((ITEM **)thread_items);
        set_menu_mark(thread_menu, " > ");
        set_menu_format(thread_menu, sub_rows, 1);

        // Clear the screen so only the thread list is visible
        erase();
        draw_header_lines("Arrows/j/k: Navigate | Enter: Select | q/Esc: Back to main menu");
        update_status_bar(active_count, total_allocated);
        refresh();

        // Create a window for the thread menu
        WINDOW *thread_menu_win = newwin(menu_rows, menu_cols, 4, 2);
        keypad(thread_menu_win, TRUE);

        // Set main window and sub-window for the menu
        set_menu_win(thread_menu, thread_menu_win);
        set_menu_sub(thread_menu, derwin(thread_menu_win, sub_rows, sub_cols, 3, 1));

        // Display the menu
        box(thread_menu_win, 0, 0);
        draw_thread_menu_title(thread_menu_win, active_count);
        wrefresh(thread_menu_win);
        post_menu(thread_menu);

        // Set to 1 when the options submenu was visited, so the menu is
        // rebuilt with fresh thread data before being shown again
        int rebuild = 0;
        int ch;
        while (1) {
            ch = wgetch(thread_menu_win);
            if (ch == KEY_RESIZE) {
                resize_term(0, 0);
                redraw_thread_submenu(thread_menu, thread_menu_win, active_count, total_allocated);
                continue;
            }
            switch (ch) {
                case KEY_DOWN:
                case 'j':
                    menu_driver(thread_menu, REQ_DOWN_ITEM);
                    break;
                case KEY_UP:
                case 'k':
                    menu_driver(thread_menu, REQ_UP_ITEM);
                    break;
                case 'q':
                case 'Q':
                case 27: // Escape key
                    // Quit the submenu and return to the main menu
                    goto cleanup_iteration;
                case '\n': // Enter key
                {
                    ITEM *cur_item = current_item(thread_menu);
                    const char *selected_item_name = item_name(cur_item);

                    if (strcmp(selected_item_name, "Back to Main Menu") == 0) {
                        goto cleanup_iteration;
                    }

                    // Find the thread that matches the selected item
                    thread_node_t *node = find_thread_by_item(selected_item_name);
                    if (node) {
                        // Show options for this thread
                        show_thread_options_submenu(node);
                        // Rebuild the menu so the list matches the current
                        // thread table (e.g. after a thread has exited)
                        rebuild = 1;
                        goto cleanup_iteration;
                    }
                    break;
                }
            }
            wrefresh(thread_menu_win);
        }

cleanup_iteration:
        // Clean up this menu before the next pass or the return
        unpost_menu(thread_menu);
        free_menu(thread_menu);
        for (int i = 0; i < idx; i++) {
            free((char *)item_name(thread_items[i])); // Free the dynamically allocated names
            free_item(thread_items[i]);
        }
        free(thread_items);
        delwin(thread_menu_win);

        if (!rebuild) {
            break;
        }
    }

    pthread_mutex_unlock(&list_mutex);
}

// ---------------------------------------------------------------------------
// Thread options submenu
// ---------------------------------------------------------------------------

// Draw the title and thread details at the top of the options window.
static void draw_options_window_content(WINDOW *win, thread_node_t *thread_node)
{
    werase(win);
    box(win, 0, 0);

    thread_desc_t *desc = thread_node->data->desc;

    if (desc) {
        char title[64];
        snprintf(title, sizeof(title), "Options for %s:", desc->name);
        draw_title_line(win, 1, 2, title);

        char time_buf[20];
        strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S",
                 localtime(&desc->created_at));
        mvwprintw(win, 2, 2, "  Name:      %s", desc->name);
        mvwprintw(win, 3, 2, "  Target:    %zu MB", desc->total_mb);
        mvwprintw(win, 4, 2, "  Allocated: %zu MB", desc->allocated_mb);
        mvwprintw(win, 5, 2, "  State:     %s", state_to_str(desc->state));
        mvwprintw(win, 6, 2, "  Created:   %s", time_buf);
        if (desc->malloc_failures > 0) {
            mvwprintw(win, 7, 2, "  Malloc failures: %d", desc->malloc_failures);
        }
    } else {
        // Fallback for threads without a description
        char title[64];
        snprintf(title, sizeof(title), "Options for Thread %lu:",
                 (unsigned long)thread_node->thread);
        draw_title_line(win, 1, 2, title);
        mvwprintw(win, 2, 2, "  Target:    %zu MB", thread_node->data->total_mb);
    }

    wrefresh(win);
}

// Function to show options for a specific thread
void show_thread_options_submenu(thread_node_t *thread_node) {
    const char *options[] = {
        "Exit Thread",
        "Read Thread Memory (force page-in)",
        "Back to Thread List",
        (char *)NULL
    };

    // Create menu items for thread options
    ITEM **option_items = (ITEM **)calloc(4, sizeof(ITEM *)); // 3 options + 1 NULL
    for (int i = 0; i < 3; i++) {
        option_items[i] = new_item(options[i], NULL);
    }
    option_items[3] = (ITEM *)NULL;

    // Create the option menu
    MENU *option_menu = new_menu((ITEM **)option_items);
    set_menu_mark(option_menu, " > ");

    // Create a window for the option menu.
    // Layout:
    //   row 1:      title
    //   rows 2-7:   thread details
    //   rows 9-12:  menu items (sub-window)
    //   row 13:     transient message line
    WINDOW *option_menu_win = newwin(15, 55, 4, 3);
    keypad(option_menu_win, TRUE);

    // Set main window and sub-window for the menu
    set_menu_win(option_menu, option_menu_win);
    set_menu_sub(option_menu, derwin(option_menu_win, 4, 53, 9, 1));

    // Clear the screen so only this options menu is visible.
    // list_mutex is held by the caller, so the stats need no locking.
    int active_count = 0;
    size_t total_allocated = 0;
    get_thread_stats(&active_count, &total_allocated);
    erase();
    draw_header_lines("Arrows/j/k: Navigate | Enter: Select | q/Esc: Back to thread list");
    update_status_bar(active_count, total_allocated);
    refresh();

    // Display the details and the menu
    draw_options_window_content(option_menu_win, thread_node);
    post_menu(option_menu);

    // Set to 0 once the thread node has been freed (after "Exit Thread")
    int node_alive = 1;

    int ch;
    while (1) {
        ch = wgetch(option_menu_win);
        if (ch == KEY_RESIZE) {
            resize_term(0, 0);
            // Redraw the background and the options window
            get_thread_stats(&active_count, &total_allocated);
            erase();
            draw_header_lines("Arrows/j/k: Navigate | Enter: Select | q/Esc: Back to thread list");
            update_status_bar(active_count, total_allocated);
            refresh();
            // Unpost first so post_menu() below actually redraws the items
            unpost_menu(option_menu);
            if (node_alive) {
                draw_options_window_content(option_menu_win, thread_node);
            } else {
                werase(option_menu_win);
                box(option_menu_win, 0, 0);
                wrefresh(option_menu_win);
            }
            post_menu(option_menu);
            wrefresh(option_menu_win);
            continue;
        }
        switch (ch) {
            case KEY_DOWN:
            case 'j':
                menu_driver(option_menu, REQ_DOWN_ITEM);
                break;
            case KEY_UP:
            case 'k':
                menu_driver(option_menu, REQ_UP_ITEM);
                break;
            case 'q':
            case 'Q':
            case 27: // Escape key
                // Quit the submenu and return to the thread list
                goto cleanup_options;
            case '\n': // Enter key
            {
                // The thread has already exited; go back to the thread list
                if (!node_alive) {
                    goto cleanup_options;
                }

                ITEM *cur_item = current_item(option_menu);
                const char *option_name = item_name(cur_item);

                if (strcmp(option_name, "Back to Thread List") == 0) {
                    goto cleanup_options;
                } else if (strcmp(option_name, "Exit Thread") == 0) {
                    // Ask for confirmation before freeing the thread's memory
                    if (show_confirmation("Are you sure you want to exit this thread?")) {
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
                        free(thread_node->data->desc);
                        free(thread_node->data);
                        free(thread_node);
                        node_alive = 0;
                    }

                    // The confirmation dialog overlapped this window; redraw it
                    // so the details and menu items are visible again.
                    unpost_menu(option_menu);
                    if (node_alive) {
                        draw_options_window_content(option_menu_win, thread_node);
                    } else {
                        werase(option_menu_win);
                        box(option_menu_win, 0, 0);
                        wrefresh(option_menu_win);
                    }
                    post_menu(option_menu);
                    wrefresh(option_menu_win);

                    if (!node_alive) {
                        show_message_and_wait(option_menu_win, 13, "Thread exited and removed.");
                    }
                } else if (strcmp(option_name, "Read Thread Memory (force page-in)") == 0) {
                    // Signal the thread to read through all its allocated memory.
                    // This forces page-ins if memory was swapped out.
                    thread_node->data->should_read_memory = 1;

                    // Print confirmation
                    show_message_and_wait(option_menu_win, 13,
                                          "Thread signaled to read memory (forcing page-ins).");
                }
                break;
            }
        }
        wrefresh(option_menu_win);
    }

cleanup_options:
    // Clean up and return to thread list
    unpost_menu(option_menu);
    free_menu(option_menu);
    for (int i = 0; i < 3; i++) {
        free_item(option_items[i]);
    }
    free(option_items);
    delwin(option_menu_win);
}

// ---------------------------------------------------------------------------
// Worker thread
// ---------------------------------------------------------------------------

// Thread function for memory allocation
void *memory_allocation_thread(void *arg) {
    thread_data_t *data = (thread_data_t *)arg;
    thread_desc_t *desc = data->desc;
    const size_t increment_mb = 10;
    const size_t increment_bytes = increment_mb * 1024 * 1024;
    size_t allocated = 0;
    int null_count = 0;
    void **blocks = NULL;
    size_t block_count = 0;

    if (desc) {
        desc->state = STATE_ALLOCATING;
    }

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
            if (desc) {
                desc->malloc_failures++;
                if (null_count >= 5) {
                    // Too many consecutive failures; mark the thread as errored
                    desc->state = STATE_ERROR;
                }
            }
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
        if (desc) {
            desc->allocated_mb = allocated / (1024 * 1024);
            desc->state = STATE_ALLOCATING;
        }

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

    // Mark the thread as filled if the target was reached
    if (desc && allocated >= data->total_mb * 1024 * 1024) {
        desc->state = STATE_FILLED;
        desc->allocated_mb = data->total_mb;
    }

    // Wait until we're told to read memory, free memory, or exit
    while (!data->should_free_memory && !data->should_exit) {
        if (data->should_read_memory) {
            if (desc) {
                desc->state = STATE_READING;
            }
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

    if (desc) {
        desc->state = STATE_EXITING;
    }

    // Clean up allocated memory before exiting
    for (size_t i = 0; i < block_count; i++) {
        free(blocks[i]);
    }
    free(blocks);

    if (desc) {
        desc->state = STATE_FREED;
        desc->allocated_mb = 0;
    }

    return NULL;
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

// Handle an allocation selection from the main menu: create a named worker thread.
static void handle_allocate_selection(const char *selected_item_name)
{
    size_t mb_to_allocate = 0;

    if (strcmp(selected_item_name, "Allocate 10MB") == 0) {
        mb_to_allocate = 10;
    } else if (strcmp(selected_item_name, "Allocate 100MB") == 0) {
        mb_to_allocate = 100;
    } else if (strcmp(selected_item_name, "Allocate 1000MB") == 0) {
        mb_to_allocate = 1000;
    }

    if (mb_to_allocate == 0) {
        return;
    }

    // Create a new thread for memory allocation
    pthread_t thread;
    thread_data_t *data = malloc(sizeof(thread_data_t));
    if (!data) {
        set_transient_message("ERROR: Failed to allocate thread data.");
        return;
    }

    data->total_mb = mb_to_allocate;
    data->should_read_memory = 0;
    data->should_exit = 0;
    data->should_free_memory = 0;

    data->desc = malloc(sizeof(thread_desc_t));
    if (!data->desc) {
        free(data);
        set_transient_message("ERROR: Failed to allocate thread description.");
        return;
    }

    // Generate a unique, human readable name such as "MF-10M-1"
    char name_buf[32];
    generate_thread_name(size_label_from_mb(mb_to_allocate), name_buf, sizeof(name_buf));

    snprintf(data->desc->name, sizeof(data->desc->name), "%s", name_buf);
    data->desc->total_mb = mb_to_allocate;
    data->desc->allocated_mb = 0;
    data->desc->state = STATE_ALLOCATING;
    data->desc->created_at = time(NULL);
    data->desc->malloc_failures = 0;

    if (pthread_create(&thread, NULL, memory_allocation_thread, data) != 0) {
        free(data->desc);
        free(data);
        set_transient_message("ERROR: Failed to create thread.");
        return;
    }

    add_thread(thread, data);

    // Show a creation notification
    char msg[96];
    snprintf(msg, sizeof(msg), "Created %s (%zu MB). Press 'v' to view all threads.",
             name_buf, mb_to_allocate);
    set_transient_message(msg);
}

int main() {
    // Initialize ncurses
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);

    // Hide cursor
    curs_set(0);

    // Enable colors if the terminal supports them
    init_colors();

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

    int ch;
    while (1) {
        // Count active threads and total allocated memory for the status bar
        pthread_mutex_lock(&list_mutex);
        int active_count = 0;
        size_t total_allocated = 0;
        get_thread_stats(&active_count, &total_allocated);
        pthread_mutex_unlock(&list_mutex);

        // Redraw the whole screen
        erase();
        draw_header_lines("Arrows/j/k: Navigate | Enter: Select | v: Threads | q: Quit");
        draw_thread_table();

        // Show a transient message (e.g. after creating a thread) above the status bar
        if (transient_message[0] != '\0') {
            mvprintw(LINES - 2, 2, "%s", transient_message);
            transient_message[0] = '\0';
        }

        update_status_bar(active_count, total_allocated);

        // Refresh the main screen first so it does not overwrite the menu
        refresh();

        // Unpost before erasing: post_menu() on an already-posted menu is a
        // no-op, so without this the items would be erased and never redrawn.
        unpost_menu(my_menu);
        werase(menu_win);
        box(menu_win, 0, 0);
        post_menu(my_menu);
        wrefresh(menu_win);

        ch = wgetch(menu_win);
        if (ch == KEY_RESIZE) {
            resize_term(0, 0);
            // Recreate the menu window with new dimensions
            destroy_main_menu(my_menu, menu_win, my_items);
            create_main_menu(&my_menu, &menu_win, &my_items, choices);
            continue;
        }

        switch (ch) {
            case KEY_DOWN:
            case 'j':
                menu_driver(my_menu, REQ_DOWN_ITEM);
                break;
            case KEY_UP:
            case 'k':
                menu_driver(my_menu, REQ_UP_ITEM);
                break;
            case 'v':
            case 'V':
                // Jump straight to the active threads submenu
                show_threads_submenu();
                break;
            case 'q':
            case 'Q':
                // Ask for confirmation before quitting
                if (show_confirmation("Are you sure you want to exit? All memory will be freed.")) {
                    destroy_main_menu(my_menu, menu_win, my_items);
                    endwin();
                    cleanup_threads();
                    return 0;
                }
                break;
            case '\n': // Enter key
            {
                ITEM *cur_item = current_item(my_menu);
                const char *selected_item_name = item_name(cur_item);

                if (strcmp(selected_item_name, "Exit") == 0) {
                    // Ask for confirmation before quitting
                    if (show_confirmation("Are you sure you want to exit? All memory will be freed.")) {
                        destroy_main_menu(my_menu, menu_win, my_items);
                        endwin();
                        cleanup_threads();
                        return 0;
                    }
                } else if (strcmp(selected_item_name, "View Active Threads") == 0) {
                    // Show submenu for active threads
                    show_threads_submenu();
                } else {
                    // Determine which allocation was selected and create the thread
                    handle_allocate_selection(selected_item_name);
                }
                break;
            }
        }
    }

    // Clean up (unreachable, but for safety)
    destroy_main_menu(my_menu, menu_win, my_items);
    endwin();
    cleanup_threads();
    return 0;
}
