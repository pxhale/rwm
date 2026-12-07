#ifndef RWM_STATUS_H
#define RWM_STATUS_H

#include <glib.h>
#include <sys/types.h>
#include <X11/Xlib.h>

/* Opaque status state: owns the child process, pipes, parser and last frame. */
typedef struct StatusBar StatusBar;

/* Start an i3bar-compatible status command and wire its pipes into the WM. */
StatusBar *status_start(char *const command[], int connection);
/* Release status resources and stop the child command if still running. */
void status_free(StatusBar *status);
/* Mark the child as reaped when the main SIGCHLD handler observes its exit. */
void status_child_exited(StatusBar *status, pid_t pid);
/* File descriptors polled by the WM event loop for read/write readiness. */
int status_read_fd(const StatusBar *status);
int status_write_fd(const StatusBar *status);
/* Read and parse available status output; returns non-zero when redraw is needed. */
int status_read(StatusBar *status);
/* Flush queued click events to the status command's stdin. */
void status_write(StatusBar *status);
/* Render the latest status frame into the bar and record clickable block hits. */
int status_draw(StatusBar *status, Display *display, Window window, GC gc,
	int min_x, int width, int height, GArray **hits);
/* Translate a bar click into an i3bar click event JSON message. */
void status_click(StatusBar *status, const GArray *hits, const XButtonEvent *event,
	int monitor_x, int monitor_y);

#endif
