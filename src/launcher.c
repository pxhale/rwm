#define _POSIX_C_SOURCE 200809L

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <gio/gio.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#define MAX_QUERY 256
#define ROWS 8

typedef struct {
	GAppInfo *app;
	char *folded_name;
} Entry;

static void
free_entry(gpointer pointer)
{
	Entry *entry = pointer;
	g_object_unref(entry->app);
	g_free(entry->folded_name);
	g_free(entry);
}

static gint
compare_entries(gconstpointer a, gconstpointer b)
{
	const Entry *left = *(Entry *const *)a;
	const Entry *right = *(Entry *const *)b;
	return g_utf8_collate(g_app_info_get_display_name(left->app),
		g_app_info_get_display_name(right->app));
}

static GPtrArray *
desktop_entries(void)
{
	GList *apps = g_app_info_get_all(), *item;
	GPtrArray *entries = g_ptr_array_new_with_free_func(free_entry);
	for (item = apps; item; item = item->next) {
		GAppInfo *app = item->data;
		const char *name = g_app_info_get_display_name(app);
		if (name && g_app_info_should_show(app)) {
			Entry *entry = g_new0(Entry, 1);
			entry->app = g_object_ref(app);
			entry->folded_name = g_utf8_casefold(name, -1);
			g_ptr_array_add(entries, entry);
		}
	}
	g_list_free_full(apps, g_object_unref);
	g_ptr_array_sort(entries, compare_entries);
	return entries;
}

static void
filter_entries(GPtrArray *entries, GPtrArray *matches, const char *query)
{
	char *folded = g_utf8_casefold(query, -1);
	guint i;
	g_ptr_array_set_size(matches, 0);
	for (i = 0; i < entries->len; i++) {
		Entry *entry = g_ptr_array_index(entries, i);
		if (strstr(entry->folded_name, folded))
			g_ptr_array_add(matches, entry);
	}
	g_free(folded);
}

static void
draw_launcher(Display *display, Window window, GC gc, XFontSet font,
	GPtrArray *matches, const char *query, unsigned int selection,
	int width, int row_height, unsigned long background, unsigned long foreground,
	unsigned long highlight)
{
	char line[MAX_QUERY + 16];
	unsigned int start = selection / ROWS * ROWS, i;
	XSetForeground(display, gc, background);
	XFillRectangle(display, window, gc, 0, 0, (unsigned int)width,
		(unsigned int)(row_height * (ROWS + 1)));
	XSetForeground(display, gc, foreground);
	snprintf(line, sizeof(line), "Search: %s", query);
	Xutf8DrawString(display, window, font, gc, 6, row_height - 5, line, (int)strlen(line));
	if (!matches->len) {
		const char *message = "No matching applications";
		Xutf8DrawString(display, window, font, gc, 6, 2 * row_height - 5,
			message, (int)strlen(message));
	}
	for (i = start; i < matches->len && i < start + ROWS; i++) {
		Entry *entry = g_ptr_array_index(matches, i);
		const char *name = g_app_info_get_display_name(entry->app);
		int y = (int)(i - start + 1) * row_height;
		if (i == selection) {
			XSetForeground(display, gc, highlight);
			XFillRectangle(display, window, gc, 0, y, (unsigned int)width,
				(unsigned int)row_height);
		}
		XSetForeground(display, gc, foreground);
		Xutf8DrawString(display, window, font, gc, 6, y + row_height - 5,
			name, (int)strlen(name));
	}
	XFlush(display);
}

int
launcher_main(void)
{
	Display *display;
	Window root, window;
	XSetWindowAttributes attributes;
	XFontSet font;
	XFontSetExtents *extents;
	XIM input_method;
	XIC input_context = NULL;
	GPtrArray *entries, *matches;
	GAppInfo *chosen = NULL;
	GC gc;
	XColor color, exact;
	unsigned long background, foreground, highlight;
	char **missing, *default_string;
	int missing_count, width, row_height, tries, done = 0, status = EXIT_SUCCESS;
	char query[MAX_QUERY] = "";
	unsigned int selection = 0;
	XEvent event;

	if (!setlocale(LC_CTYPE, "")) {
		fprintf(stderr, "rwm launcher: cannot set locale\n");
		return EXIT_FAILURE;
	}
	XSetLocaleModifiers("");
	display = XOpenDisplay(NULL);
	if (!display) {
		fprintf(stderr, "rwm launcher: cannot open display\n");
		return EXIT_FAILURE;
	}
	root = DefaultRootWindow(display);
	font = XCreateFontSet(display, "fixed", &missing, &missing_count, &default_string);
	if (missing) XFreeStringList(missing);
	if (!font) {
		fprintf(stderr, "rwm launcher: cannot load font set\n");
		XCloseDisplay(display);
		return EXIT_FAILURE;
	}
	if (!XAllocNamedColor(display, DefaultColormap(display, DefaultScreen(display)),
	    "#222222", &color, &exact)) {
		fprintf(stderr, "rwm launcher: cannot allocate background color\n");
		XFreeFontSet(display, font);
		XCloseDisplay(display);
		return EXIT_FAILURE;
	}
	background = color.pixel;
	if (!XAllocNamedColor(display, DefaultColormap(display, DefaultScreen(display)),
	    "#eeeeee", &color, &exact)) {
		fprintf(stderr, "rwm launcher: cannot allocate text color\n");
		XFreeFontSet(display, font);
		XCloseDisplay(display);
		return EXIT_FAILURE;
	}
	foreground = color.pixel;
	if (!XAllocNamedColor(display, DefaultColormap(display, DefaultScreen(display)),
	    "#285577", &color, &exact)) {
		fprintf(stderr, "rwm launcher: cannot allocate selection color\n");
		XFreeFontSet(display, font);
		XCloseDisplay(display);
		return EXIT_FAILURE;
	}
	highlight = color.pixel;
	width = DisplayWidth(display, DefaultScreen(display));
	extents = XExtentsOfFontSet(font);
	row_height = extents->max_logical_extent.height + 8;
	attributes.override_redirect = True;
	attributes.background_pixel = background;
	attributes.event_mask = ExposureMask | KeyPressMask;
	window = XCreateWindow(display, root, 0, 0, (unsigned int)width,
		(unsigned int)(row_height * (ROWS + 1)), 0, CopyFromParent, InputOutput,
		CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &attributes);
	XStoreName(display, window, "rwm launcher");
	gc = XCreateGC(display, window, 0, NULL);
	if (!gc) {
		fprintf(stderr, "rwm launcher: cannot create graphics context\n");
		XDestroyWindow(display, window);
		XFreeFontSet(display, font);
		XCloseDisplay(display);
		return EXIT_FAILURE;
	}
	input_method = XOpenIM(display, NULL, NULL, NULL);
	if (input_method)
		input_context = XCreateIC(input_method, XNInputStyle,
			XIMPreeditNothing | XIMStatusNothing, XNClientWindow, window,
			XNFocusWindow, window, NULL);
	entries = desktop_entries();
	matches = g_ptr_array_new();
	filter_entries(entries, matches, query);
	XMapRaised(display, window);
	XSync(display, False);
	for (tries = 0; tries < 50; tries++) {
		struct timespec delay = { 0, 10000000 };
		if (XGrabKeyboard(display, window, True, GrabModeAsync, GrabModeAsync,
		    CurrentTime) == GrabSuccess)
			break;
		nanosleep(&delay, NULL);
	}
	if (tries == 50) {
		fprintf(stderr, "rwm launcher: cannot grab keyboard\n");
		status = EXIT_FAILURE;
		done = 1;
	}
	if (input_context) XSetICFocus(input_context);
	while (!done) {
		KeySym symbol = NoSymbol;
		char text[64];
		int length = 0;
		Status lookup_status;
		XNextEvent(display, &event);
		if (XFilterEvent(&event, window))
			continue;
		if (event.type == Expose) {
			draw_launcher(display, window, gc, font, matches, query, selection,
				width, row_height, background, foreground, highlight);
		} else if (event.type == KeyPress) {
			if (input_context)
				length = Xutf8LookupString(input_context, &event.xkey, text,
					(int)sizeof(text) - 1, &symbol, &lookup_status);
			else
				length = XLookupString(&event.xkey, text, (int)sizeof(text) - 1,
					&symbol, NULL);
			if (symbol == XK_Escape) {
				done = 1;
			} else if (symbol == XK_Return || symbol == XK_KP_Enter) {
				if (matches->len)
					chosen = g_object_ref(((Entry *)g_ptr_array_index(matches, selection))->app);
				done = 1;
			} else if (symbol == XK_Down) {
				if (selection + 1 < matches->len) selection++;
			} else if (symbol == XK_Up) {
				if (selection) selection--;
			} else if (symbol == XK_BackSpace) {
				char *previous = g_utf8_find_prev_char(query, query + strlen(query));
				if (previous) *previous = '\0';
				filter_entries(entries, matches, query);
				selection = 0;
			} else if (length > 0 && length < (int)sizeof(text) &&
			           strlen(query) + (size_t)length < sizeof(query)) {
				text[length] = '\0';
				if (g_utf8_validate(text, length, NULL) && !g_ascii_iscntrl(text[0])) {
					strcat(query, text);
					filter_entries(entries, matches, query);
					selection = 0;
				}
			}
			if (!done)
				draw_launcher(display, window, gc, font, matches, query, selection,
					width, row_height, background, foreground, highlight);
		}
	}
	XUngrabKeyboard(display, CurrentTime);
	if (input_context) XDestroyIC(input_context);
	if (input_method) XCloseIM(input_method);
	XFreeGC(display, gc);
	XDestroyWindow(display, window);
	XFreeFontSet(display, font);
	XCloseDisplay(display);
	g_ptr_array_free(matches, TRUE);
	g_ptr_array_free(entries, TRUE);
	if (chosen) {
		GError *error = NULL;
		GAppLaunchContext *context = g_app_launch_context_new();
		/* Prefer the nested X server over an inherited Wayland session. */
		g_app_launch_context_unsetenv(context, "WAYLAND_DISPLAY");
		g_app_launch_context_setenv(context, "GDK_BACKEND", "x11");
		g_app_launch_context_setenv(context, "QT_QPA_PLATFORM", "xcb");
		g_app_launch_context_setenv(context, "XDG_SESSION_TYPE", "x11");
		if (!g_app_info_launch(chosen, NULL, context, &error)) {
			fprintf(stderr, "rwm launcher: cannot launch %s: %s\n",
				g_app_info_get_display_name(chosen), error ? error->message : "unknown error");
			if (error) g_error_free(error);
			status = EXIT_FAILURE;
		}
		g_object_unref(context);
		g_object_unref(chosen);
	}
	return status;
}
