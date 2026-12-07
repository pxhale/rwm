# Build rules for rwm and its unit/integration tests.
include config.mk

# Core window manager sources and their corresponding objects.
SRC = src/rwm.c src/helpers.c src/launcher.c src/tree.c src/status.c
OBJ = $(SRC:.c=.o)

# Non-file targets that should always run when requested.
.PHONY: all clean test test-x11

all: rwm

# Link the main rwm binary from all compiled objects.
rwm: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

# Rebuild rwm when core modules or public headers/config change.
src/rwm.o: src/rwm.c src/helpers.h src/tree.h src/status.h config.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/rwm.c

# Pure helper utilities used by layout and tests.
src/helpers.o: src/helpers.c src/helpers.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/helpers.c

# Launcher is a small standalone entry point compiled into the main binary.
src/launcher.o: src/launcher.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/launcher.c

# Binary tree layout engine for automatic tiling.
src/tree.o: src/tree.c src/tree.h src/helpers.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/tree.c

# i3bar JSON status command integration and rendering.
src/status.o: src/status.c src/status.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/status.c

# Build the small C unit test binary for helpers/tree logic.
tests/test_helpers: tests/test_helpers.c src/helpers.c src/helpers.h src/tree.c src/tree.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/test_helpers.c src/helpers.c src/tree.c

# Run pure C unit tests (no X server required).
test: tests/test_helpers
	./tests/test_helpers

# Run end-to-end X11 integration tests against a built rwm binary.
test-x11: rwm
	python3 -B tests/test_shortcut.py
	python3 -B tests/test_wm.py
	python3 -B tests/test_status.py
	python3 -B tests/test_monitors.py

# Remove build artifacts and test binaries.
clean:
	rm -f rwm $(OBJ) tests/test_helpers
