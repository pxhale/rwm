/* Test-only RandR monitor provider; the X server still handles real windows. */
#include <stdio.h>
#include <stdlib.h>

#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>

XRRMonitorInfo *
XRRGetMonitors(Display *display, Window window, Bool active, int *count)
{
	const char *path = getenv("RWM_TEST_MONITORS");
	XRRMonitorInfo *monitors;
	FILE *file;
	int n, i;
	(void)window;
	(void)active;
	if (!path || !(file = fopen(path, "r")))
		return NULL;
	if (fscanf(file, "%d", &n) != 1 || n < 1 || n > 9) {
		fclose(file);
		return NULL;
	}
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

void
XRRFreeMonitors(XRRMonitorInfo *monitors)
{
	free(monitors);
}
