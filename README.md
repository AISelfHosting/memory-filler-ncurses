# Memory-Filler-Ncurses

An ncurses program that can be used to fill up memory for testing purposes. This application provides an interactive terminal interface for allocating configurable amounts of memory using pthreads to manage multiple allocation tasks simultaneously.

## Features

- Interactive ncurses-based menu system with hierarchical navigation
- Multiple memory allocation sizes (10MB, 100MB, 1000MB)
- Real-time display of active allocation threads
- Thread-based memory allocation (instead of separate processes)
- Advanced thread management submenu to view and control active threads
- Human-readable thread names (e.g. MF-10M-1) with per-size sequence numbers
- Detailed thread information showing name, state, allocated size and creation time
- Real-time status bar showing system memory/swap usage and total allocated memory
- Colour support when the terminal supports colours
- Confirmation dialogs before exiting threads or quitting the program
- Individual thread control options (exit thread, read memory, show details)
- Memory filled with random data from /dev/urandom for realistic testing
- Graceful cleanup of all allocated memory on exit
- Keyboard navigation with arrow keys and Enter
- Quick exit with 'q' or 'Q' keys

## Dependencies

- `gcc` or compatible C compiler
- `ncurses` development libraries
- `pthread` library (usually included with the system)

On Ubuntu/Debian systems, install dependencies with:
```bash
sudo apt-get install build-essential libncurses-dev
```

On CentOS/RHEL/Fedora systems:
```bash
sudo dnf install gcc ncurses-devel
```

## Building

### Using Make (recommended):
```bash
make
```

### Manual compilation:
```bash
gcc -o memory_filler memory_alloc_with_menu.c -lncurses -lpthread
```

## Running

### Using Make:
```bash
make run
```

### Direct execution:
```bash
./memory_filler
```

## Usage

- Use arrow keys (↑ ↓) or j/k to navigate the menu
- Press Enter to select an allocation option
- Select "Allocate 10MB", "Allocate 100MB", or "Allocate 1000MB" to spawn a new memory allocation thread
- Each selection creates a new pthread that allocates the specified amount of memory
- Press 'q' or 'Q' to quit the program
- The "Active threads" counter shows how many memory allocation threads are currently running
- Select "View Active Threads" to access the thread management submenu
- In the thread submenu, you can see all active threads with their names, states and allocated memory sizes
- From the thread submenu, you can exit individual threads, force them to read their memory (page-in), or view their details

## Architecture

The application uses a main thread to manage the ncurses UI and multiple worker threads for memory allocation tasks:
- **Main thread**: Handles the user interface and manages the list of active allocation threads
- **Worker threads**: Each performs memory allocation in 10MB increments until reaching the target size
- **Thread synchronisation**: Uses mutex locks to safely manage the shared thread list
- **Graceful shutdown**: Signals all worker threads to stop before terminating

## Thread Management Submenu

The application includes an advanced thread management submenu accessible through the main menu:
- **View Active Threads**: Displays all currently running memory allocation threads
- **Thread Information**: Shows the human-readable name, state and allocated memory size for each active thread
- **Thread Control Options**: For each thread, provides options to:
  - Exit the thread (free its allocated memory and terminate, with confirmation)
  - Read thread memory (force page-ins from swap)
  - Show thread details (name, target, allocated size, state, creation time)
  - Return to the thread list
- **Navigation**: Full keyboard navigation support with arrow keys and Enter

## Cleanup

When exiting, the application signals all worker threads to stop and waits for them to finish before releasing all allocated memory and terminating.

## License

This project is licensed under the GNU General Public License v2.0 (GPL-2.0).
