# Makefile for memory-filler-ncurses

CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -O2
LDFLAGS = -lncurses -lmenu -lpthread

# Default target
.PHONY: all
all: memory_filler

# Build the executable
memory_filler: memory_alloc_with_menu.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

# Install to system (optional)
PREFIX ?= /usr/local
BINDIR = $(PREFIX)/bin

.PHONY: install
install: memory_filler
	install -m 755 memory_filler $(BINDIR)

.PHONY: uninstall
uninstall:
	rm -f $(BINDIR)/memory_filler

# Clean build artifacts
.PHONY: clean
clean:
	rm -f memory_filler

# Run the program
.PHONY: run
run: memory_filler
	./memory_filler

# Help target
.PHONY: help
help:
	@echo "Usage:"
	@echo "  make          - Build the program"
	@echo "  make run      - Build and run the program"
	@echo "  make clean    - Remove build artifacts"
	@echo "  make install  - Install to system (requires sudo)"
	@echo "  make uninstall - Uninstall from system"