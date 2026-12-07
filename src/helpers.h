#ifndef RWM_HELPERS_H
#define RWM_HELPERS_H

#include <X11/Xlib.h>

typedef struct {
	int x, y, width, height;
} Geometry;

unsigned int clean_modifiers(unsigned int state, unsigned int numlockmask);
XWindowChanges configure_changes(const XConfigureRequestEvent *event);
Geometry tile_geometry(unsigned int index, unsigned int count, int x, int y,
	int width, int height, int border, int master_percent);

#endif
