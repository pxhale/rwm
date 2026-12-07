include config.mk

SRC = src/rwm.c src/helpers.c src/launcher.c
OBJ = $(SRC:.c=.o)

.PHONY: all clean test test-x11

all: rwm

rwm: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/rwm.o: src/rwm.c src/helpers.h config.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/rwm.c

src/helpers.o: src/helpers.c src/helpers.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/helpers.c

src/launcher.o: src/launcher.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/launcher.c

tests/test_helpers: tests/test_helpers.c src/helpers.c src/helpers.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/test_helpers.c src/helpers.c

test: tests/test_helpers
	./tests/test_helpers

test-x11: rwm
	python3 -B tests/test_shortcut.py
	python3 -B tests/test_wm.py

clean:
	rm -f rwm $(OBJ) tests/test_helpers
