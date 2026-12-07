include config.mk

SRC = src/rwm.c src/helpers.c src/launcher.c src/tree.c src/status.c
OBJ = $(SRC:.c=.o)

.PHONY: all clean test test-x11

all: rwm

rwm: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/rwm.o: src/rwm.c src/helpers.h src/tree.h src/status.h config.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/rwm.c

src/helpers.o: src/helpers.c src/helpers.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/helpers.c

src/launcher.o: src/launcher.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/launcher.c

src/tree.o: src/tree.c src/tree.h src/helpers.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/tree.c

src/status.o: src/status.c src/status.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/status.c

tests/test_helpers: tests/test_helpers.c src/helpers.c src/helpers.h src/tree.c src/tree.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/test_helpers.c src/helpers.c src/tree.c

test: tests/test_helpers
	./tests/test_helpers

test-x11: rwm
	python3 -B tests/test_shortcut.py
	python3 -B tests/test_wm.py
	python3 -B tests/test_status.py
	python3 -B tests/test_monitors.py

clean:
	rm -f rwm $(OBJ) tests/test_helpers
