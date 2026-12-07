/* rwm: a small EWMH-aware X11 window manager with tiling/floating workspaces. */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/Xrandr.h>

#include "helpers.h"
#include "tree.h"
#include "status.h"

/* Managed top-level window and the WM state associated with it. */
typedef struct Client Client;
struct Client {
	Window window;
	int x, y, width, height;
	int saved_x, saved_y, saved_width, saved_height, saved_floating;
	int workspace, floating, fullscreen;
	Tree *node;
	Client *next;
};

/* Keybinding entry mapping a modifier+keysym to an action callback. */
typedef struct {
	unsigned int modifiers;
	KeySym keysym;
	void (*action)(int);
	int argument;
} Key;

/* One physical output/monitor with its own bar and assigned workspace. */
typedef struct {
	Atom name;
	int x, y, width, height, workspace;
	Window bar;
	GArray *status_hits;
	int workspace_ends[9];
} Monitor;

/* Action callbacks referenced by config.h keybindings. */
static void quit(int), spawn_terminal(int), spawn_launcher(int);
static void focus_direction(int), move_direction(int), toggle_floating(int), toggle_fullscreen(int);
static void focus_mode(int);
static void close_client(int), view_workspace(int), move_workspace(int);
static void change_master(int), set_layout(int);
#include "../config.h"

/* Small helpers/constants for arrays and fixed workspace count. */
#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define WORKSPACES 9

/* Indices into the interned ICCCM/EWMH atom table. */
enum {
	WM_PROTOCOLS, WM_DELETE, WM_TAKE_FOCUS, WM_STATE,
	NET_SUPPORTED, NET_SUPPORTING_WM_CHECK, NET_WM_NAME, UTF8_STRING,
	NET_CLIENT_LIST, NET_ACTIVE_WINDOW, NET_NUMBER_OF_DESKTOPS,
	NET_CURRENT_DESKTOP, NET_WM_DESKTOP, NET_CLOSE_WINDOW, NET_WM_STATE, NET_WM_FULLSCREEN,
	NET_WM_WINDOW_TYPE, NET_WM_WINDOW_TYPE_DIALOG, NET_ATOM_COUNT
};

/* Atom names interned at startup to avoid repeated string lookups. */
static char *atom_names[NET_ATOM_COUNT] = {
	"WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_TAKE_FOCUS", "WM_STATE",
	"_NET_SUPPORTED", "_NET_SUPPORTING_WM_CHECK", "_NET_WM_NAME", "UTF8_STRING",
	"_NET_CLIENT_LIST", "_NET_ACTIVE_WINDOW", "_NET_NUMBER_OF_DESKTOPS",
	"_NET_CURRENT_DESKTOP", "_NET_WM_DESKTOP", "_NET_CLOSE_WINDOW", "_NET_WM_STATE",
	"_NET_WM_STATE_FULLSCREEN", "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DIALOG"
};

/* Global X connection/state shared by the single-process window manager. */
static Display *display;
static Window root, supporting;
static Atom atoms[NET_ATOM_COUNT];
static Client *clients, *selected, *dragged;
static int workspace, screen_width, screen_height, bar_height, running = 1;
static Monitor *monitors;
static size_t monitor_count, active_monitor;
static int randr_event, randr_available;
/* Per-workspace layout mode: auto tree, master/stack, or floating. */
enum { LAYOUT_AUTO, LAYOUT_MASTER, LAYOUT_FLOATING };
static int workspace_layout[WORKSPACES];
static Tree *workspace_trees[WORKSPACES];
static int master_percent[WORKSPACES] = { 60, 60, 60, 60, 60, 60, 60, 60, 60 };
/* Drag state for Super+mouse move/resize interactions. */
static int drag_button, drag_x, drag_y, drag_client_x, drag_client_y;
static int drag_width, drag_height;
/* Runtime state for key grabs, startup error capture, drawing and status. */
static unsigned int numlockmask;
static int setup_error, owns_root;
static XErrorEvent last_setup_error;
static GC gc;
static XFontStruct *font;
static unsigned long background, foreground, selected_color;
static StatusBar *status;
static volatile sig_atomic_t children_changed;

/* Launcher entry point (same binary, --launcher mode) and core WM helpers. */
int launcher_main(void);
static void arrange(void), draw_bar(void), focus(Client *client);
static void handle_event(XEvent *event);
static int update_monitors(void);

/* SIGCHLD handler: defer reaping to the main loop to keep handler async-safe. */
static void
child_signal(int signal_number)
{
	(void)signal_number;
	children_changed = 1;
}

/* Reap exited children and notify status module if the status command died. */
static void
reap_children(void)
{
	pid_t pid;
	children_changed = 0;
	while ((pid = waitpid(-1, NULL, WNOHANG)) > 0)
		status_child_exited(status, pid);
	if (pid < 0 && errno != ECHILD)
		perror("rwm: cannot reap child process");
}

/* X errors arrive asynchronously; XSync marks the end of startup requests. */
/* Capture startup X errors so setup can fail cleanly after XSync. */
static int
setup_error_handler(Display *dpy, XErrorEvent *event)
{
	(void)dpy;
	setup_error = 1;
	last_setup_error = *event;
	return 0;
}

/* Print a human-readable X error with request/resource context for debugging. */
static void
report_x_error(Display *dpy, const XErrorEvent *event)
{
	char message[256];
	XGetErrorText(dpy, event->error_code, message, sizeof(message));
	fprintf(stderr, "rwm: X error: %s (request %u.%u, resource 0x%lx)\n",
		message, event->request_code, event->minor_code, event->resourceid);
}

/* Runtime errors are logged but should not crash the window manager. */
static int
runtime_error_handler(Display *dpy, XErrorEvent *event)
{
	report_x_error(dpy, event);
	return 0;
}

/* Look up a managed client by its X window ID. */
static Client *
find_client(Window window)
{
	Client *client;
	for (client = clients; client; client = client->next)
		if (client->window == window)
			return client;
	return NULL;
}

/* Set a single CARDINAL property on a window (EWMH desktop/count values). */
static void
set_cardinal(Window window, Atom property, unsigned long value)
{
	XChangeProperty(display, window, property, XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&value, 1);
}

/* Set a single WINDOW property on a window (e.g. active/supporting window). */
static void
set_window(Window window, Atom property, Window value)
{
	XChangeProperty(display, window, property, XA_WINDOW, 32, PropModeReplace,
		(unsigned char *)&value, 1);
}

/* Check whether an XA_ATOM property contains a specific atom value. */
static int
has_atom(Window window, Atom property, Atom wanted)
{
	Atom actual;
	int format;
	unsigned long count, remaining, i;
	unsigned char *data = NULL;
	int found = 0;

	/* Read the atom list (bounded) and scan for the requested value. */
	if (XGetWindowProperty(display, window, property, 0, 1024, False,
	    XA_ATOM, &actual, &format, &count, &remaining, &data) == Success &&
	    actual == XA_ATOM && format == 32) {
		for (i = 0; i < count; i++)
			if (((Atom *)data)[i] == wanted)
				found = 1;
	}
	if (data)
		XFree(data);
	return found;
}

/* Publish the managed window list required by EWMH taskbars/pagers. */
static void
update_client_list(void)
{
	Client *client;
	Window *windows;
	size_t count = 0, i = 0;
	/* Build a flat window array in current management order. */
	for (client = clients; client; client = client->next)
		count++;
	windows = count ? calloc(count, sizeof(*windows)) : NULL;
	if (count && !windows) {
		perror("rwm: cannot allocate client list");
		return;
	}
	for (client = clients; client; client = client->next)
		windows[i++] = client->window;
	XChangeProperty(display, root, atoms[NET_CLIENT_LIST], XA_WINDOW, 32,
		PropModeReplace, (unsigned char *)windows, (int)count);
	free(windows);
}

/* Update ICCCM WM_STATE (Normal/Withdrawn) for a managed window. */
static void
set_wm_state(Client *client, long state)
{
	/* ICCCM WM_STATE tells clients whether the WM considers them withdrawn. */
	long values[] = { state, None };
	XChangeProperty(display, client->window, atoms[WM_STATE], atoms[WM_STATE],
		32, PropModeReplace, (unsigned char *)values, 2);
}

/* Send a WM_PROTOCOLS client message when the window advertises support. */
static int
send_protocol(Client *client, Atom protocol)
{
	Atom *protocols = NULL;
	int count = 0, i, supported = 0;
	XEvent event = { 0 };

	/* Query supported protocols to avoid sending unsolicited messages. */
	if (XGetWMProtocols(display, client->window, &protocols, &count)) {
		for (i = 0; i < count; i++)
			if (protocols[i] == protocol)
				supported = 1;
		XFree(protocols);
	}
	if (supported) {
		/* ICCCM/EWMH client message format for protocol requests. */
		event.xclient.type = ClientMessage;
		event.xclient.window = client->window;
		event.xclient.message_type = atoms[WM_PROTOCOLS];
		event.xclient.format = 32;
		event.xclient.data.l[0] = (long)protocol;
		event.xclient.data.l[1] = CurrentTime;
		XSendEvent(display, client->window, False, NoEventMask, &event);
	}
	return supported;
}

/* Fetch a client title for the bar, preferring _NET_WM_NAME over WM_NAME. */
static void
client_title(Client *client, char *buffer, size_t size)
{
	XTextProperty property = { 0 };
	char *name = NULL;
	buffer[0] = '\0';
	if (!client)
		return;
	/* Try UTF-8 EWMH title first. */
	if (XGetTextProperty(display, client->window, &property, atoms[NET_WM_NAME]) &&
	    property.value && property.format == 8) {
		snprintf(buffer, size, "%.*s", (int)property.nitems, property.value);
		XFree(property.value);
	} else {
		/* Fall back to legacy ICCCM WM_NAME. */
		if (property.value) XFree(property.value);
		if (XFetchName(display, client->window, &name) && name) {
			snprintf(buffer, size, "%s", name);
			XFree(name);
		}
	}
}

/* Return the monitor index showing a workspace, or -1 if none. */
static int
monitor_for_workspace(int number)
{
	size_t i;
	for (i = 0; i < monitor_count; i++)
		if (monitors[i].workspace == number)
			return (int)i;
	return -1;
}

/* Draw one monitor's bar: workspace tags, layout, status/clock, and title. */
static void
draw_monitor_bar(Monitor *monitor)
{
	char text[256], clock_text[64], title[256];
	time_t now = time(NULL);
	struct tm local;
	int x = 0, i, width, clock_width, title_width;

	XSetForeground(display, gc, background);
	XFillRectangle(display, monitor->bar, gc, 0, 0, (unsigned int)monitor->width,
		(unsigned int)bar_height);
	for (i = 0; i < WORKSPACES; i++) {
		snprintf(text, sizeof(text), " %d ", i + 1);
		width = XTextWidth(font, text, (int)strlen(text));
		if (i == monitor->workspace) {
			XSetForeground(display, gc, selected_color);
			XFillRectangle(display, monitor->bar, gc, x, 0, (unsigned int)width,
				(unsigned int)bar_height);
		}
		XSetForeground(display, gc, foreground);
		XDrawString(display, monitor->bar, gc, x, font->ascent + 3, text, (int)strlen(text));
		x += width;
		monitor->workspace_ends[i] = x;
	}
	snprintf(text, sizeof(text), " %s ", selected && selected->fullscreen &&
		selected->workspace == monitor->workspace ? "[X]" :
		workspace_layout[monitor->workspace] == LAYOUT_FLOATING ? "[F]" :
		workspace_layout[monitor->workspace] == LAYOUT_MASTER ? "[]=" : "[A]");
	XSetForeground(display, gc, foreground);
	XDrawString(display, monitor->bar, gc, x, font->ascent + 3, text, (int)strlen(text));
	x += XTextWidth(font, text, (int)strlen(text));
	if (localtime_r(&now, &local) &&
	    !status && strftime(clock_text, sizeof(clock_text), "%Y-%m-%d %H:%M", &local)) {
		clock_width = XTextWidth(font, clock_text, (int)strlen(clock_text)) + 8;
		XDrawString(display, monitor->bar, gc, monitor->width - clock_width + 4,
			font->ascent + 3, clock_text, (int)strlen(clock_text));
	} else {
		clock_width = 0;
	}
	if (status)
		clock_width = status_draw(status, display, monitor->bar, gc,
			x, monitor->width, bar_height, &monitor->status_hits);
	client_title(selected && selected->workspace == monitor->workspace ? selected : NULL,
		title, sizeof(title));
	title_width = monitor->width - x - clock_width;
	if (title_width > 0) {
		XRectangle clip = { (short)x, 0, (unsigned short)title_width,
			(unsigned short)bar_height };
		XSetClipRectangles(display, gc, 0, 0, &clip, 1, Unsorted);
		XDrawString(display, monitor->bar, gc, x + 4, font->ascent + 3,
			title, (int)strlen(title));
		XSetClipMask(display, gc, None);
	}
}

/* Redraw bars on all monitors. */
static void
draw_bar(void)
{
	size_t i;
	for (i = 0; i < monitor_count; i++)
		draw_monitor_bar(&monitors[i]);
}

/* Focus a client (or root), updating borders, input focus, and EWMH state. */
static void
focus(Client *client)
{
	XWMHints *hints;
	int accepts_input = 1;
	if (client && client->workspace != workspace) {
		int monitor = monitor_for_workspace(client->workspace);
		if (monitor < 0)
			client = NULL;
		else {
			active_monitor = (size_t)monitor;
			workspace = client->workspace;
			set_cardinal(root, atoms[NET_CURRENT_DESKTOP], (unsigned long)workspace);
		}
	}
	if (selected && selected != client)
		XSetWindowBorder(display, selected->window, background);
	selected = client;
	if (client) {
		XSetWindowBorder(display, client->window, selected_color);
		hints = XGetWMHints(display, client->window);
		if (hints) {
			if ((hints->flags & InputHint) && !hints->input)
				accepts_input = 0;
			XFree(hints);
		}
		if (accepts_input)
			XSetInputFocus(display, client->window, RevertToPointerRoot, CurrentTime);
		send_protocol(client, atoms[WM_TAKE_FOCUS]);
		set_window(root, atoms[NET_ACTIVE_WINDOW], client->window);
		XRaiseWindow(display, client->window);
		if (!client->fullscreen)
			XRaiseWindow(display, monitors[active_monitor].bar);
	} else {
		XSetInputFocus(display, root, RevertToPointerRoot, CurrentTime);
		XDeleteProperty(display, root, atoms[NET_ACTIVE_WINDOW]);
	}
	draw_bar();
}

/* Return the first client on the current workspace in management order. */
static Client *
first_visible(void)
{
	Client *client;
	for (client = clients; client; client = client->next)
		if (client->workspace == workspace)
			return client;
	return NULL;
}

/* Apply size hints (for floating/fullscreen-exempt cases) and move/resize. */
static void
resize_client(Client *client, int x, int y, int width, int height)
{
	XSizeHints hints;
	long supplied;
	int base_width = 0, base_height = 0;

	/* Floating clients may request minimum/maximum sizes and resize steps. */
	if (!client->fullscreen &&
	    (client->floating || workspace_layout[client->workspace] == LAYOUT_FLOATING) &&
	    XGetWMNormalHints(display, client->window, &hints, &supplied)) {
		if (hints.flags & PBaseSize) {
			base_width = hints.base_width;
			base_height = hints.base_height;
		} else if (hints.flags & PMinSize) {
			base_width = hints.min_width;
			base_height = hints.min_height;
		}
		if (hints.flags & PResizeInc) {
			if (hints.width_inc > 0 && width > base_width)
				width -= (width - base_width) % hints.width_inc;
			if (hints.height_inc > 0 && height > base_height)
				height -= (height - base_height) % hints.height_inc;
		}
		if (hints.flags & PMinSize) {
			if (width < hints.min_width) width = hints.min_width;
			if (height < hints.min_height) height = hints.min_height;
		}
		if (hints.flags & PMaxSize) {
			if (hints.max_width > 0 && width > hints.max_width) width = hints.max_width;
			if (hints.max_height > 0 && height > hints.max_height) height = hints.max_height;
		}
	}
	client->x = x;
	client->y = y;
	client->width = width > 0 ? width : 1;
	client->height = height > 0 ? height : 1;
	XMoveResizeWindow(display, client->window, client->x, client->y,
		(unsigned int)client->width, (unsigned int)client->height);
}

/* Recompute layout for all monitors/workspaces and restack bars/fullscreen. */
static void
arrange(void)
{
	Client *client;
	unsigned int count, index;
	Geometry geometry;
	size_t i;

	for (client = clients; client; client = client->next) {
		if (monitor_for_workspace(client->workspace) < 0)
			XMoveWindow(display, client->window, -2 * (client->width + (int)border_width), client->y);
	}
	for (i = 0; i < monitor_count; i++) {
		Monitor *monitor = &monitors[i];
		int ws = monitor->workspace;
		tree_arrange(workspace_trees[ws], (Geometry){ monitor->x, monitor->y + bar_height,
			monitor->width, monitor->height - bar_height });
		count = index = 0;
		for (client = clients; client; client = client->next)
			if (client->workspace == ws && !client->floating && !client->fullscreen)
				count++;
		for (client = clients; client; client = client->next) {
			if (client->workspace != ws) continue;
			if (client->fullscreen) {
			XSetWindowBorderWidth(display, client->window, 0);
			resize_client(client, monitor->x, monitor->y, monitor->width, monitor->height);
		} else if (client->floating || workspace_layout[ws] == LAYOUT_FLOATING) {
			XSetWindowBorderWidth(display, client->window, border_width);
			resize_client(client, client->x, client->y, client->width, client->height);
		} else {
			XSetWindowBorderWidth(display, client->window, border_width);
			if (workspace_layout[ws] == LAYOUT_MASTER) {
				geometry = tile_geometry(index++, count, monitor->x, monitor->y + bar_height,
					monitor->width, monitor->height - bar_height, (int)border_width, master_percent[ws]);
			} else {
				geometry = client->node->geometry;
				geometry.width -= 2 * (int)border_width;
				geometry.height -= 2 * (int)border_width;
			}
			resize_client(client, geometry.x, geometry.y, geometry.width, geometry.height);
		}
		}
		XRaiseWindow(display, monitor->bar);
		for (client = clients; client; client = client->next)
			if (client->workspace == ws && client->fullscreen)
				XRaiseWindow(display, client->window);
	}
	if (selected && selected->fullscreen)
		XRaiseWindow(display, selected->window);
	draw_bar();
}

/* Find the leftmost leaf in a layout tree. */
static Tree *
first_leaf(Tree *node)
{
	while (node && !node->client)
		node = node->first;
	return node;
}

/* Insert a client into the workspace autotiling tree near the selection. */
static int
insert_tiled(Client *client)
{
	Tree **root = &workspace_trees[client->workspace];
	Tree *target = selected && selected != client &&
		selected->workspace == client->workspace ? selected->node : NULL;
	int horizontal;
	if (!target)
		target = first_leaf(*root);
	horizontal = !target || target->geometry.width >= target->geometry.height;
	client->node = tree_insert(root, target, client, horizontal);
	if (!client->node) {
		fprintf(stderr, "rwm: cannot allocate autotiling node\n");
		return 0;
	}
	return 1;
}

/* Remove a client from the autotiling tree if it is currently tiled. */
static void
remove_tiled(Client *client)
{
	if (client->node) {
		tree_remove(&workspace_trees[client->workspace], client->node);
		client->node = NULL;
	}
}

/* Grab Super+Button1/3 for mouse move/resize across NumLock variants. */
static void
grab_buttons(Client *client)
{
	unsigned int masks[] = { 0, LockMask, numlockmask, LockMask | numlockmask };
	size_t i;
	for (i = 0; i < LENGTH(masks); i++) {
		XGrabButton(display, Button1, Mod4Mask | masks[i], client->window, False,
			ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
			GrabModeAsync, GrabModeAsync, None, None);
		XGrabButton(display, Button3, Mod4Mask | masks[i], client->window, False,
			ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
			GrabModeAsync, GrabModeAsync, None, None);
	}
}

/* Adopt a top-level window: allocate client state, select events, map it. */
static void
manage(Window window, XWindowAttributes *attributes)
{
	Client *client, **tail;
	Window transient;
	XSizeHints hints;
	long supplied;
	Atom actual;
	int format;
	unsigned long count, remaining;
	unsigned char *data = NULL;

	if (attributes->override_redirect || attributes->class == InputOnly || find_client(window))
		return;
	client = calloc(1, sizeof(*client));
	if (!client) {
		perror("rwm: cannot allocate client");
		return;
	}
	client->window = window;
	client->x = attributes->x;
	client->y = attributes->y;
	client->width = attributes->width;
	client->height = attributes->height;
	client->workspace = workspace;
	if (XGetWindowProperty(display, window, atoms[NET_WM_DESKTOP], 0, 1, False,
	    XA_CARDINAL, &actual, &format, &count, &remaining, &data) == Success &&
	    actual == XA_CARDINAL && format == 32 && count &&
	    *(unsigned long *)data < WORKSPACES)
		client->workspace = (int)*(unsigned long *)data;
	if (data)
		XFree(data);
	client->floating = XGetTransientForHint(display, window, &transient) ||
		has_atom(window, atoms[NET_WM_WINDOW_TYPE], atoms[NET_WM_WINDOW_TYPE_DIALOG]);
	if (XGetWMNormalHints(display, window, &hints, &supplied) &&
	    (hints.flags & PMinSize) && (hints.flags & PMaxSize) &&
	    hints.min_width == hints.max_width && hints.min_height == hints.max_height)
		client->floating = 1;
	if (!client->floating && !insert_tiled(client))
		client->floating = 1;
	for (tail = &clients; *tail; tail = &(*tail)->next)
		;
	*tail = client;
	XSelectInput(display, window, EnterWindowMask | PropertyChangeMask | StructureNotifyMask);
	grab_buttons(client);
	set_wm_state(client, NormalState);
	set_cardinal(window, atoms[NET_WM_DESKTOP], (unsigned long)client->workspace);
	update_client_list();
	XMapWindow(display, window);
	if (client->workspace == workspace)
		focus(client);
	if (has_atom(window, atoms[NET_WM_STATE], atoms[NET_WM_FULLSCREEN])) {
		client->saved_x = client->x;
		client->saved_y = client->y;
		client->saved_width = client->width;
		client->saved_height = client->height;
		client->saved_floating = client->floating;
		client->fullscreen = 1;
	}
	arrange();
}

/* Stop managing a window and update focus/layout/EWMH state. */
static void
unmanage(Client *client, int destroyed)
{
	Client **link;
	if (!destroyed) {
		XUngrabButton(display, AnyButton, AnyModifier, client->window);
		XSetWindowBorderWidth(display, client->window, 0);
		set_wm_state(client, WithdrawnState);
	}
	for (link = &clients; *link && *link != client; link = &(*link)->next)
		;
	if (*link)
		*link = client->next;
	if (dragged == client)
		dragged = NULL;
	remove_tiled(client);
	if (selected == client)
		selected = NULL;
	free(client);
	update_client_list();
	if (!selected)
		focus(first_visible());
	arrange();
}

/* Fork+exec a command with a clean session and no inherited WM fds. */
static void
spawn(char *const command[])
{
	pid_t child = fork();
	if (child < 0) {
		perror("rwm: cannot fork");
		return;
	}
	if (child == 0) {
		struct sigaction action = { 0 };
		action.sa_handler = SIG_DFL;
		sigemptyset(&action.sa_mask);
		if (sigaction(SIGCHLD, &action, NULL) < 0 || setsid() < 0) {
			perror("rwm: cannot prepare child process");
			_exit(EXIT_FAILURE);
		}
		if (sigaction(SIGPIPE, &action, NULL) < 0) {
			perror("rwm: cannot reset SIGPIPE");
			_exit(EXIT_FAILURE);
		}
		if (close(ConnectionNumber(display)) < 0) {
			perror("rwm: cannot close inherited X connection");
			_exit(EXIT_FAILURE);
		}
		execvp(command[0], command);
		perror("rwm: cannot execute terminal or launcher");
		_exit(EXIT_FAILURE);
	}
}

/* Quit the main loop cleanly. */
static void quit(int argument) { (void)argument; running = 0; }
/* Launch the configured terminal command. */
static void spawn_terminal(int argument) { (void)argument; spawn(terminal); }
/* Launch the built-in launcher as a separate process of the same binary. */
static void
spawn_launcher(int argument)
{
	char *const command[] = { "/proc/self/exe", "--launcher", NULL };
	(void)argument;
	spawn(command);
}

/* Find a focus/move target client by tree neighbor or geometric fallback. */
static Client *
neighbor_client(int direction)
{
	Client *client, *best = NULL;
	long long best_distance = LLONG_MAX, best_offset = LLONG_MAX;
	if (!selected) return NULL;
	if (selected->node && workspace_layout[workspace] == LAYOUT_AUTO) {
		Tree *neighbor = tree_neighbor(workspace_trees[workspace], selected->node,
			(enum Direction)direction);
		if (neighbor) return neighbor->client;
	}
	for (client = clients; client; client = client->next) {
		long long dx, dy, distance, offset;
		if (client == selected || monitor_for_workspace(client->workspace) < 0)
			continue;
		dx = (long long)client->x * 2 + client->width -
			((long long)selected->x * 2 + selected->width);
		dy = (long long)client->y * 2 + client->height -
			((long long)selected->y * 2 + selected->height);
		if ((direction == LEFT && dx >= 0) || (direction == RIGHT && dx <= 0) ||
		    (direction == UP && dy >= 0) || (direction == DOWN && dy <= 0))
			continue;
		distance = direction == LEFT || direction == RIGHT ? llabs(dx) : llabs(dy);
		offset = direction == LEFT || direction == RIGHT ? llabs(dy) : llabs(dx);
		if (distance < best_distance || (distance == best_distance && offset < best_offset)) {
			best = client;
			best_distance = distance;
			best_offset = offset;
		}
	}
	return best;
}

/* Find the nearest monitor in a direction for cross-monitor navigation. */
static int
neighbor_monitor(int direction)
{
	Monitor *current = &monitors[active_monitor];
	long long best = LLONG_MAX;
	int found = -1;
	size_t i;
	for (i = 0; i < monitor_count; i++) {
		long long dx, dy, distance;
		Monitor *candidate = &monitors[i];
		if (i == active_monitor) continue;
		dx = (long long)candidate->x * 2 + candidate->width -
			((long long)current->x * 2 + current->width);
		dy = (long long)candidate->y * 2 + candidate->height -
			((long long)current->y * 2 + current->height);
		if ((direction == LEFT && dx >= 0) || (direction == RIGHT && dx <= 0) ||
		    (direction == UP && dy >= 0) || (direction == DOWN && dy <= 0))
			continue;
		distance = llabs(dx) + llabs(dy);
		if (distance < best) {
			best = distance;
			found = (int)i;
		}
	}
	return found;
}

/* Move focus to neighbor client, or to adjacent monitor when at edge. */
static void
focus_direction(int direction)
{
	Client *client = neighbor_client(direction);
	int monitor;
	if (client) {
		focus(client);
	} else if ((monitor = neighbor_monitor(direction)) >= 0) {
		active_monitor = (size_t)monitor;
		workspace = monitors[active_monitor].workspace;
		set_cardinal(root, atoms[NET_CURRENT_DESKTOP], (unsigned long)workspace);
		focus(first_visible());
	}
}

/* Move/swap the selected client, or send it to a neighboring monitor. */
static void
move_direction(int direction)
{
	Client *other;
	Client **left, **right, *next;
	Tree *node;
	if (!selected || selected->fullscreen) return;
	if (selected->floating || workspace_layout[workspace] == LAYOUT_FLOATING) {
		int dx = direction == LEFT ? -30 : direction == RIGHT ? 30 : 0;
		int dy = direction == UP ? -30 : direction == DOWN ? 30 : 0;
		resize_client(selected, selected->x + dx, selected->y + dy,
			selected->width, selected->height);
		return;
	}
	other = neighbor_client(direction);
	if ((!other && neighbor_monitor(direction) >= 0) ||
	    (other && other->workspace != selected->workspace)) {
		int destination = other ? other->workspace :
			monitors[neighbor_monitor(direction)].workspace;
		remove_tiled(selected);
		selected->workspace = destination;
		if (!insert_tiled(selected)) {
			selected->floating = 1;
		}
		set_cardinal(selected->window, atoms[NET_WM_DESKTOP],
			(unsigned long)selected->workspace);
		focus(selected);
		arrange();
		return;
	}
	if (!other || !other->node || !selected->node) return;
	node = selected->node;
	selected->node = other->node;
	other->node = node;
	selected->node->client = selected;
	other->node->client = other;
	/* Master/stack uses client-list order; keep both layouts in sync. */
	for (left = &clients; *left && *left != selected; left = &(*left)->next)
		;
	for (right = &clients; *right && *right != other; right = &(*right)->next)
		;
	if (selected->next == other) {
		*left = other;
		selected->next = other->next;
		other->next = selected;
	} else if (other->next == selected) {
		*right = selected;
		other->next = selected->next;
		selected->next = other;
	} else {
		next = selected->next;
		selected->next = other->next;
		other->next = next;
		*left = other;
		*right = selected;
	}
	update_client_list();
	arrange();
}

/* Toggle floating mode for the selected client, updating the tiling tree. */
static void
toggle_floating(int argument)
{
	(void)argument;
	if (selected && !selected->fullscreen) {
		if (selected->floating) {
			if (!insert_tiled(selected)) return;
			selected->floating = 0;
		} else {
			remove_tiled(selected);
			selected->floating = 1;
		}
		arrange();
		if (selected->floating)
			XRaiseWindow(display, selected->window);
	}
}

/* Switch focus between tiled and floating layers on the workspace. */
static void
focus_mode(int argument)
{
	Client *client;
	(void)argument;
	if (!selected || workspace_layout[workspace] == LAYOUT_FLOATING) return;
	for (client = clients; client; client = client->next) {
		if (client->workspace == workspace && client->floating != selected->floating) {
			focus(client);
			return;
		}
	}
}

/* Adjust master area size (percent) for master/stack layout. */
static void
change_master(int delta)
{
	int next = master_percent[workspace] + delta;
	if (next >= 10 && next <= 90) {
		master_percent[workspace] = next;
		arrange();
	}
}

/* Set the current workspace layout mode and re-arrange windows. */
static void
set_layout(int layout)
{
	workspace_layout[workspace] = layout;
	arrange();
}

/* Enter/leave fullscreen, preserving/restoring geometry and EWMH state. */
static void
set_fullscreen(Client *client, int enabled)
{
	Atom actual, *list = NULL, *updated;
	int format;
	unsigned long count = 0, remaining, i, n = 0;
	unsigned char *data = NULL;

	if (!client || enabled == client->fullscreen)
		return;
	if (XGetWindowProperty(display, client->window, atoms[NET_WM_STATE], 0,
	    1024, False, XA_ATOM, &actual, &format, &count, &remaining, &data) == Success &&
	    actual == XA_ATOM && format == 32)
		list = (Atom *)data;
	else
		count = 0;
	updated = calloc(count + 1, sizeof(*updated));
	if (!updated) {
		perror("rwm: cannot update fullscreen state");
		if (data) XFree(data);
		return;
	}
	/* Preserve unrelated EWMH state atoms when changing fullscreen. */
	for (i = 0; i < count; i++)
		if (list[i] != atoms[NET_WM_FULLSCREEN])
			updated[n++] = list[i];
	if (enabled)
		updated[n++] = atoms[NET_WM_FULLSCREEN];
	XChangeProperty(display, client->window, atoms[NET_WM_STATE], XA_ATOM, 32,
		PropModeReplace, (unsigned char *)updated, (int)n);
	free(updated);
	if (data) XFree(data);
	if (enabled) {
		client->saved_x = client->x;
		client->saved_y = client->y;
		client->saved_width = client->width;
		client->saved_height = client->height;
		client->saved_floating = client->floating;
	} else {
		client->x = client->saved_x;
		client->y = client->saved_y;
		client->width = client->saved_width;
		client->height = client->saved_height;
		client->floating = client->saved_floating;
	}
	client->fullscreen = enabled;
	arrange();
}

/* Keybinding wrapper to toggle fullscreen on the selected client. */
static void toggle_fullscreen(int argument)
{
	(void)argument;
	if (selected) set_fullscreen(selected, !selected->fullscreen);
}

/* Ask a client to close politely, falling back to XKillClient if needed. */
static void
request_close(Client *client)
{
	if (client && !send_protocol(client, atoms[WM_DELETE]))
		XKillClient(display, client->window);
}

/* Keybinding wrapper to close the focused client. */
static void
close_client(int argument)
{
	(void)argument;
	request_close(selected);
}

/* Switch view to a workspace, moving monitors/assignment as needed. */
static void
view_workspace(int target)
{
	int monitor;
	if (target < 0 || target >= WORKSPACES || target == workspace)
		return;
	monitor = monitor_for_workspace(target);
	if (monitor >= 0)
		active_monitor = (size_t)monitor;
	else
		monitors[active_monitor].workspace = target;
	workspace = target;
	set_cardinal(root, atoms[NET_CURRENT_DESKTOP], (unsigned long)workspace);
	focus(NULL);
	arrange();
	focus(first_visible());
}

/* Move the selected client to another workspace. */
static void
move_workspace(int target)
{
	if (!selected || target < 0 || target >= WORKSPACES || target == selected->workspace)
		return;
	remove_tiled(selected);
	selected->workspace = target;
	if (!selected->floating && !insert_tiled(selected))
		selected->floating = 1;
	set_cardinal(selected->window, atoms[NET_WM_DESKTOP], (unsigned long)target);
	if (target != workspace) {
		focus(NULL);
		arrange();
		focus(first_visible());
	}
}

/* Detect NumLock modifier mask so key grabs work with NumLock on/off. */
static int
find_numlockmask(void)
{
	XModifierKeymap *map = XGetModifierMapping(display);
	KeyCode numlock = XKeysymToKeycode(display, XK_Num_Lock);
	int modifier, slot;
	if (!map) {
		fprintf(stderr, "rwm: cannot read the X modifier map\n");
		return 0;
	}
	numlockmask = 0;
	for (modifier = 0; modifier < 8; modifier++)
		for (slot = 0; slot < map->max_keypermod; slot++)
			if (numlock && map->modifiermap[modifier * map->max_keypermod + slot] == numlock)
				numlockmask |= 1U << modifier;
	XFreeModifiermap(map);
	return 1;
}

/* Grab configured keybindings on the root window for all lock variants. */
static int
grab_keys(void)
{
	size_t i, j;
	if (!find_numlockmask())
		return 0;
	for (i = 0; i < LENGTH(keys); i++) {
		KeyCode code = XKeysymToKeycode(display, keys[i].keysym);
		unsigned int combinations[] = { 0, LockMask, numlockmask, LockMask | numlockmask };
		if (!code) {
			fprintf(stderr, "rwm: no keycode for configured keysym 0x%lx\n", keys[i].keysym);
			return 0;
		}
		for (j = 0; j < LENGTH(combinations); j++)
			XGrabKey(display, code, keys[i].modifiers | combinations[j], root,
				False, GrabModeAsync, GrabModeAsync);
	}
	return 1;
}

/* Resolve a named X color to a pixel value in the default colormap. */
static int
allocate_color(const char *name, unsigned long *pixel)
{
	XColor color, exact;
	if (!XAllocNamedColor(display, DefaultColormap(display, DefaultScreen(display)),
	    name, &color, &exact)) {
		fprintf(stderr, "rwm: cannot allocate color %s\n", name);
		return 0;
	}
	*pixel = color.pixel;
	return 1;
}

/* Refresh monitor list from RandR (or fallback) and (re)create bars. */
static int
update_monitors(void)
{
	XRRMonitorInfo *info = NULL;
	int ninfo = 0, count = 0, i, j;
	Monitor *next;
	int used[WORKSPACES] = { 0 };
	Atom active_name = monitor_count ? monitors[active_monitor].name : None;
	size_t next_active = 0;
	XSetWindowAttributes attributes;

	if (randr_available)
		info = XRRGetMonitors(display, root, True, &ninfo);
	if (!info || ninfo == 0) {
		if (randr_available)
			fprintf(stderr, "rwm: RandR reported no active monitors; using the root screen\n");
		if (info) XRRFreeMonitors(info);
		info = NULL;
		ninfo = 1;
	}
	if (ninfo > WORKSPACES) {
		fprintf(stderr, "rwm: more monitors than available workspaces\n");
		if (info) XRRFreeMonitors(info);
		return 0;
	}
	next = calloc((size_t)ninfo, sizeof(*next));
	if (!next) {
		perror("rwm: cannot allocate monitor list");
		if (info) XRRFreeMonitors(info);
		return 0;
	}
	for (i = 0; i < ninfo; i++) {
		Monitor candidate = { 0 };
		candidate.name = info ? info[i].name : None;
		candidate.x = info ? info[i].x : 0;
		candidate.y = info ? info[i].y : 0;
		candidate.width = info ? info[i].width : screen_width;
		candidate.height = info ? info[i].height : screen_height;
		if (candidate.width <= 0 || candidate.height <= 0) continue;
		for (j = 0; j < count; j++)
			if (next[j].x == candidate.x && next[j].y == candidate.y &&
			    next[j].width == candidate.width && next[j].height == candidate.height)
				break;
		if (j != count) continue;
		candidate.workspace = -1;
		for (j = 0; j < (int)monitor_count; j++) {
			if (monitors[j].name == candidate.name && !used[monitors[j].workspace]) {
				candidate.workspace = monitors[j].workspace;
				candidate.bar = monitors[j].bar;
				candidate.status_hits = monitors[j].status_hits;
				used[candidate.workspace] = 1;
				monitors[j].bar = None;
				monitors[j].status_hits = NULL;
				break;
			}
		}
		if (candidate.name == active_name) next_active = (size_t)count;
		next[count++] = candidate;
	}
	if (info) XRRFreeMonitors(info);
	if (!count) {
		fprintf(stderr, "rwm: no usable monitor geometry\n");
		free(next);
		return 0;
	}
	for (i = 0; i < count; i++) {
		if (next[i].workspace < 0) {
			for (j = 0; j < WORKSPACES && used[j]; j++) ;
			next[i].workspace = j;
			used[j] = 1;
		}
		if (!next[i].bar) {
			attributes.override_redirect = True;
			attributes.background_pixel = background;
			attributes.event_mask = ExposureMask | ButtonPressMask;
			next[i].bar = XCreateWindow(display, root, next[i].x, next[i].y,
				(unsigned int)next[i].width, (unsigned int)bar_height, 0,
				CopyFromParent, InputOutput, CopyFromParent,
				CWOverrideRedirect | CWBackPixel | CWEventMask, &attributes);
			XStoreName(display, next[i].bar, "rwm bar");
			XMapRaised(display, next[i].bar);
		} else {
			XMoveResizeWindow(display, next[i].bar, next[i].x, next[i].y,
				(unsigned int)next[i].width, (unsigned int)bar_height);
		}
	}
	for (i = 0; i < (int)monitor_count; i++)
		if (monitors[i].bar) {
			XDestroyWindow(display, monitors[i].bar);
			if (monitors[i].status_hits) g_array_free(monitors[i].status_hits, TRUE);
		}
	free(monitors);
	monitors = next;
	monitor_count = (size_t)count;
	active_monitor = next_active;
	workspace = monitors[active_monitor].workspace;
	set_cardinal(root, atoms[NET_CURRENT_DESKTOP], (unsigned long)workspace);
	return 1;
}

/* Initialize WM state, grab keys, allocate resources, and adopt windows. */
static int
setup(void)
{
	Window returned_root, returned_parent, *windows = NULL;
	unsigned int count = 0, i;
	XWindowAttributes window_attributes;
	int randr_error, major = 1, minor = 5;
	Atom supported[] = { atoms[NET_SUPPORTED], atoms[NET_SUPPORTING_WM_CHECK],
		atoms[NET_WM_NAME], atoms[NET_CLIENT_LIST], atoms[NET_ACTIVE_WINDOW],
		atoms[NET_NUMBER_OF_DESKTOPS], atoms[NET_CURRENT_DESKTOP], atoms[NET_WM_DESKTOP],
		atoms[NET_CLOSE_WINDOW],
		atoms[NET_WM_STATE], atoms[NET_WM_FULLSCREEN], atoms[NET_WM_WINDOW_TYPE],
		atoms[NET_WM_WINDOW_TYPE_DIALOG] };

	XSetErrorHandler(setup_error_handler);
	/* Only one client may redirect top-level map and configure requests. */
	XSelectInput(display, root, SubstructureRedirectMask | SubstructureNotifyMask |
		StructureNotifyMask | ButtonPressMask);
	XSync(display, False);
	if (setup_error) {
		if (last_setup_error.error_code == BadAccess)
			fprintf(stderr, "rwm: another window manager is already running\n");
		else
			report_x_error(display, &last_setup_error);
		return 0;
	}
	owns_root = 1;
	if (!grab_keys()) {
		XSync(display, False);
		return 0;
	}
	XSync(display, False);
	if (setup_error) {
		fprintf(stderr, "rwm: cannot grab a configured key\n");
		report_x_error(display, &last_setup_error);
		return 0;
	}
	font = XLoadQueryFont(display, font_name);
	if (!font) {
		fprintf(stderr, "rwm: cannot load font %s\n", font_name);
		return 0;
	}
	if (!allocate_color(color_background, &background) ||
	    !allocate_color(color_foreground, &foreground) ||
	    !allocate_color(color_selected, &selected_color))
		return 0;
	bar_height = font->ascent + font->descent + 6;
	screen_width = DisplayWidth(display, DefaultScreen(display));
	screen_height = DisplayHeight(display, DefaultScreen(display));
	gc = XCreateGC(display, root, 0, NULL);
	if (!gc) {
		fprintf(stderr, "rwm: cannot create bar graphics context\n");
		return 0;
	}
	XSetFont(display, gc, font->fid);
	randr_available = XRRQueryExtension(display, &randr_event, &randr_error) &&
		XRRQueryVersion(display, &major, &minor) && (major > 1 || (major == 1 && minor >= 5));
	if (randr_available)
		XRRSelectInput(display, root, RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask |
			RROutputChangeNotifyMask | RRResourceChangeNotifyMask);
	else
		fprintf(stderr, "rwm: RandR 1.5 unavailable; using the root screen as one monitor\n");
	if (!update_monitors()) return 0;
	status = status_start(status_command, ConnectionNumber(display));
	if (status_command[0] && !status) return 0;
	supporting = XCreateSimpleWindow(display, root, 0, 0, 1, 1, 0, 0, 0);
	set_window(root, atoms[NET_SUPPORTING_WM_CHECK], supporting);
	set_window(supporting, atoms[NET_SUPPORTING_WM_CHECK], supporting);
	XChangeProperty(display, supporting, atoms[NET_WM_NAME], atoms[UTF8_STRING], 8,
		PropModeReplace, (const unsigned char *)"rwm", 3);
	XChangeProperty(display, root, atoms[NET_SUPPORTED], XA_ATOM, 32, PropModeReplace,
		(unsigned char *)supported, (int)LENGTH(supported));
	set_cardinal(root, atoms[NET_NUMBER_OF_DESKTOPS], WORKSPACES);
	set_cardinal(root, atoms[NET_CURRENT_DESKTOP], 0);
	update_client_list();
	XSync(display, False);
	if (setup_error) {
		fprintf(stderr, "rwm: cannot initialize X resources\n");
		report_x_error(display, &last_setup_error);
		return 0;
	}
	XSetErrorHandler(runtime_error_handler);
	/* Adopt already-mapped ordinary children when replacing a previous WM. */
	if (!XQueryTree(display, root, &returned_root, &returned_parent, &windows, &count)) {
		fprintf(stderr, "rwm: cannot query root window\n");
		return 0;
	}
	for (i = 0; i < count; i++)
		if (windows[i] != supporting &&
		    XGetWindowAttributes(display, windows[i], &window_attributes) &&
		    window_attributes.map_state == IsViewable)
			manage(windows[i], &window_attributes);
	if (windows) XFree(windows);
	draw_bar();
	return 1;
}

/* Handle client configure requests while enforcing tiled layout rules. */
static void
configure_request(XConfigureRequestEvent *request)
{
	Client *client = find_client(request->window);
	XWindowChanges changes = configure_changes(request);
	XEvent reply = { 0 };
	if (!client) {
		XConfigureWindow(display, request->window, request->value_mask, &changes);
	} else if ((client->floating || workspace_layout[client->workspace] == LAYOUT_FLOATING) &&
	           !client->fullscreen) {
		if (request->value_mask & CWX) client->x = request->x;
		if (request->value_mask & CWY) client->y = request->y;
		if (request->value_mask & CWWidth) client->width = request->width;
		if (request->value_mask & CWHeight) client->height = request->height;
		arrange();
	} else {
		/* ICCCM requires a synthetic notification when a request is denied. */
		reply.xconfigure.type = ConfigureNotify;
		reply.xconfigure.display = display;
		reply.xconfigure.event = client->window;
		reply.xconfigure.window = client->window;
		reply.xconfigure.x = client->x;
		reply.xconfigure.y = client->y;
		reply.xconfigure.width = client->width;
		reply.xconfigure.height = client->height;
		reply.xconfigure.border_width = client->fullscreen ? 0 : (int)border_width;
		reply.xconfigure.above = None;
		reply.xconfigure.override_redirect = False;
		XSendEvent(display, client->window, False, StructureNotifyMask, &reply);
	}
}

/* Dispatch one X event to the appropriate WM handler. */
static void
handle_event(XEvent *event)
{
	Client *client;
	size_t i;
	if (randr_available && (event->type == randr_event + RRScreenChangeNotify ||
	    event->type == randr_event + RRNotify)) {
		XRRUpdateConfiguration(event);
		if (update_monitors()) {
			if (selected && monitor_for_workspace(selected->workspace) < 0) focus(NULL);
			arrange();
			if (selected) focus(selected);
			else focus(first_visible());
		}
		return;
	}
	switch (event->type) {
	case MapRequest: {
		XWindowAttributes attributes;
		client = find_client(event->xmaprequest.window);
		if (client) {
			XMapWindow(display, client->window);
			arrange();
		} else if (XGetWindowAttributes(display, event->xmaprequest.window, &attributes)) {
			if (attributes.override_redirect || attributes.class == InputOnly)
				XMapWindow(display, event->xmaprequest.window);
			else
				manage(event->xmaprequest.window, &attributes);
		}
		break;
	}
	case ConfigureRequest:
		configure_request(&event->xconfigurerequest);
		break;
	case ConfigureNotify:
		if (event->xconfigure.window == root &&
		    (screen_width != event->xconfigure.width || screen_height != event->xconfigure.height)) {
			screen_width = event->xconfigure.width;
			screen_height = event->xconfigure.height;
			if (update_monitors()) arrange();
		}
		break;
	case DestroyNotify:
		if ((client = find_client(event->xdestroywindow.window)))
			unmanage(client, 1);
		break;
	case UnmapNotify:
		if ((client = find_client(event->xunmap.window)))
			unmanage(client, 0);
		break;
	case EnterNotify:
		client = find_client(event->xcrossing.window);
		if (client && monitor_for_workspace(client->workspace) >= 0 &&
		    event->xcrossing.mode == NotifyNormal && client != selected)
			focus(client);
		break;
	case PropertyNotify:
		if (event->xproperty.window == (selected ? selected->window : None) &&
		    (event->xproperty.atom == XA_WM_NAME || event->xproperty.atom == atoms[NET_WM_NAME]))
			draw_bar();
		break;
	case Expose:
		if (event->xexpose.count == 0)
			for (i = 0; i < monitor_count; i++)
				if (event->xexpose.window == monitors[i].bar)
					draw_monitor_bar(&monitors[i]);
		break;
	case KeyPress: {
		KeySym symbol = XLookupKeysym(&event->xkey, 0);
		for (i = 0; i < LENGTH(keys); i++)
			if (symbol == keys[i].keysym &&
			    clean_modifiers(event->xkey.state, numlockmask) ==
			    clean_modifiers(keys[i].modifiers, numlockmask))
				keys[i].action(keys[i].argument);
		break;
	}
	case ButtonPress:
		/* Bar click: switch active monitor/workspace or forward status click. */
		for (i = 0; i < monitor_count; i++)
			if (event->xbutton.window == monitors[i].bar) break;
		if (i < monitor_count) {
			size_t j;
			active_monitor = i;
			workspace = monitors[i].workspace;
			set_cardinal(root, atoms[NET_CURRENT_DESKTOP], (unsigned long)workspace);
			for (j = 0; j < WORKSPACES; j++)
				if (event->xbutton.x < monitors[i].workspace_ends[j]) {
					view_workspace((int)j);
					break;
				}
			if (!selected || selected->workspace != workspace)
				focus(first_visible());
			status_click(status, monitors[i].status_hits, &event->xbutton,
				monitors[i].x, monitors[i].y);
		} else if ((client = find_client(event->xbutton.window)) && !client->fullscreen) {
			/* Super+mouse on a tiled window turns it floating for drag operations. */
			focus(client);
			if (!client->floating && workspace_layout[workspace] != LAYOUT_FLOATING) {
				remove_tiled(client);
				client->floating = 1;
				arrange();
			}
			dragged = client;
			drag_button = event->xbutton.button;
			drag_x = event->xbutton.x_root;
			drag_y = event->xbutton.y_root;
			drag_client_x = client->x;
			drag_client_y = client->y;
			drag_width = client->width;
			drag_height = client->height;
			XRaiseWindow(display, client->window);
		}
		break;
	case MotionNotify:
		/* Drag state was captured on press; button determines move vs resize. */
		if (dragged) {
			int dx = event->xmotion.x_root - drag_x;
			int dy = event->xmotion.y_root - drag_y;
			if (drag_button == Button1)
				resize_client(dragged, drag_client_x + dx, drag_client_y + dy,
					drag_width, drag_height);
			else if (drag_button == Button3)
				resize_client(dragged, drag_client_x, drag_client_y,
					drag_width + dx, drag_height + dy);
		}
		break;
	case ButtonRelease:
		dragged = NULL;
		break;
	case ClientMessage:
		client = find_client(event->xclient.window);
		/* EWMH clients request changes via messages rather than editing WM state. */
		if (client && event->xclient.message_type == atoms[NET_WM_STATE] &&
		    (event->xclient.data.l[1] == (long)atoms[NET_WM_FULLSCREEN] ||
		     event->xclient.data.l[2] == (long)atoms[NET_WM_FULLSCREEN])) {
			long action = event->xclient.data.l[0];
			if (action >= 0 && action <= 2)
				set_fullscreen(client, action == 2 ? !client->fullscreen : action == 1);
		} else if (client && event->xclient.message_type == atoms[NET_CLOSE_WINDOW]) {
			request_close(client);
		} else if (client && event->xclient.message_type == atoms[NET_ACTIVE_WINDOW]) {
			if (client->workspace != workspace)
				view_workspace(client->workspace);
			focus(client);
		} else if (event->xclient.message_type == atoms[NET_CURRENT_DESKTOP]) {
			view_workspace((int)event->xclient.data.l[0]);
		} else if (client && event->xclient.message_type == atoms[NET_WM_DESKTOP] &&
		           event->xclient.data.l[0] >= 0 && event->xclient.data.l[0] < WORKSPACES) {
			remove_tiled(client);
			client->workspace = (int)event->xclient.data.l[0];
			if (!client->floating && !insert_tiled(client))
				client->floating = 1;
			set_cardinal(client->window, atoms[NET_WM_DESKTOP], (unsigned long)client->workspace);
			if (client == selected && client->workspace != workspace)
				focus(NULL);
			arrange();
			if (!selected) focus(first_visible());
		}
		break;
	}
}

/* Release managed resources and restore windows before exiting. */
static void
cleanup(void)
{
	Client *client;
	if (!owns_root)
		return;
	while ((client = clients)) {
		clients = client->next;
		XMoveWindow(display, client->window, client->x, client->y);
		XSetWindowBorderWidth(display, client->window, 0);
		XUngrabButton(display, AnyButton, AnyModifier, client->window);
		free(client);
	}
	for (int i = 0; i < WORKSPACES; i++) {
		tree_free(workspace_trees[i]);
		workspace_trees[i] = NULL;
	}
	XDeleteProperty(display, root, atoms[NET_ACTIVE_WINDOW]);
	XDeleteProperty(display, root, atoms[NET_CLIENT_LIST]);
	XDeleteProperty(display, root, atoms[NET_SUPPORTED]);
	XDeleteProperty(display, root, atoms[NET_SUPPORTING_WM_CHECK]);
	XDeleteProperty(display, root, atoms[NET_NUMBER_OF_DESKTOPS]);
	XDeleteProperty(display, root, atoms[NET_CURRENT_DESKTOP]);
	if (supporting) XDestroyWindow(display, supporting);
	if (gc) XFreeGC(display, gc);
	for (size_t i = 0; i < monitor_count; i++)
		if (monitors[i].bar) {
			XDestroyWindow(display, monitors[i].bar);
			if (monitors[i].status_hits) g_array_free(monitors[i].status_hits, TRUE);
		}
	free(monitors);
	status_free(status);
	if (font) XFreeFont(display, font);
}

/* Program entry: set up WM or launcher mode, then run the event loop. */
int
main(int argc, char **argv)
{
	XEvent event;
	struct sigaction action = { 0 };
	struct pollfd descriptors[3];
	int result, nfds, status_input, status_output;

	if (argc == 2 && strcmp(argv[1], "--launcher") == 0)
		return launcher_main();
	if (argc != 1) {
		fprintf(stderr, "usage: rwm [--launcher]\n");
		return EXIT_FAILURE;
	}
	action.sa_handler = child_signal;
	sigemptyset(&action.sa_mask);
	if (sigaction(SIGCHLD, &action, NULL) < 0) {
		perror("rwm: cannot configure child reaping");
		return EXIT_FAILURE;
	}
	action.sa_handler = SIG_IGN;
	if (sigaction(SIGPIPE, &action, NULL) < 0) {
		perror("rwm: cannot configure SIGPIPE");
		return EXIT_FAILURE;
	}
	display = XOpenDisplay(NULL);
	if (!display) {
		fprintf(stderr, "rwm: cannot open display (check DISPLAY and X authorization)\n");
		return EXIT_FAILURE;
	}
	root = DefaultRootWindow(display);
	if (!XInternAtoms(display, atom_names, NET_ATOM_COUNT, False, atoms)) {
		fprintf(stderr, "rwm: cannot initialize X atoms\n");
		XCloseDisplay(display);
		return EXIT_FAILURE;
	}
	if (!setup()) {
		cleanup();
		XCloseDisplay(display);
		return EXIT_FAILURE;
	}
	/* Main event loop: drain X events, then poll X/status fds until next wake. */
	while (running) {
		if (children_changed) reap_children();
		while (running && XPending(display)) {
			XNextEvent(display, &event);
			handle_event(&event);
		}
		if (!running) break;
		XFlush(display);
		descriptors[0] = (struct pollfd){ ConnectionNumber(display), POLLIN, 0 };
		nfds = 1;
		status_input = status_read_fd(status);
		status_output = status_write_fd(status);
		if (status_input >= 0) descriptors[nfds++] = (struct pollfd){ status_input, POLLIN, 0 };
		if (status_output >= 0) descriptors[nfds++] = (struct pollfd){ status_output, POLLOUT, 0 };
		result = poll(descriptors, (nfds_t)nfds, 1000);
		if (result < 0 && errno != EINTR) {
			perror("rwm: cannot wait for X events");
			running = 0;
			cleanup();
			XCloseDisplay(display);
			return EXIT_FAILURE;
		}
		if (result > 0 && (descriptors[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
			fprintf(stderr, "rwm: X server connection closed\n");
			return EXIT_FAILURE;
		}
		/* Service status pipe readiness; timeout also refreshes clock/bar. */
		for (int i = 1; i < nfds; i++) {
			if (descriptors[i].fd == status_input && descriptors[i].revents &&
			    status_read(status))
				draw_bar();
			if (descriptors[i].fd == status_output && descriptors[i].revents)
				status_write(status);
		}
		if (result == 0) draw_bar();
	}
	cleanup();
	XCloseDisplay(display);
	return EXIT_SUCCESS;
}
