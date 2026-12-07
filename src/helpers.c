#include "helpers.h"

/* Event state also contains mouse buttons; only keyboard modifiers matter. */
unsigned int
clean_modifiers(unsigned int state, unsigned int numlockmask)
{
	/* Keep only real modifier bits recognized by X. */
	const unsigned int modifiers = ShiftMask | LockMask | ControlMask |
		Mod1Mask | Mod2Mask | Mod3Mask | Mod4Mask | Mod5Mask;

	/* Drop CapsLock and the detected NumLock modifier from comparisons. */
	return state & modifiers & ~(LockMask | numlockmask);
}

/* XConfigureWindow reads only the fields selected by the request's mask. */
XWindowChanges
configure_changes(const XConfigureRequestEvent *event)
{
	XWindowChanges changes;

	/* Copy requested geometry and stacking fields into the X struct. */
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

	/* Split space only when there is more than one tiled client. */
	if (count > 1) {
		master = (int)((long long)width * master_percent / 100);
		/* Index 0 is the master area; others share the right-hand stack. */
		if (index == 0) {
			result.width = master;
		} else {
			/* Use integer proportions so stack rows cover the full height. */
			top = (int)((long long)height * (index - 1) / (count - 1));
			bottom = (int)((long long)height * index / (count - 1));
			result.x += master;
			result.y += top;
			result.width -= master;
			result.height = bottom - top;
		}
	}
	/* Reserve border space and clamp to a valid X window size. */
	result.width -= 2 * border;
	result.height -= 2 * border;
	if (result.width < 1)
		result.width = 1;
	if (result.height < 1)
		result.height = 1;
	return result;
}
