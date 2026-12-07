# Override these at the make command line if X11 is installed elsewhere.
X11INC = /usr/include
X11LIB = /usr/lib

CC = cc
CPPFLAGS = -I$(X11INC) $(shell pkg-config --cflags gio-2.0 xrandr json-glib-1.0 pangoxft)
CFLAGS = -std=c11 -pedantic -Wall -Wextra -O2
LDFLAGS = -L$(X11LIB)
LDLIBS = -lX11 $(shell pkg-config --libs gio-2.0 xrandr json-glib-1.0 pangoxft)
