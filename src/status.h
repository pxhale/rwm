#ifndef RWM_STATUS_H
#define RWM_STATUS_H

#include <glib.h>
#include <sys/types.h>
#include <X11/Xlib.h>

typedef struct StatusBar StatusBar;

StatusBar *status_start(char *const command[], int connection);
void status_free(StatusBar *status);
void status_child_exited(StatusBar *status, pid_t pid);
int status_read_fd(const StatusBar *status);
int status_write_fd(const StatusBar *status);
int status_read(StatusBar *status);
void status_write(StatusBar *status);
int status_draw(StatusBar *status, Display *display, Window window, GC gc,
	int min_x, int width, int height, GArray **hits);
void status_click(StatusBar *status, const GArray *hits, const XButtonEvent *event,
	int monitor_x, int monitor_y);

#endif
