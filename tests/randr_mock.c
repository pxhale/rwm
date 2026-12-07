/* Test-only RandR monitor provider; the X server still handles real windows. */
#include <stdio.h>
#include <stdlib.h>

#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>

/* Return monitor rectangles from RWM_TEST_MONITORS to simulate RandR outputs. */
XRRMonitorInfo *
XRRGetMonitors(Display *display, Window window, Bool active, int *count)
{
	const char *path = getenv("RWM_TEST_MONITORS");
	XRRMonitorInfo *monitors;
	FILE *file;
	int n, i;
	/* Parameters are unused by the deterministic test stub. */
	(void)window;
	(void)active;
	/* Missing/invalid config means no monitors (caller falls back). */
	if (!path || !(file = fopen(path, "r")))
		return NULL;
	if (fscanf(file, "%d", &n) != 1 || n < 1 || n > 9) {
		fclose(file);
		return NULL;
	}
	/* Allocate XRR monitor records filled below from the text file. */
	monitors = calloc((size_t)n, sizeof(*monitors));
	if (!monitors) {
		fclose(file);
		return NULL;
	}
	for (i = 0; i < n; i++) {
		char name[64];
		if (fscanf(file, "%63s %d %d %d %d", name, &monitors[i].x,
		    &monitors[i].y, &monitors[i].width, &monitors[i].height) != 5) {
			free(monitors);
			fclose(file);
			return NULL;
		}
		monitors[i].name = XInternAtom(display, name, False);
	}
	fclose(file);
	*count = n;
	return monitors;
}

/* Free monitor array allocated by the mock. */
void
XRRFreeMonitors(XRRMonitorInfo *monitors)
{
	free(monitors);
}
