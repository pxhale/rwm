/* Compile-time configuration: edit this file and rebuild. */

/* Terminal command launched by the spawn_terminal keybinding. */
static char *const terminal[] = { "kitty", "-o", "linux_display_server=x11", NULL };
/* Set to e.g. { "i3status", NULL } to read an i3bar JSON status stream. */
static char *const status_command[] = { NULL };
/* Window border width in pixels for managed tiled/floating windows. */
static const unsigned int border_width = 2;
/* X core font name used for the bar and launcher text. */
static const char font_name[] = "fixed";
/* Bar/background color for unfocused windows and normal bar areas. */
static const char color_background[] = "#222222";
/* Foreground text/border color for focused UI elements. */
static const char color_foreground[] = "#eeeeee";
/* Highlight color for the focused window border and active workspace. */
static const char color_selected[] = "#285577";

/* Bind one key to view a workspace and Shift+key to move the focused client there. */
#define WORKSPACE_KEYS(key, number) \
	{ Mod4Mask, key, view_workspace, number }, \
	{ Mod4Mask | ShiftMask, key, move_workspace, number }

/* Keyboard bindings: modifier mask, keysym, action callback, and action argument. */
static const Key keys[] = {
	/* modifiers             keysym       action          argument */
	{ Mod4Mask,              XK_Return,   spawn_terminal, 0 },
	{ Mod4Mask,              XK_d,        spawn_launcher, 0 },
	{ Mod4Mask,              XK_j,        focus_direction, LEFT },
	{ Mod4Mask,              XK_k,        focus_direction, DOWN },
	{ Mod4Mask,              XK_l,        focus_direction, UP },
	{ Mod4Mask,              XK_semicolon, focus_direction, RIGHT },
	{ Mod4Mask,              XK_Left,     focus_direction, LEFT },
	{ Mod4Mask,              XK_Down,     focus_direction, DOWN },
	{ Mod4Mask,              XK_Up,       focus_direction, UP },
	{ Mod4Mask,              XK_Right,    focus_direction, RIGHT },
	{ Mod4Mask | ShiftMask,  XK_j,        move_direction, LEFT },
	{ Mod4Mask | ShiftMask,  XK_k,        move_direction, DOWN },
	{ Mod4Mask | ShiftMask,  XK_l,        move_direction, UP },
	{ Mod4Mask | ShiftMask,  XK_semicolon, move_direction, RIGHT },
	{ Mod4Mask | ShiftMask,  XK_Left,     move_direction, LEFT },
	{ Mod4Mask | ShiftMask,  XK_Down,     move_direction, DOWN },
	{ Mod4Mask | ShiftMask,  XK_Up,       move_direction, UP },
	{ Mod4Mask | ShiftMask,  XK_Right,    move_direction, RIGHT },
	{ Mod4Mask | ControlMask, XK_h,       change_master, -5 },
	{ Mod4Mask | ControlMask, XK_l,       change_master,  5 },
	{ Mod4Mask,              XK_e,        set_layout,     0 },
	{ Mod4Mask,              XK_t,        set_layout,     1 },
	{ Mod4Mask | ControlMask, XK_space,    set_layout,     2 },
	{ Mod4Mask,              XK_space,    focus_mode,     0 },
	{ Mod4Mask | ShiftMask,  XK_space,    toggle_floating, 0 },
	{ Mod4Mask,              XK_f,        toggle_fullscreen, 0 },
	{ Mod4Mask | ShiftMask,  XK_c,        close_client,   0 },
	{ Mod4Mask | ShiftMask,  XK_q,        close_client,   0 },
	{ Mod4Mask | ShiftMask,  XK_e,        quit,           0 },
	WORKSPACE_KEYS(XK_1, 0),
	WORKSPACE_KEYS(XK_2, 1),
	WORKSPACE_KEYS(XK_3, 2),
	WORKSPACE_KEYS(XK_4, 3),
	WORKSPACE_KEYS(XK_5, 4),
	WORKSPACE_KEYS(XK_6, 5),
	WORKSPACE_KEYS(XK_7, 6),
	WORKSPACE_KEYS(XK_8, 7),
	WORKSPACE_KEYS(XK_9, 8),
};
