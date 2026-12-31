/* --script FILE: drives the program as a user would and checks what happens.
 * It is how the interface is tested (tests/ui) and how screenshots are made.
 * Input goes through SDL's event queue, so it takes the same path as a real
 * mouse and keyboard. One command per line; # starts a comment.
 *
 *   wait                    until nothing is loading or moving
 *   sleep MS
 *   key [C-][S-]NAME        NAME as SDL calls it: J, Escape, F1, Return
 *   text STRING
 *   cmd NAME [COUNT]        a command, as in the config file
 *   press BUTTON            click a button by name (open, search, tab-2, ...)
 *   move X Y | click X Y    fractions of the window
 *   hover NAME              move the mouse onto a button
 *   tap-button NAME         a finger on the middle of one
 *   leave                   the mouse leaves the window
 *   resize W H              the window changes size
 *   wheel NOTCHES           the mouse wheel; negative is down
 *   tap X Y                 with a finger
 *   drag X0 Y0 X1 Y1        with a finger when written "swipe"
 *   spoil                   overwrite the open file with rubbish
 *   back-click X Y          a click of the right button
 *   forward LINE FILE       show where a line of TeX source is
 *   drop FILE               as if dropped on the window
 *   shot FILE.bmp
 *   record FILE             raw RGBA frames from here on, RECORD_FPS a second,
 *                           with the pointer drawn in (scripts/demo.sh)
 *   glide X Y | glide NAME  move the pointer there the way a hand would
 *   down, up                the mouse button, where the pointer is
 *   expect toast TEXT, file NAME, printed TEXT, row TEXT, npages N, many-tiles 0, links N, chars N, selection FIRST-LAST, zoom PERCENT, window WxH, page|past-page|tabs|hits|saved-marks|saved-fields N, expect mode|button|no-button NAME,
 *   expect dark 0|1, near NAME (a button by the pointer),
 *   clear NAME (nothing is drawn over the button), menu 0|1, theme NAME, bar N, selected N, expanded N
 *   quit-after MS                  leave then, without waiting for work to end
 *   quit */
#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *script;
static int line_no, failures, settled, frames;
static double resume, started;
static double vclock = 1; /* see script_clock() */
static char shot_path[PATH_CAP];
static struct { SDL_Event e[8]; int n, next; } queue;
#define RECORD_FPS 20 /* a third of the frames drawn: evenly spaced, small files */
static FILE *film;
static char pending[PATH_CAP + 64]; /* a recorded line whose time has not come */
/* Playing a recording: only its own lines open documents, so that nothing typed
 * or clicked again can reach the reader's own files, and nothing leaves. */
static bool recorded, opening_recorded, lingered;
static bool only_recorded; /* --replay: the file is someone else's */
static double leave_at; /* quit then, whatever is still going on */
static double film_next; /* script time of the next frame to keep */
static struct { float x0, y0, x1, y1; double t0, secs; bool on; } glide;

bool script_open(const char *path, bool replaying)
{
	script = fopen(path, "r");
	only_recorded = recorded = replaying;
	return script != NULL;
}

bool script_active(void) { return script != NULL; }
bool script_replaying(void) { return recorded; }
bool script_may_open(void) { return !recorded || opening_recorded; }
bool script_open_url(const char *url) { return recorded || SDL_OpenURL(url); }
int script_failures(void) { return failures; }

static void fail(const char *what, const char *detail)
{
	fprintf(stderr, "script line %d: %s %s\n", line_no, what, detail);
	failures++;
}

static void later(SDL_Event e) { if (queue.n < COUNT(queue.e)) queue.e[queue.n++] = e; }

static bool right_button; /* the clicks made meanwhile are its */
static void mouse(Uint32 type, float x, float y, bool touch)
{
	SDL_Event e = {0};
	float k = 1 / (float)app.density;
	e.type = type;
	if (type == SDL_EVENT_MOUSE_MOTION) {
		e.motion.windowID = SDL_GetWindowID(app.win);
		e.motion.which = touch ? SDL_TOUCH_MOUSEID : 1;
		e.motion.x = x * k; e.motion.y = y * k;
	} else {
		e.button.windowID = SDL_GetWindowID(app.win);
		e.button.which = touch ? SDL_TOUCH_MOUSEID : 1;
		e.button.button = right_button ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
		e.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
		e.button.timestamp = (Uint64)(vclock * 1e9); /* double clicks go by the same clock */
		e.button.x = x * k; e.button.y = y * k;
	}
	later(e);
}

static void click(float x, float y)
{
	mouse(SDL_EVENT_MOUSE_MOTION, x, y, false);
	mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y, false);
	mouse(SDL_EVENT_MOUSE_BUTTON_UP, x, y, false);
}

static void key(const char *name)
{
	SDL_Keymod mod = 0;
	while (name[0] && name[1] == '-' && name[2]) {
		if (name[0] == 'C') mod |= SDL_KMOD_LCTRL; else if (name[0] == 'S') mod |= SDL_KMOD_LSHIFT; else break;
		name += 2;
	}
	SDL_Scancode sc = SDL_GetScancodeFromName(name);
	if (sc == SDL_SCANCODE_UNKNOWN) { fail("unknown key", name); return; }
	SDL_Event e = {0};
	e.type = SDL_EVENT_KEY_DOWN;
	e.key.windowID = SDL_GetWindowID(app.win);
	e.key.scancode = sc;
	e.key.mod = mod;
	e.key.key = SDL_GetKeyFromScancode(sc, mod, true);
	e.key.down = true;
	later(e);
	e.type = SDL_EVENT_KEY_UP;
	e.key.down = false;
	later(e);
}

static const char *mode_name(void)
{
	static const char *const names[] = {"normal", "visual", "hints", "search", "finder", "help", "pages", "toolbar"};
	return names[app.mode];
}

/* Read from the file itself, not from the program's idea of it: marks on the
 * first page, or form fields there that have been filled in or ticked. */
static long count_saved(const Doc *d, bool marks)
{
	long n = -1;
	fz_document *fz = NULL; pdf_page *pg = NULL;
	fz_var(fz); fz_var(pg); fz_var(n);
	if (!d) return n;
	fz_try(main_ctx) {
		fz = fz_open_document(main_ctx, d->path);
		pdf_document *pdf = pdf_document_from_fz_document(main_ctx, fz);
		pg = pdf_load_page(main_ctx, pdf, 0);
		n = 0;
		for (pdf_annot *a = pdf_first_annot(main_ctx, pg); marks && a; a = pdf_next_annot(main_ctx, a))
			n += pdf_annot_has_quad_points(main_ctx, a);
		for (pdf_annot *w = pdf_first_widget(main_ctx, pg); !marks && w; w = pdf_next_widget(main_ctx, w)) {
			const char *v = pdf_annot_field_value(main_ctx, w);
			n += *v && strcmp(v, "Off");
		}
	}
	fz_always(main_ctx) { fz_drop_page(main_ctx, (fz_page *)pg); fz_drop_document(main_ctx, fz); }
	fz_catch(main_ctx) { fz_ignore_error(main_ctx); n = -1; }
	return n;
}

/* The last thing the stand-in lp was given, or "". */
static void last_printed(char *out, size_t cap)
{
	*out = 0;
	FILE *f = fopen("printed", "r");
	if (!f) return;
	char line[PATH_CAP + 64];
	while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; SDL_strlcpy(out, line, cap); }
	fclose(f);
}

static void expect(char *args)
{
	if (!strncmp(args, "printed ", 8)) { /* what follows must be part of it */
		char got[PATH_CAP + 64];
		last_printed(got, sizeof got);
		if (!strstr(got, args + 8)) fail("lp was given", got);
		return;
	}
	if (!strncmp(args, "toast ", 6)) { /* part of what was last said */
		if (!strstr(app.toast, args + 6)) fail("said", app.toast);
		return;
	}
	if (!strncmp(args, "file ", 5)) {
		if (!plat_stat(args + 5, NULL, NULL, NULL)) fail("no file", args + 5);
		return;
	}
	if (!strncmp(args, "row ", 4)) { /* a line of the list on screen */
		if (!ui_find_has(args + 4)) fail("no row", args + 4);
		return;
	}
	char *what = strtok(args, " "), *value = strtok(NULL, " ");
	if (!what || !value) { fail("expect what?", ""); return; }
	Doc *d = cur_doc();
	Rect r;
	long got = -1, want = strtol(value, NULL, 10);
	if (!strcmp(what, "mode")) { if (strcmp(value, mode_name())) fail("mode is", mode_name()); return; }
	if (!strcmp(what, "button")) { if (!w_find(value, &r)) fail("no button", value); return; }
	if (!strcmp(what, "no-button")) { if (w_find(value, &r)) fail("unexpected button", value); return; }
	if (!strcmp(what, "near")) {
		if (!w_find(value, &r)) fail("no button", value);
		else if (app.mouse_x < r.x0 - 60 * dpi || app.mouse_x > r.x1 + 60 * dpi || app.mouse_y < r.y0 - 60 * dpi || app.mouse_y > r.y1 + 60 * dpi)
		{
			char msg[160];
			SDL_snprintf(msg, sizeof msg, "%s at %.0f,%.0f-%.0f,%.0f is not by the pointer at %.0f,%.0f", value, r.x0, r.y0, r.x1, r.y1, app.mouse_x, app.mouse_y);
			fail(msg, "");
		}
		return;
	}
	if (!strcmp(what, "clear")) {
		Rect top;
		if (!w_find(value, &r)) fail("no button", value);
		else if (!w_top((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2, &top) || top.x0 != r.x0 || top.y0 != r.y0 || top.x1 != r.x1 || top.y1 != r.y1)
			fail("covered:", value);
		return;
	}
	if (!strcmp(what, "window")) { /* a film has one size from start to end */
		char size[32];
		SDL_snprintf(size, sizeof size, "%dx%d", vw, vh);
		if (strcmp(value, size)) fail("window is", size);
		return;
	}
	if (!strcmp(what, "thumb")) { /* "3-wide": the shape of the picture the sheet holds */
		int n = atoi(value), tw = 0, th = 0;
		const char *shape = !pages_thumb_size(n - 1, &tw, &th) ? "missing" : tw > th ? "wide" : "tall";
		if (!strstr(value, shape)) fail("thumbnail is", shape);
		return;
	}
	if (!strcmp(what, "page")) got = d && d->placed ? view_page(d) + 1 : 0;
	else if (!strcmp(what, "past-page")) {
		got = d && d->placed ? view_page(d) + 1 : 0;
		if (got <= want) fail("has not scrolled past page", value);
		return;
	}
	else if (!strcmp(what, "tabs")) got = app.ndocs;
	else if (!strcmp(what, "zoom")) got = d && d->placed ? (long)(d->s / view_zoom100() * 100 + .5) : 0; /* percent */
	else if (!strcmp(what, "npages")) got = d ? d->npages : 0;
	else if (!strcmp(what, "many-tiles")) got = view_ntiles() > 32; /* far more than the first view made */
	else if (!strcmp(what, "links")) got = d ? d->pages[0].nlinks : 0; /* of the first page */
	else if (!strcmp(what, "chars")) got = d && d->pages[0].text ? d->pages[0].text->n : 0;
	else if (!strcmp(what, "selection")) { /* characters FIRST-LAST of the page, as selected */
		char range[32] = "none";
		if (d && d->has_sel) SDL_snprintf(range, sizeof range, "%d-%d", MIN(d->sel_a.ch, d->sel_b.ch), MAX(d->sel_a.ch, d->sel_b.ch));
		if (strcmp(value, range)) fail("selected", range);
		return;
	}
	else if (!strcmp(what, "hits")) got = d ? d->hits_total : 0;
	else if (!strcmp(what, "saved-marks") || !strcmp(what, "saved-fields")) got = count_saved(d, what[6] == 'm');
	else if (!strcmp(what, "dark")) got = app.dark > .5f;
	else if (!strcmp(what, "menu")) got = ui_menu_open();
	else if (!strcmp(what, "theme")) { if (strcmp(value, theme_name(app.theme))) fail("theme is", theme_name(app.theme)); return; }
	else if (!strcmp(what, "bar")) got = app.bar;
	else if (!strcmp(what, "spread")) got = d ? d->spread : 0;
	else if (!strcmp(what, "fit")) {
		static const char *const fits[] = {[FIT_NONE] = "none", [FIT_WIDTH] = "width", [FIT_PAGE] = "page", [FIT_CONTENT] = "text"};
		const char *is = d ? fits[d->fit] : "";
		if (strcmp(value, is)) fail("fit is", is);
		return;
	}
	else if (!strcmp(what, "tour")) got = app.tour;
	else if (!strcmp(what, "celebrating")) got = cheer_on();
	else if (!strcmp(what, "webster")) got = ui_webster();
	else if (!strcmp(what, "jiggling")) got = ui_jiggling();
	else if (!strcmp(what, "webster-logo")) got = ui_webster_logo();
	else if (!strcmp(what, "read")) got = d ? d->reading.read : 0;
	else if (!strcmp(what, "buttons") || !strcmp(what, "menu-buttons")) {
		char list[320];
		bar_format(*what == 'b' ? &app.buttons : &app.menu_buttons, list, sizeof list);
		if (strcmp(value, list)) fail("buttons are", list);
		return;
	}
	else if (!strcmp(what, "selected")) got = ui_find_selected();
	else if (!strcmp(what, "expanded")) got = ui_tab_expanded() + 1;
	else if (!strcmp(what, "at-top")) got = d && d->placed && fabsf(view_pos(d).yfrac) < .005f;
	else if (!strcmp(what, "long-link")) { /* bytes of the longest web address read so far */
		for (int p = 0; d && p < d->npages; p++)
			for (int i = 0; i < d->pages[p].nlinks; i++)
				if (d->pages[p].links[i].uri) got = MAX(got, (long)strlen(d->pages[p].links[i].uri));
	}
	if (got != want) {
		char msg[96];
		SDL_snprintf(msg, sizeof msg, "%s is %ld, expected %ld", what, got, want);
		fail(msg, "");
	}
}

/* One line of a recording (record.c), done at its time whatever is going on. */
static void replay(char *what)
{
	char *args = what + strcspn(what, " ");
	if (*args) *args++ = 0;
	SDL_Event e = {0};
	Uint32 window = SDL_GetWindowID(app.win);
	float k = 1 / (float)app.density;
	double x = 0, y = 0;
	int a = 0, b = 0, c = 0, d = 0;
	unsigned key_code = 0;
	static HistEntry place; /* for the document opened next */
	static bool placed;
	if (!strcmp(what, "kd") || !strcmp(what, "ku")) {
		if (sscanf(args, "%d %u %d %d", &a, &key_code, &b, &c) < 2) { fail("bad key", args); return; }
		e.type = what[1] == 'd' ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
		e.key.windowID = window;
		e.key.scancode = (SDL_Scancode)a;
		e.key.key = key_code;
		e.key.mod = (SDL_Keymod)b;
		e.key.repeat = c != 0;
		e.key.down = what[1] == 'd';
		SDL_SetModState(e.key.mod);
		later(e);
	} else if (!strcmp(what, "text")) {
		static char buf[8][256]; /* must outlive the event */
		static int at;
		SDL_strlcpy(buf[at], args, sizeof buf[0]);
		e.type = SDL_EVENT_TEXT_INPUT;
		e.text.windowID = window;
		e.text.text = buf[at];
		at = (at + 1) % 8;
		later(e);
	} else if (!strcmp(what, "move")) {
		if (sscanf(args, "%lf %lf %d %d", &x, &y, &a, &b) < 2) { fail("bad move", args); return; }
		SDL_SetModState((SDL_Keymod)b);
		mouse(SDL_EVENT_MOUSE_MOTION, (float)(x * vw), (float)(y * vh), a != 0);
	} else if (!strcmp(what, "down") || !strcmp(what, "up")) {
		if (sscanf(args, "%lf %lf %d %d %d %d", &x, &y, &a, &b, &c, &d) < 3) { fail("bad button", args); return; }
		SDL_SetModState((SDL_Keymod)c);
		e.type = *what == 'd' ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
		e.button.windowID = window;
		e.button.which = b ? SDL_TOUCH_MOUSEID : 1;
		e.button.button = (Uint8)a;
		e.button.clicks = (Uint8)d;
		e.button.down = *what == 'd';
		e.button.timestamp = (Uint64)(vclock * 1e9);
		e.button.x = (float)(x * vw) * k;
		e.button.y = (float)(y * vh) * k;
		later(e);
	} else if (!strcmp(what, "wheel")) {
		if (sscanf(args, "%lf %lf %d", &x, &y, &a) < 2) { fail("bad wheel", args); return; }
		SDL_SetModState((SDL_Keymod)a);
		e.type = SDL_EVENT_MOUSE_WHEEL;
		e.wheel.windowID = window;
		e.wheel.x = (float)x;
		e.wheel.y = (float)y;
		later(e);
	} else if (!strcmp(what, "leave")) {
		e.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
		e.window.windowID = window;
		later(e);
	} else if (!strcmp(what, "place")) {
		placed = sscanf(args, "%d %f %f %f %d %d %d", &place.page, &place.yfrac, &place.x, &place.zoom, &place.fit, &place.rot, &place.spread) == 7;
	} else if (!strcmp(what, "open")) {
		char path[PATH_CAP];
		if (placed && plat_realpath(args, path)) {
			HistEntry *h = hist_touch(path);
			h->page = place.page; h->yfrac = place.yfrac; h->x = place.x; h->zoom = place.zoom;
			h->fit = place.fit; h->rot = place.rot; h->spread = place.spread;
		}
		placed = false;
		if (app.mode == MODE_FINDER) app_cancel_mode();
		opening_recorded = true;
		app_open(args, true);
		opening_recorded = false;
	} else if (!strcmp(what, "resize")) {
		if (sscanf(args, "%d %d", &a, &b) == 2) SDL_SetWindowSize(app.win, a, b);
	} else if (!strcmp(what, "setup")) {
		char *value = args + strcspn(args, " ");
		if (*value) *value++ = 0;
		if (!strcmp(args, "theme") && theme_find(value) >= 0) { app.theme = theme_find(value); app_refresh_theme(); }
		else if (!strcmp(args, "style") && style_find(value) >= 0) app.style = style_find(value);
		else if (!strcmp(args, "tab")) app_focus(CLAMP(atoi(value), 0, MAX(app.ndocs - 1, 0)));
		else if (!strcmp(args, "bar")) app.bar = CLAMP(atoi(value), 0, 3);
		else if (!strcmp(args, "sound")) ; /* in recordings made while there were page sounds */
		else if (!strcmp(args, "buttons")) bar_parse(&app.buttons, value);
		else if (!strcmp(args, "menu")) menu_parse(&app.menu_buttons, value);
		app.dirty = true;
	} else fail("unknown recorded event", what);
}

static void run(char *s)
{
	char *args = s + strcspn(s, " ");
	if (*args) *args++ = 0;
	float v[4] = {0};
	int nv = 0;
	for (const char *p = args; nv < 4;) {
		char *end;
		double d = SDL_strtod(p, &end);
		if (end == p) break;
		v[nv++] = (float)d; p = end;
	}
	if (!strcmp(s, "wait")) settled = 0;
	else if (!strcmp(s, "sleep")) resume = app.now + v[0] / 1000.0;
	else if (!strcmp(s, "key")) key(args);
	else if (!strcmp(s, "text")) {
		static char buf[256]; /* must outlive the event */
		SDL_strlcpy(buf, args, sizeof buf);
		SDL_Event e = {0};
		e.type = SDL_EVENT_TEXT_INPUT;
		e.text.windowID = SDL_GetWindowID(app.win);
		e.text.text = buf;
		later(e);
	} else if (!strcmp(s, "cmd")) {
		char *name = strtok(args, " "), *count = strtok(NULL, " ");
		const Command *c = name ? cmd_find(name) : NULL;
		if (c) cmd_run(c, count ? atoi(count) : 0, 0); else fail("no such command", name ? name : "");
	} else if (!strcmp(s, "press")) {
		Rect r;
		if (w_find(args, &r)) click((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2); else fail("no button", args);
	} else if (!strcmp(s, "tap-button")) {
		Rect r;
		if (w_find(args, &r)) {
			float x = (r.x0 + r.x1) / 2, y = (r.y0 + r.y1) / 2;
			mouse(SDL_EVENT_MOUSE_MOTION, x, y, true);
			mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y, true);
			mouse(SDL_EVENT_MOUSE_BUTTON_UP, x, y, true);
		} else fail("no button", args);
	} else if (!strcmp(s, "hover")) {
		Rect r;
		if (w_find(args, &r)) mouse(SDL_EVENT_MOUSE_MOTION, (r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2, false); else fail("no button", args);
	} else if (!strcmp(s, "drag-button")) { /* from the middle of one to the middle of another */
		char from[32] = "", to[32] = "";
		Rect r, q;
		if (sscanf(args, "%31s %31s", from, to) == 2 && w_find(from, &r) && w_find(to, &q)) {
			float x0 = (r.x0 + r.x1) / 2, y0 = (r.y0 + r.y1) / 2, x1 = (q.x0 + q.x1) / 2 - 2, y1 = (q.y0 + q.y1) / 2;
			mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, x0, y0, false);
			for (int i = 1; i <= 4; i++) mouse(SDL_EVENT_MOUSE_MOTION, x0 + (x1 - x0) * i / 4, y0 + (y1 - y0) * i / 4, false);
			mouse(SDL_EVENT_MOUSE_BUTTON_UP, x1, y1, false);
		} else fail("no buttons", args);
	} else if (!strcmp(s, "leave")) {
		SDL_Event e = {0};
		e.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
		e.window.windowID = SDL_GetWindowID(app.win);
		later(e);
	} else if (!strcmp(s, "record")) {
		if (film) fclose(film);
		film = plat_create(args, "wb");
		if (!film) fail("cannot write", args);
		film_next = vclock;
	} else if (!strcmp(s, "glide")) {
		Rect r;
		if (nv >= 2) { glide.x1 = v[0] * vw; glide.y1 = v[1] * vh; }
		else if (w_find(args, &r)) { glide.x1 = (r.x0 + r.x1) / 2; glide.y1 = (r.y0 + r.y1) / 2; }
		else { fail("no button", args); return; }
		bool away = app.mouse_x < 0 || app.mouse_y < 0;
		glide.x0 = away ? vw / 2.f : app.mouse_x; glide.y0 = away ? vh / 2.f : app.mouse_y;
		glide.t0 = vclock;
		glide.secs = CLAMP(hypotf(glide.x1 - glide.x0, glide.y1 - glide.y0) / (900 * dpi), .25f, .9f);
		glide.on = true;
	} else if (!strcmp(s, "down")) mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, app.mouse_x, app.mouse_y, false);
	else if (!strcmp(s, "up")) mouse(SDL_EVENT_MOUSE_BUTTON_UP, app.mouse_x, app.mouse_y, false);
	else if (!strcmp(s, "move")) mouse(SDL_EVENT_MOUSE_MOTION, v[0] * vw, v[1] * vh, false);
	else if (!strcmp(s, "click")) click(v[0] * vw, v[1] * vh);
	else if (!strcmp(s, "back-click")) { /* the other button */
		right_button = true;
		click(v[0] * vw, v[1] * vh);
		right_button = false;
	}
	else if (!strcmp(s, "tap")) {
		mouse(SDL_EVENT_MOUSE_MOTION, v[0] * vw, v[1] * vh, true); /* SDL sends this first */
		mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, v[0] * vw, v[1] * vh, true);
		mouse(SDL_EVENT_MOUSE_BUTTON_UP, v[0] * vw, v[1] * vh, true);
	} else if (!strcmp(s, "drag") || !strcmp(s, "swipe")) {
		bool touch = *s == 's';
		mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, v[0] * vw, v[1] * vh, touch);
		for (int i = 1; i <= 4; i++) mouse(SDL_EVENT_MOUSE_MOTION, (v[0] + (v[2] - v[0]) * i / 4) * vw, (v[1] + (v[3] - v[1]) * i / 4) * vh, touch);
		mouse(SDL_EVENT_MOUSE_BUTTON_UP, v[2] * vw, v[3] * vh, touch);
	} else if (!strcmp(s, "wheel")) {
		SDL_Event e = {0};
		e.type = SDL_EVENT_MOUSE_WHEEL;
		e.wheel.windowID = SDL_GetWindowID(app.win);
		e.wheel.y = v[0];
		later(e);
	} else if (!strcmp(s, "resize")) SDL_SetWindowSize(app.win, (int)v[0], (int)v[1]);
	else if (!strcmp(s, "drop")) app_open(args, true);
	else if (!strcmp(s, "forward")) { /* LINE FILE, as --forward would ask */
		char path[PATH_CAP];
		int line = atoi(args);
		const char *file = strchr(args, ' ');
		if (!cur_doc() || !file) fail("forward LINE FILE", args);
		else app_forward(cur_doc()->path, plat_realpath(file + 1, path) ? path : file + 1, line);
	}
	else if (!strcmp(s, "spoil")) { /* as another program would, mid-write */
		FILE *f = cur_doc() ? plat_create(cur_doc()->path, "wb") : NULL;
		if (f) { fputs("half written", f); fclose(f); } else fail("cannot spoil", "");
	}
	else if (!strcmp(s, "shot")) SDL_strlcpy(shot_path, args, sizeof shot_path);
	else if (!strcmp(s, "expect")) expect(args);
	else if (!strcmp(s, "quit-after")) leave_at = vclock + atof(args) / 1000; /* even with work under way */
	else if (!strcmp(s, "quit")) {
		if (film) fclose(film);
		film = NULL;
		fclose(script); script = NULL; app.quit = true;
	}
	else fail("unknown command", s);
}

/* Time passes by frames, not by the wall clock, so that what fades or waits does
 * the same on a slow machine as on a fast one. It stands still while the workers
 * are busy, and runs faster through a sleep. */
double script_clock(void) { return vclock; }

/* Runs the next line, or holds it until its time: then it returns true. */
static bool take_line(void)
{
	char line[PATH_CAP + 64];
	if (!fgets(line, sizeof line, script)) {
		/* what the last thing recorded sets off may be what crashes: let it */
		/* not waiting for quiet: a key left held never comes to rest */
		if (recorded && !lingered) { lingered = true; resume = app.now + 3; return true; }
		fclose(script); script = NULL; app.quit = true;
		return false;
	}
	line_no++;
	if (only_recorded && !strchr(line, '\n') && !feof(script)) { /* its tail would pass for another line */
		for (int c; (c = fgetc(script)) != EOF && c != '\n';) {}
		fail("line too long", "");
		return false;
	}
	line[strcspn(line, "\r\n")] = 0;
	char *s = line + strspn(line, " \t");
	if (!strncmp(s, "at ", 3)) { SDL_strlcpy(pending, s + 3, sizeof pending); recorded = true; return true; }
	if (!*s || *s == '#') return recorded; /* a note in a recording stops nothing */
	if (only_recorded) fail("not part of a recording", s);
	else run(s);
	return false;
}

/* Once per frame, after drawing. busy: something on screen is still changing. */
void script_step(bool busy)
{
	if (!script) return;
	app.dirty = true; /* keep the frames coming */
	if (!work_pending()) vclock += app.now < resume && !film ? 1 / 20. : 1 / 60.;
	/* giving up is the one thing that goes by the wall clock */
	if (!started) started = SDL_GetTicks();
	if (SDL_GetTicks() - started > 600000) { fail("timed out", ""); app.quit = true; return; }
	if (queue.next < queue.n) { SDL_PushEvent(&queue.e[queue.next++]); settled = 0; return; }
	queue.n = queue.next = 0;
	if (glide.on) {
		float t = (float)CLAMP((vclock - glide.t0) / glide.secs, 0, 1), k = t * t * (3 - 2 * t);
		mouse(SDL_EVENT_MOUSE_MOTION, glide.x0 + (glide.x1 - glide.x0) * k, glide.y0 + (glide.y1 - glide.y0) * k, false);
		glide.on = t < 1;
		settled = 0;
		return;
	}
	if (*pending) { /* a recording keeps its own time */
		char *what;
		double due = SDL_strtod(pending, &what);
		if (vclock < due) {
			/* long pauses are not sat through */
			if (due - vclock > 3 && !busy && !work_busy()) vclock = due - 3;
			return;
		}
		replay(what + strspn(what, " "));
		*pending = 0;
		started = SDL_GetTicks(); /* giving up is for one that is stuck */
		if (queue.next < queue.n) SDL_PushEvent(&queue.e[queue.next++]);
		else app.dirty = true;
		return;
	}
	if (leave_at && vclock >= leave_at) { fclose(script); script = NULL; app.quit = true; return; }
	if (app.now < resume) return;
	static bool replaying;
	if (replaying) { replaying = take_line(); return; }
	/* a few quiet frames: events handled, workers idle, fades finished */
	settled = (!busy || cheer_on()) && app_idle() && !work_busy() ? settled + 1 : 0; /* celebrations are looked at as they go */
	if (settled < 4) return;
	settled = 2; /* software renderers draw slowly: waste few frames */
	if (*shot_path) return; /* taken by script_frame first */
	replaying = take_line();
}

/* The frame in the back buffer, top row first and opaque. */
static uint8_t *read_frame(void)
{
	size_t stride = (size_t)vw * 4;
	uint8_t *px = xrealloc(NULL, stride * (size_t)vh), *out = xrealloc(NULL, stride * (size_t)vh);
	gfx_read(px);
	for (int y = 0; y < vh; y++) memcpy(out + (size_t)y * stride, px + (size_t)(vh - 1 - y) * stride, stride);
	for (size_t i = 3; i < stride * (size_t)vh; i += 4) out[i] = 255;
	free(px);
	return out;
}

/* The system draws the real pointer over the window, so a film has to draw one. */
static void draw_pointer(uint8_t *px)
{
	static const char *const arrow[] = {
		"#", "##", "#.#", "#..#", "#...#", "#....#", "#.....#", "#......#", "#.......#", "#........#",
		"#.....#####", "#..#..#", "#.# #..#", "##  #..#", "#    #..#", "     #..#", "      ##",
	};
	int k = MAX(1, (int)(dpi + .5f));
	for (int y = 0; y < COUNT(arrow) * k; y++) {
		const char *row = arrow[y / k];
		for (int x = 0; x < (int)strlen(row) * k; x++) {
			int px_x = (int)app.mouse_x + x, px_y = (int)app.mouse_y + y;
			char c = row[x / k];
			if (c == ' ' || px_x < 0 || px_y < 0 || px_x >= vw || px_y >= vh) continue;
			uint8_t *at = px + ((size_t)px_y * (size_t)vw + (size_t)px_x) * 4;
			at[0] = at[1] = at[2] = c == '#' ? 20 : 250;
		}
	}
}

/* Called with a finished frame still in the back buffer. */
void script_frame(void)
{
	bool filming = film && vclock >= film_next - 1e-6;
	if (!*shot_path && !filming) return;
	uint8_t *px = read_frame();
	if (*shot_path) {
		SDL_Surface *s = SDL_CreateSurfaceFrom(vw, vh, SDL_PIXELFORMAT_RGBA32, px, vw * 4);
		if (!s || !SDL_SaveBMP(s, shot_path)) fail("cannot save", shot_path);
		SDL_DestroySurface(s);
		shot_path[0] = 0;
		frames++;
	}
	if (filming) {
		film_next += 1. / RECORD_FPS;
		draw_pointer(px);
		if (fwrite(px, 4, (size_t)vw * (size_t)vh, film) != (size_t)vw * (size_t)vh) fail("cannot write", "the film");
	}
	free(px);
}
