#ifndef RWM_HELPERS_H
#define RWM_HELPERS_H

#include <X11/Xlib.h>

/* Axis-aligned rectangle used for layout and window geometry calculations. */
typedef struct {
	int x, y, width, height;
} Geometry;

/* Strip lock/mouse bits so key comparisons ignore NumLock/CapsLock state. */
unsigned int clean_modifiers(unsigned int state, unsigned int numlockmask);
/* Convert an X configure request into the fields XConfigureWindow expects. */
XWindowChanges configure_changes(const XConfigureRequestEvent *event);
/* Compute a master/stack tile rectangle for one client in a monitor workspace. */
Geometry tile_geometry(unsigned int index, unsigned int count, int x, int y,
	int width, int height, int border, int master_percent);

#endif
