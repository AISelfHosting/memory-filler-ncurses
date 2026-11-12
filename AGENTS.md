# Memory-Filler-Ncurses Project Documentation

## Project Overview

This is a C-based terminal application that uses ncurses to create a menu-driven interface for allocating memory in different sizes. The program is designed for testing purposes, allowing users to fill up system memory with allocations of 10MB, 100MB, or 1000MB to simulate memory pressure conditions.

The application spawns pthreads for each memory allocation request, with the main thread managing the ncurses UI and tracking active threads. Each allocation thread fills memory in 10MB increments from `/dev/urandom` until reaching the target size or encountering allocation failures.

## Architecture

The program follows a main-thread + worker-thread model:
- **Main Thread**: Manages the ncurses UI, menu navigation, and thread tracking via volatile flag fields
- **Worker Threads**: Handle actual memory allocation tasks independently, each filling memory from `/dev/urandom`
- **Flag-Based Communication**: Worker threads respond to `should_read_memory`, `should_exit`, and `should_free_memory` flags set by the main thread
- **Thread Tracking**: Maintains a linked list of thread IDs and their `thread_data_t` control structures

## Key Features

- Interactive ncurses menu interface with arrow key / j / k navigation
- Three allocation levels: 10MB, 100MB, and 1000MB
- Semantic thread names (e.g. MF-10M-1, MF-100M-2) with per-size sequence numbers
- Per-thread state tracking (Allocating, Ready, Reading, Freed, Exiting, Error)
- Real-time thread table on the main screen showing name, state and size
- Bottom status bar with system memory/swap statistics, thread count and total allocated memory
- Color support when the terminal supports colors
- Confirmation dialogs before exiting a thread or quitting the program
- Per-thread "Exit Thread" option — signals a specific thread to free its memory and exit
- Per-thread "Read Thread Memory (force page-in)" option — forces the thread to read one byte from every 4KB page across all its allocated blocks, triggering page-ins from swap
- Light blue title for each menu level (main menu, thread list, thread options), with the screen cleared on entering a submenu so only the current menu is visible
- Malloc failure tracking with an ERROR state after repeated failures
- Graceful cleanup of all allocated memory and worker threads on exit
- Support for quitting with 'q' or 'Q' keys, and jumping to the thread list with 'v'

## Building and Running

### Prerequisites
- C compiler (gcc, clang, etc.)
- ncurses development libraries (with menu support)
- POSIX-compliant system (for pthreads, nanosleep, etc.)

### Build Instructions
```bash
# Install ncurses development libraries (Ubuntu/Debian)
sudo apt-get install libncurses-dev

# Compile the program
make
# or manually:
gcc -Wall -Wextra -std=c99 -O2 -o memory_filler memory_alloc_with_menu.c -lncurses -lmenu -lpthread

# Run the program
./memory_filler
```

### Usage
- Use arrow keys or j/k to navigate the menus
- Press Enter to select an allocation option
- Press 'q' or 'Q' to quit the program (asks for confirmation)
- Press 'v' to jump directly to the thread list submenu
- Select "View Active Threads" to see running threads and manage them per-thread
- Each allocation option spawns a new thread that allocates the specified amount of memory

## Development Conventions

- Standard C99 syntax and conventions
- Proper memory management with malloc/free
- Flag-based inter-thread communication (no shared mutexes on hot paths)
- Structured error handling for allocation failures
- Linked list implementation for dynamic thread tracking
- Clean resource cleanup on exit
- `volatile` access for reading allocated pages to prevent compiler optimization

## File Structure

- `memory_alloc_with_menu.c`: Main application source code
- `Makefile`: Build configuration
- `README.md`: Basic project description
- `LICENSE`: GNU GPL v2 license terms
- `.gitignore`: Git ignore patterns

## Important Notes

- The program is designed for testing and should be used carefully to avoid system instability
- Memory allocations are held until the program exits or a thread is explicitly told to free memory
- The "Read Thread Memory" feature is intended to force page-ins from swap for swapped-out pages
- Worker threads poll their flags every 100ms, so exit/read signals have up to 100ms latency
- The application properly handles cleanup of all resources on normal exit
