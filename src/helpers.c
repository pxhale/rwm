#include "helpers.h"

/* Event state also contains mouse buttons; only keyboard modifiers matter. */
unsigned int
clean_modifiers(unsigned int state, unsigned int numlockmask)
{
	const unsigned int modifiers = ShiftMask | LockMask | ControlMask |
		Mod1Mask | Mod2Mask | Mod3Mask | Mod4Mask | Mod5Mask;

	return state & modifiers & ~(LockMask | numlockmask);
}

/* XConfigureWindow reads only the fields selected by the request's mask. */
XWindowChanges
configure_changes(const XConfigureRequestEvent *event)
{
	XWindowChanges changes;

	changes.x = event->x;
	changes.y = event->y;
	changes.width = event->width;
	changes.height = event->height;
	changes.border_width = event->border_width;
	changes.sibling = event->above;
	changes.stack_mode = event->detail;
	return changes;
}

/* A master on the left and an evenly divided stack on the right. */
Geometry
tile_geometry(unsigned int index, unsigned int count, int x, int y,
	int width, int height, int border, int master_percent)
{
	Geometry result = { x, y, width, height };
	int master, top, bottom;

	if (count > 1) {
		master = (int)((long long)width * master_percent / 100);
		if (index == 0) {
			result.width = master;
		} else {
			top = (int)((long long)height * (index - 1) / (count - 1));
			bottom = (int)((long long)height * index / (count - 1));
			result.x += master;
			result.y += top;
			result.width -= master;
			result.height = bottom - top;
		}
	}
	result.width -= 2 * border;
	result.height -= 2 * border;
	if (result.width < 1)
		result.width = 1;
	if (result.height < 1)
		result.height = 1;
	return result;
}
