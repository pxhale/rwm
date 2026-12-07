#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <json-glib/json-glib.h>
#include <pango/pangoxft.h>

#include "status.h"

/* Hard cap to prevent a misbehaving status command from exhausting memory. */
#define MAX_STATUS_BYTES (1024U * 1024U)

/* One rendered block's hit rectangle for click dispatch. */
typedef struct {
	int x, width, height;
	JsonObject *object;
} Hit;

/* Runtime state for the status command process and its i3bar protocol stream. */
struct StatusBar {
	int input, output, clicks, header, started, first_click, failed;
	pid_t child;
	GString *buffer, *pending;
	JsonNode *frame;
};

/* Record a fatal status error and mark the status subsystem as failed. */
static void
status_error(StatusBar *status, const char *message)
{
	fprintf(stderr, "rwm status: %s\n", message);
	status->failed = 1;
}

/* Stop the status child process group if it is still running after pipe closure. */
static void
stop_child(StatusBar *status)
{
	pid_t result;
	if (status->child <= 0) return;
	/* Non-blocking reap first; only signal if the child is still alive. */
	do {
		result = waitpid(status->child, NULL, WNOHANG);
	} while (result < 0 && errno == EINTR);
	if (result == 0) {
		/* The unreaped child reserves its PID, so this cannot target another process. */
		if (getpgid(status->child) == status->child) {
			if (kill(-status->child, SIGTERM) < 0 && errno != ESRCH)
				perror("rwm status: cannot stop command group");
		} else if (kill(status->child, SIGTERM) < 0 && errno != ESRCH) {
			perror("rwm status: cannot stop command");
		}
	} else {
		if (result < 0 && errno != ECHILD)
			perror("rwm status: cannot inspect command");
		status->child = 0;
	}
}

/* Clear the stored child PID after the main loop has reaped it. */
void
status_child_exited(StatusBar *status, pid_t pid)
{
	if (status && status->child == pid) status->child = 0;
}

/* Spawn the configured status command and return its nonblocking pipe state. */
StatusBar *
status_start(char *const command[], int connection)
{
	int output[2], input[2];
	StatusBar *status;
	pid_t child;
	if (!command || !command[0]) return NULL;
	/* output: command stdout -> WM; input: WM clicks -> command stdin. */
	if (pipe(output) < 0) {
		perror("rwm status: cannot create output pipe");
		return NULL;
	}
	if (pipe(input) < 0) {
		perror("rwm status: cannot create input pipe");
		close(output[0]); close(output[1]);
		return NULL;
	}
	child = fork();
	if (child < 0) {
		perror("rwm status: cannot fork");
		close(output[0]); close(output[1]); close(input[0]); close(input[1]);
		return NULL;
	}
	if (child == 0) {
		struct sigaction action = { 0 };
		/* Child must not inherit the WM's SIGCHLD/SIGPIPE handling. */
		action.sa_handler = SIG_DFL;
		sigemptyset(&action.sa_mask);
		if (sigaction(SIGCHLD, &action, NULL) < 0 ||
		    sigaction(SIGPIPE, &action, NULL) < 0 || setsid() < 0 ||
		    dup2(input[0], STDIN_FILENO) < 0 || dup2(output[1], STDOUT_FILENO) < 0) {
			perror("rwm status: cannot prepare command");
			_exit(EXIT_FAILURE);
		}
		/* Close inherited fds so the WM owns the pipe ends and X connection. */
		close(input[0]); close(input[1]); close(output[0]); close(output[1]);
		close(connection);
		execvp(command[0], command);
		perror("rwm status: cannot execute command");
		_exit(EXIT_FAILURE);
	}
	/* Parent keeps read end of command output and write end of command input. */
	close(output[1]); close(input[0]);
	if (fcntl(output[0], F_SETFL, O_NONBLOCK) < 0 ||
	    fcntl(input[1], F_SETFL, O_NONBLOCK) < 0) {
		perror("rwm status: cannot set nonblocking pipes");
		close(output[0]); close(input[1]); kill(child, SIGTERM);
		return NULL;
	}
	status = g_new0(StatusBar, 1);
	status->input = output[0];
	status->output = input[1];
	status->child = child;
	status->first_click = 1;
	status->buffer = g_string_new(NULL);
	status->pending = g_string_new(NULL);
	return status;
}

/* Free parser buffers and pipes; child termination is requested if needed. */
void
status_free(StatusBar *status)
{
	if (!status) return;
	if (status->input >= 0) close(status->input);
	if (status->output >= 0) close(status->output);
	stop_child(status);
	if (status->frame) json_node_free(status->frame);
	g_string_free(status->buffer, TRUE);
	g_string_free(status->pending, TRUE);
	g_free(status);
}

/* Expose read fd for poll(); -1 means no status source or it was closed. */
int status_read_fd(const StatusBar *status) { return status ? status->input : -1; }
/* Expose write fd only when there are queued click events to flush. */
int status_write_fd(const StatusBar *status)
{
	return status && status->output >= 0 && status->pending->len ? status->output : -1;
}

/* Write pending click JSON to the command stdin without blocking the WM. */
void
status_write(StatusBar *status)
{
	ssize_t n;
	if (!status || status->output < 0 || !status->pending->len) return;
	n = write(status->output, status->pending->str, status->pending->len);
	if (n > 0)
		/* Drop only the bytes successfully written; keep the rest queued. */
		g_string_erase(status->pending, 0, n);
	else if (n < 0 && errno != EAGAIN && errno != EINTR) {
		/* A broken pipe means click delivery is no longer possible. */
		perror("rwm status: cannot send click event");
		close(status->output);
		status->output = -1;
		g_string_truncate(status->pending, 0);
	}
}

/* Check that a JSON node holds a value of the expected GLib type. */
static int
value_type(JsonNode *node, GType type)
{
	return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == type;
}

/* Validate an i3bar block object against the subset of fields rwm supports. */
static int
valid_block(JsonObject *object)
{
	static const char *const strings[] = {
		"full_text", "short_text", "color", "background", "border",
		"align", "name", "instance", "markup"
	};
	static const char *const integers[] = {
		"border_top", "border_right", "border_bottom", "border_left",
		"separator_block_width"
	};
	static const char *const booleans[] = { "urgent", "separator" };
	JsonNode *node;
	const char *value;
	size_t i;
	/* full_text is mandatory in the i3bar protocol. */
	if (!value_type(json_object_get_member(object, "full_text"), G_TYPE_STRING))
		return 0;
	/* Reject wrong-typed optional string fields. */
	for (i = 0; i < G_N_ELEMENTS(strings); i++) {
		node = json_object_get_member(object, strings[i]);
		if (node && !value_type(node, G_TYPE_STRING)) return 0;
	}
	/* Numeric formatting fields must be non-negative and bounded. */
	for (i = 0; i < G_N_ELEMENTS(integers); i++) {
		node = json_object_get_member(object, integers[i]);
		if (node && (!value_type(node, G_TYPE_INT64) ||
		    json_node_get_int(node) < 0 || json_node_get_int(node) > 100000)) return 0;
	}
	/* Boolean flags must have boolean type when present. */
	for (i = 0; i < G_N_ELEMENTS(booleans); i++) {
		node = json_object_get_member(object, booleans[i]);
		if (node && !value_type(node, G_TYPE_BOOLEAN)) return 0;
	}
	/* min_width may be a pixel count or a sample string. */
	node = json_object_get_member(object, "min_width");
	if (node && !value_type(node, G_TYPE_STRING) &&
	    (!value_type(node, G_TYPE_INT64) || json_node_get_int(node) < 0 ||
	     json_node_get_int(node) > 100000)) return 0;
	/* Only the i3bar align values are accepted. */
	node = json_object_get_member(object, "align");
	if (node) {
		value = json_node_get_string(node);
		if (strcmp(value, "left") && strcmp(value, "center") && strcmp(value, "right"))
			return 0;
	}
	/* Markup mode is limited to plain text or Pango. */
	node = json_object_get_member(object, "markup");
	if (node) {
		value = json_node_get_string(node);
		if (strcmp(value, "none") && strcmp(value, "pango")) return 0;
	}
	return 1;
}

/* Parse a header object or a status frame array from a complete JSON message. */
static int
parse_json(StatusBar *status, const char *text, gssize length, int header)
{
	JsonParser *parser = json_parser_new();
	JsonNode *node;
	GError *error = NULL;
	int ok = 0;
	if (!json_parser_load_from_data(parser, text, length, &error)) {
		fprintf(stderr, "rwm status: invalid JSON: %s\n", error->message);
		g_error_free(error);
		status->failed = 1;
	} else {
		node = json_parser_get_root(parser);
		/* Header: {"version":1,"click_events":...} starts the i3bar protocol. */
		if (header && JSON_NODE_HOLDS_OBJECT(node)) {
			JsonObject *object = json_node_get_object(node);
			JsonNode *version = json_object_get_member(object, "version");
			JsonNode *clicks = json_object_get_member(object, "click_events");
			if (value_type(version, G_TYPE_INT64) && json_node_get_int(version) == 1 &&
			    (!clicks || value_type(clicks, G_TYPE_BOOLEAN))) {
				status->header = 1;
				if (clicks && JSON_NODE_HOLDS_VALUE(clicks) &&
				    json_node_get_value_type(clicks) == G_TYPE_BOOLEAN)
					status->clicks = json_node_get_boolean(clicks);
				/* Click-enabled streams expect an opening array before events. */
				if (status->clicks)
					g_string_append(status->pending, "[\n");
				ok = 1;
			}
		} else if (!header && JSON_NODE_HOLDS_ARRAY(node)) {
			/* Frame: an array of block objects describing the current bar. */
			JsonArray *array = json_node_get_array(node);
			guint i;
			ok = json_array_get_length(array) <= 1024;
			for (i = 0; i < json_array_get_length(array); i++) {
				JsonNode *block = json_array_get_element(array, i);
				if (!JSON_NODE_HOLDS_OBJECT(block) ||
				    !valid_block(json_node_get_object(block))) {
					ok = 0;
					break;
				}
			}
			if (ok) {
				/* Replace the previous frame only after the whole frame validates. */
				if (status->frame) json_node_free(status->frame);
				status->frame = json_node_copy(node);
			}
		}
		/* Any structurally valid JSON that isn't the expected message is an error. */
		if (!ok && !status->failed)
			status_error(status, header ? "invalid protocol header" : "invalid status block");
	}
	g_object_unref(parser);
	return ok;
}

/* Find a complete array while ignoring brackets inside JSON strings. */
static size_t
frame_length(const char *text, size_t length)
{
	int depth = 0, quoted = 0, escaped = 0;
	size_t i;
	/* Track nesting so we return only when the top-level array/object closes. */
	for (i = 0; i < length; i++) {
		char c = text[i];
		if (quoted) {
			/* Handle escaped quotes inside JSON strings. */
			if (escaped) escaped = 0;
			else if (c == '\\') escaped = 1;
			else if (c == '"') quoted = 0;
		} else if (c == '"') quoted = 1;
		else if (c == '[' || c == '{') depth++;
		else if (c == ']' || c == '}') {
			if (--depth == 0) return i + 1;
		}
	}
	return 0;
}

/* Consume as many complete header/frame messages as are buffered. */
static int
consume_buffer(StatusBar *status)
{
	int changed = 0;
	while (!status->failed && status->buffer->len) {
		size_t length, skip = 0;
		/* First line is the protocol header. */
		if (!status->header) {
			char *newline = memchr(status->buffer->str, '\n', status->buffer->len);
			if (!newline) break;
			length = (size_t)(newline - status->buffer->str);
			if (length > MAX_STATUS_BYTES) {
				status_error(status, "status message exceeds size limit");
				break;
			}
			parse_json(status, status->buffer->str, (gssize)length, 1);
			g_string_erase(status->buffer, 0, (gssize)length + 1);
			continue;
		}
		/* Skip whitespace and commas between stream frames. */
		while (skip < status->buffer->len &&
		       (g_ascii_isspace(status->buffer->str[skip]) ||
		        (status->started && status->buffer->str[skip] == ','))) skip++;
		if (skip) g_string_erase(status->buffer, 0, (gssize)skip);
		if (!status->buffer->len) break;
		/* The infinite stream begins with '[' before the first frame. */
		if (!status->started) {
			if (status->buffer->str[0] != '[') {
				status_error(status, "expected status stream array");
				break;
			}
			status->started = 1;
			g_string_erase(status->buffer, 0, 1);
			continue;
		}
		/* Each subsequent frame is a JSON array of blocks. */
		if (status->buffer->str[0] != '[') {
			status_error(status, "expected status block array");
			break;
		}
		length = frame_length(status->buffer->str, status->buffer->len);
		if (!length) break;
		if (length > MAX_STATUS_BYTES) {
			status_error(status, "status message exceeds size limit");
			break;
		}
		if (parse_json(status, status->buffer->str, (gssize)length, 0))
			changed = 1;
		g_string_erase(status->buffer, 0, (gssize)length);
	}
	/* Guard against an incomplete frame that grows without ever finishing. */
	if (!status->failed && status->buffer->len > MAX_STATUS_BYTES)
		status_error(status, "status message exceeds size limit");
	return changed;
}

/* Read available status bytes, parse frames, and report whether UI should redraw. */
int
status_read(StatusBar *status)
{
	char chunk[4096];
	ssize_t n = -1;
	size_t received = 0;
	int changed = 0;
	if (!status || status->input < 0) return 0;
	/* Consume complete frames as they arrive; limit work per event-loop turn. */
	while (received < 65536 && (n = read(status->input, chunk, sizeof(chunk))) > 0) {
		received += (size_t)n;
		g_string_append_len(status->buffer, chunk, n);
		changed |= consume_buffer(status);
		if (status->failed) break;
	}
	/* EOF means the command exited/closed output; other errors are fatal too. */
	if (!status->failed && n == 0) {
		fprintf(stderr, "rwm status: command exited or closed its output\n");
		status->failed = 1;
	} else if (!status->failed && n < 0 && errno != EAGAIN && errno != EINTR) {
		perror("rwm status: cannot read command output");
		status->failed = 1;
	}
	/* On failure close pipes and stop the child so the WM doesn't keep polling. */
	if (status->failed && status->input >= 0) {
		close(status->input);
		status->input = -1;
	}
	if (status->failed) stop_child(status);
	if (status->failed && status->output >= 0) {
		close(status->output);
		status->output = -1;
		g_string_truncate(status->pending, 0);
	}
	return changed || status->failed;
}

/* Read an optional JSON string member, returning NULL when absent/mistyped. */
static const char *
string_member(JsonObject *object, const char *name)
{
	JsonNode *node = json_object_get_member(object, name);
	return node && JSON_NODE_HOLDS_VALUE(node) &&
		json_node_get_value_type(node) == G_TYPE_STRING ? json_node_get_string(node) : NULL;
}

/* Read an optional integer member with clamping and a fallback default. */
static int
int_member(JsonObject *object, const char *name, int fallback)
{
	JsonNode *node = json_object_get_member(object, name);
	if (!node || !JSON_NODE_HOLDS_VALUE(node) ||
	    json_node_get_value_type(node) != G_TYPE_INT64)
		return fallback;
	return (int)CLAMP(json_node_get_int(node), 0, 100000);
}

/* Read an optional boolean member with a fallback default. */
static int
bool_member(JsonObject *object, const char *name, int fallback)
{
	JsonNode *node = json_object_get_member(object, name);
	if (!node || !JSON_NODE_HOLDS_VALUE(node) ||
	    json_node_get_value_type(node) != G_TYPE_BOOLEAN)
		return fallback;
	return json_node_get_boolean(node);
}

/* Set layout text, honoring i3bar's pango markup mode with safe fallback. */
static void
set_text(PangoLayout *layout, JsonObject *object, const char *text)
{
	const char *markup = string_member(object, "markup");
	if (markup && strcmp(markup, "pango") == 0) {
		GError *error = NULL;
		/* Invalid markup is downgraded to plain text instead of failing the draw. */
		if (pango_parse_markup(text, -1, 0, NULL, NULL, NULL, &error))
			pango_layout_set_markup(layout, text, -1);
		else {
			fprintf(stderr, "rwm status: invalid Pango markup: %s\n", error->message);
			g_error_free(error);
			pango_layout_set_text(layout, text, -1);
		}
	} else {
		pango_layout_set_text(layout, text, -1);
	}
}

/* Prepared drawing state for one status block during a render pass. */
typedef struct {
	JsonObject *object;
	PangoLayout *layout;
	int width, text_width, separator, separator_width;
} DrawBlock;

/* Measure a block's pixel width, using short_text/min_width when requested. */
static void
measure_block(DrawBlock *block, PangoContext *context, int short_text)
{
	const char *text = string_member(block->object, short_text ? "short_text" : "full_text");
	JsonNode *min_node;
	int text_height, minimum = 0;
	/* Fall back to full_text when short_text is absent. */
	if (!text) text = string_member(block->object, "full_text");
	set_text(block->layout, block->object, text);
	pango_layout_get_pixel_size(block->layout, &block->text_width, &text_height);
	/* min_width can reserve pixels directly or by measuring a sample string. */
	min_node = json_object_get_member(block->object, "min_width");
	if (min_node && JSON_NODE_HOLDS_VALUE(min_node)) {
		if (json_node_get_value_type(min_node) == G_TYPE_INT64)
			minimum = (int)CLAMP(json_node_get_int(min_node), 0, 100000);
		else if (json_node_get_value_type(min_node) == G_TYPE_STRING) {
			PangoLayout *measure = pango_layout_new(context);
			pango_layout_set_font_description(measure, pango_layout_get_font_description(block->layout));
			pango_layout_set_text(measure, json_node_get_string(min_node), -1);
			pango_layout_get_pixel_size(measure, &minimum, NULL);
			g_object_unref(measure);
		}
	}
	block->width = MAX(block->text_width, minimum);
	block->separator = bool_member(block->object, "separator", 1);
	block->separator_width = int_member(block->object, "separator_block_width", 9);
}

/* Allocate an Xft color by name; failures are reported but non-fatal. */
static int
allocate_xft(Display *display, const char *name, XftColor *color)
{
	int screen = DefaultScreen(display);
	if (!XftColorAllocName(display, DefaultVisual(display, screen),
	    DefaultColormap(display, screen), name, color)) {
		fprintf(stderr, "rwm status: invalid or unavailable color %s\n", name);
		return 0;
	}
	return 1;
}

/* Draw the current status frame on the right side of the bar and collect hit boxes. */
int
status_draw(StatusBar *status, Display *display, Window window, GC gc,
	int min_x, int width, int height, GArray **hits)
{
	JsonArray *array;
	DrawBlock *blocks;
	PangoContext *context;
	PangoFontDescription *font;
	XftDraw *draw;
	int screen = DefaultScreen(display), total = 0, x, available;
	guint i, count;
	(void)gc;
	/* Hits are reused across draws so click handling sees current geometry. */
	if (!*hits) *hits = g_array_new(FALSE, FALSE, sizeof(Hit));
	g_array_set_size(*hits, 0);
	/* Show a simple fallback message when there is no valid frame yet. */
	if (!status || !status->frame || status->failed) {
		const char *message = status && status->failed ? "[status error]" : "[status waiting]";
		XFontStruct *fallback = XQueryFont(display, XGContextFromGC(gc));
		int length = (int)strlen(message);
		int pixels = fallback ? XTextWidth(fallback, message, length) : length * 8;
		int left = MAX(min_x, width - pixels - 4);
		XDrawString(display, window, gc, left, height - 5, message, length);
		if (fallback) XFreeFontInfo(NULL, fallback, 1);
		return width - left;
	}
	array = json_node_get_array(status->frame);
	count = json_array_get_length(array);
	blocks = g_new0(DrawBlock, count);
	context = pango_font_map_create_context(pango_xft_get_font_map(display, screen));
	font = pango_font_description_from_string("monospace 10");
	/* First pass: measure full text for every block. */
	for (i = 0; i < count; i++) {
		blocks[i].object = json_node_get_object(json_array_get_element(array, i));
		blocks[i].layout = pango_layout_new(context);
		pango_layout_set_font_description(blocks[i].layout, font);
		measure_block(&blocks[i], context, 0);
		if (*string_member(blocks[i].object, "full_text"))
			total += blocks[i].width + blocks[i].separator_width;
	}
	/* Second pass: substitute short_text for leftmost blocks if space is tight. */
	available = MAX(0, width - min_x);
	for (i = 0; i < count && total > available; i++) {
		const char *short_text = string_member(blocks[i].object, "short_text");
		if (short_text && *string_member(blocks[i].object, "full_text")) {
			int old_width = blocks[i].width;
			measure_block(&blocks[i], context, 1);
			total += blocks[i].width - old_width;
		}
	}
	/* Right-align the whole status area within the remaining bar space. */
	x = MAX(min_x, width - total);
	draw = XftDrawCreate(display, window, DefaultVisual(display, screen),
		DefaultColormap(display, screen));
	if (!draw) {
		fprintf(stderr, "rwm status: cannot create text drawing context\n");
		goto done;
	}
	/* Render each block: background, border, aligned text, separator, hit box. */
	for (i = 0; i < count; i++) {
		DrawBlock *block = &blocks[i];
		const char *text = string_member(block->object, "full_text");
		const char *fg = string_member(block->object, "color");
		const char *bg = string_member(block->object, "background");
		const char *border = string_member(block->object, "border");
		const char *align = string_member(block->object, "align");
		XftColor color;
		int top = int_member(block->object, "border_top", 1);
		int bottom = int_member(block->object, "border_bottom", 1);
		int left = int_member(block->object, "border_left", 1);
		int right = int_member(block->object, "border_right", 1);
		int tx = x, text_height;
		Hit hit;
		XRectangle clip = { (short)MAX(min_x, x), 0,
			(unsigned short)MAX(0, MIN(block->width, width - MAX(min_x, x))),
			(unsigned short)height };
		/* Empty blocks contribute no visible content. */
		if (!*text) continue;
		if (x >= width) break;
		XftDrawSetClipRectangles(draw, 0, 0, &clip, 1);
		/* Urgent blocks default to a red background unless explicitly styled. */
		if (!bg && bool_member(block->object, "urgent", 0)) bg = "#900000";
		if (bg && allocate_xft(display, bg, &color)) {
			XftDrawRect(draw, &color, x, 0, (unsigned int)block->width, (unsigned int)height);
			XftColorFree(display, DefaultVisual(display, screen), DefaultColormap(display, screen), &color);
		}
		/* Draw optional per-edge borders inside the block rectangle. */
		if (border && allocate_xft(display, border, &color)) {
			top = MIN(top, height); bottom = MIN(bottom, height);
			left = MIN(left, block->width); right = MIN(right, block->width);
			XftDrawRect(draw, &color, x, 0, (unsigned int)block->width, (unsigned int)top);
			XftDrawRect(draw, &color, x, height - bottom, (unsigned int)block->width, (unsigned int)bottom);
			XftDrawRect(draw, &color, x, 0, (unsigned int)left, (unsigned int)height);
			XftDrawRect(draw, &color, x + block->width - right, 0, (unsigned int)right, (unsigned int)height);
			XftColorFree(display, DefaultVisual(display, screen), DefaultColormap(display, screen), &color);
		}
		/* Honor per-block text alignment within its allocated width. */
		if (align && strcmp(align, "center") == 0) tx += (block->width - block->text_width) / 2;
		else if (align && strcmp(align, "right") == 0) tx += block->width - block->text_width;
		pango_layout_get_pixel_size(block->layout, NULL, &text_height);
		if (allocate_xft(display, fg ? fg : "#eeeeee", &color)) {
			pango_xft_render_layout(draw, &color, block->layout, tx * PANGO_SCALE,
				((height - text_height) / 2) * PANGO_SCALE);
			XftColorFree(display, DefaultVisual(display, screen), DefaultColormap(display, screen), &color);
		}
		/* Save the block bounds so button presses can be mapped back to it. */
		hit.x = x; hit.width = block->width; hit.height = height; hit.object = block->object;
		g_array_append_val(*hits, hit);
		x += block->width;
		XftDrawSetClip(draw, NULL);
		/* Draw a thin separator line between blocks when enabled. */
		if (block->separator && block->separator_width && i + 1 < count &&
		    allocate_xft(display, "#777777", &color)) {
			XftDrawRect(draw, &color, x + block->separator_width / 2, 3,
				1, (unsigned int)MAX(0, height - 6));
			XftColorFree(display, DefaultVisual(display, screen), DefaultColormap(display, screen), &color);
		}
		x += block->separator_width;
	}
	XftDrawDestroy(draw);
done:
	/* Free per-frame Pango/Xft resources. */
	for (i = 0; i < count; i++) g_object_unref(blocks[i].layout);
	pango_font_description_free(font);
	g_object_unref(context);
	g_free(blocks);
	return MIN(total, available);
}

/* Serialize and queue an i3bar click event for the block under the pointer. */
void
status_click(StatusBar *status, const GArray *hits, const XButtonEvent *event,
	int monitor_x, int monitor_y)
{
	/* Map X modifier masks to the i3bar modifier name strings. */
	static const struct { unsigned int mask; const char *name; } modifiers[] = {
		{ ShiftMask, "Shift" }, { LockMask, "Lock" }, { ControlMask, "Control" },
		{ Mod1Mask, "Mod1" }, { Mod2Mask, "Mod2" }, { Mod3Mask, "Mod3" },
		{ Mod4Mask, "Mod4" }, { Mod5Mask, "Mod5" }
	};
	JsonBuilder *builder;
	JsonGenerator *generator;
	JsonNode *root;
	char *json;
	guint i, j;
	/* Ignore clicks when click events are disabled or the command pipe is gone. */
	if (!status || !status->clicks || status->output < 0 || !hits) return;
	for (i = 0; i < hits->len; i++) {
		const Hit *hit = &g_array_index(hits, Hit, i);
		const char *name, *instance;
		/* Find the rendered block that contains the click x coordinate. */
		if (event->x < hit->x || event->x >= hit->x + hit->width) continue;
		builder = json_builder_new();
		json_builder_begin_object(builder);
		/* Include block identity fields when the producer provided them. */
		name = string_member(hit->object, "name");
		instance = string_member(hit->object, "instance");
		if (name) { json_builder_set_member_name(builder, "name"); json_builder_add_string_value(builder, name); }
		if (instance) { json_builder_set_member_name(builder, "instance"); json_builder_add_string_value(builder, instance); }
		/* Emit i3bar click coordinates/geometry fields. */
#define ADD_INT(key, value) do { json_builder_set_member_name(builder, key); json_builder_add_int_value(builder, value); } while (0)
		ADD_INT("x", event->x_root); ADD_INT("y", event->y_root);
		ADD_INT("button", event->button);
		ADD_INT("relative_x", event->x - hit->x); ADD_INT("relative_y", event->y);
		ADD_INT("output_x", event->x_root - monitor_x); ADD_INT("output_y", event->y_root - monitor_y);
		ADD_INT("width", hit->width); ADD_INT("height", hit->height);
#undef ADD_INT
		/* Encode active X modifiers as an i3bar string array. */
		json_builder_set_member_name(builder, "modifiers");
		json_builder_begin_array(builder);
		for (j = 0; j < G_N_ELEMENTS(modifiers); j++)
			if (event->state & modifiers[j].mask) json_builder_add_string_value(builder, modifiers[j].name);
		json_builder_end_array(builder);
		json_builder_end_object(builder);
		root = json_builder_get_root(builder);
		generator = json_generator_new();
		json_generator_set_root(generator, root);
		json = json_generator_to_data(generator, NULL);
		/* Bound queued click payload to avoid unbounded memory growth. */
		if (status->pending->len + strlen(json) + 3 > MAX_STATUS_BYTES) {
			status_error(status, "click queue exceeds size limit");
		} else {
			/* Stream events as a JSON array: comma-separate after the first item. */
			if (!status->first_click) g_string_append(status->pending, ",\n");
			g_string_append(status->pending, json);
			g_string_append_c(status->pending, '\n');
			status->first_click = 0;
			status_write(status);
		}
		g_free(json); json_node_free(root); g_object_unref(generator); g_object_unref(builder);
		return;
	}
}
