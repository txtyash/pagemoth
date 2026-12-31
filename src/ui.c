/* Everything drawn over the page, all of it made of the same glass. Buttons live
 * in a bar at the edge of the window (the bottom unless moved), out of the way of
 * reading; what has to be read or typed into opens at the top, near the eyes.
 * Nothing is permanent: each element fades in and gets out of the way again. */
#include "pagemoth.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

Theme theme;
static float u; /* one interface unit in pixels */

/* The interface colours of a theme; NULL for plain light or dark. */
static Theme palette(const Look *l, bool dark)
{
	static const Theme light = {0xd9d9ddff, 0xfcfcfdff, 0x0000001c, 0x1c1c20ff, 0x6a6a73ff, 0xa3a3abff, 0, 0xffd3c8ff};
	static const Theme night = {0x0f1012ff, 0x25262aff, 0xffffff1a, 0xebe9e4ff, 0xa0a0a6ff, 0x6c6d74ff, 0, 0x7a3524ff};
	Theme t = dark ? night : light;
	t.accent = cfg.accent;
	if (!l) return t;
	t.canvas = l->canvas;
	t.panel = l->panel;
	t.text = dark ? l->fg : mix_color(l->fg, 0x000000ff, .25f);
	t.dim = mix_color(t.text, l->panel, .34f);
	t.faint = mix_color(t.text, l->panel, .58f);
	t.accent = l->accent;
	t.sel = mix_color(l->accent, l->paper, .65f);
	return t;
}

void ui_theme(float t)
{
	Theme from = palette(theme_look(app.theme, false), false), to = palette(theme_look(app.theme, true), true);
	const Color *a = (const Color *)&from, *b = (const Color *)&to;
	Color *o = (Color *)&theme;
	for (size_t i = 0; i < sizeof theme / sizeof(Color); i++) o[i] = mix_color(a[i], b[i], t);
	if (app.style == STYLE_UKIYOE) { /* washi, sumi and vermilion; indigo at night */
		theme.panel = mix_color(0xf4ecd8ff, 0x1b2740ff, t);
		theme.text = mix_color(0x2b2320ff, 0xeadfc4ff, t);
		theme.dim = mix_color(0x6d5f52ff, 0xaaa48fff, t);
		theme.faint = mix_color(0x9d8f7eff, 0x6f7287ff, t);
		theme.accent = mix_color(0xc2402aff, 0xd8603fff, t);
		theme.border = mix_color(0x2b232055, 0xeadfc455, t);
	}
}

/* ---- eased values ---- */

static float a_pages, a_pill, a_toast, a_find, a_help, a_search, a_link, a_bar, a_tool, a_menu, sel_y, scroll_y, scroll_to, help_y, help_to;
static bool about_sheet;
/* The menu opens under the pointer and closes shortly after it leaves; a click
 * or tap holds it open. */
static struct { bool pinned, hover, held_off, styles; double until; Rect button, panel, list; } menu;
/* A list under a resting pointer must not take the selection from the keys or
 * the wheel: the pointer has to travel before it counts again. */
static struct { bool resting; float x, y; } rest;
/* The pages show for as long as the pointer rests on the page number: after a
 * moment there, until it has left both the number and the sheet. */
static struct { Rect chip; double arm, leave; } peek;
static void rest_pointer(void) { rest.resting = true; rest.x = app.mouse_x; rest.y = app.mouse_y; }

static bool ease(float *v, float to, double dt, float rate, float eps)
{
	if (*v == to) return false;
	if (!cfg.animations || fabsf(*v - to) < eps) { *v = to; return true; }
	*v += (to - *v) * (float)(1 - exp(-dt * rate));
	return true;
}

/* ---- what the buttons do ---- */

static void act_command(int i) { cmd_run(&commands[i], 0, 0); }
static void act_fit(int unused)
{
	(void)unused;
	Doc *d = cur_doc();
	if (d) cmd_run(cmd_find(d->fit == FIT_WIDTH ? "fit-page" : d->fit == FIT_PAGE ? "fit-text" : "fit-width"), 0, 0);
}
static void act_tab(int i) { app_focus(i); }
static void act_close_tab(int i) { app_close_tab(i); }
static void act_search_step(int dir) { cmd_run(cmd_find(dir > 0 ? "next-match" : "previous-match"), 0, 0); }
static void act_search_close(int keep) { app_search_done(keep); }
static void act_cancel(int unused) { (void)unused; app_cancel_mode(); }
static void act_password(int unused) { (void)unused; ui_find(FIND_PASSWORD); }

static void command_button(const char *name, Rect r, int icon, const char *label, bool on, float a, const char *command)
{
	const Command *c = cmd_find(command);
	w_button(name, r, icon, label, on, a, act_command, (int)(c - commands));
}

/* ---- finder ---- */

typedef struct {
	char *main, *sub, *right, *match, *match2;
	int id, level; bool dir;
	int score, npos, pos[FUZZY_MAX_HITS]; bool on_title;
} Item;

static struct {
	int kind, prev_mode;
	Field in;
	Item *items; int nitems, citems;
	int *shown; int nshown, nfound;
	int sel;
	bool in_dir;
	char dir[PATH_CAP];
	double stale; /* new files have come in since this time; 0 when up to date */
} fd;
static char **disk; static int ndisk, cdisk; static bool disk_done, disk_fresh;

#define ROW (36 * u)
#define HEAD (50 * u)
#define EDGE (10 * u)     /* the gap between the glass and the window */
#define BAR_H (44 * u)
#define BTN (36 * u)
#define MAX_SHOWN 1000

static void item_free(Item *i) { free(i->main); free(i->sub); free(i->right); free(i->match); free(i->match2); }
static void items_clear(void) { for (int i = 0; i < fd.nitems; i++) item_free(&fd.items[i]); fd.nitems = 0; }

static Item *item_add(const char *main, const char *sub, const char *right, const char *match, int id)
{
	Item it = {.main = xstrdup(main), .sub = xstrdup(sub), .right = xstrdup(right), .match = xstrdup(match), .id = id};
	VEC_PUSH(fd.items, fd.nitems, fd.citems, it);
	return &fd.items[fd.nitems - 1];
}

static void ago(int64_t t, char *out, size_t cap)
{
	int64_t s = (int64_t)time(NULL) - t;
	if (t <= 0) *out = 0;
	else if (s < 3600) SDL_snprintf(out, cap, "just now");
	else if (s < 86400) SDL_snprintf(out, cap, "%dh ago", (int)(s / 3600));
	else if (s < 86400 * 60) SDL_snprintf(out, cap, "%dd ago", (int)(s / 86400));
	else SDL_snprintf(out, cap, "%dmo ago", (int)(s / (86400 * 30)));
}

static bool good_title(const char *t)
{
	return strlen(t) > 3 && !SDL_strcasestr(t, "untitled") && !SDL_strcasestr(t, "microsoft word") && !SDL_strcasestr(t, ".doc") &&
		!SDL_strcasestr(t, ".tex") && !SDL_strcasestr(t, ".dvi") && !SDL_strcasestr(t, ".indd");
}

static void add_file(const char *path, const HistEntry *e)
{
	char tilde[PATH_CAP], dir[PATH_CAP], right[64] = "";
	path_tilde(path, tilde, sizeof tilde);
	const char *base = path_base(tilde);
	SDL_strlcpy(dir, tilde, sizeof dir);
	dir[base - tilde > 1 ? base - tilde - 1 : base - tilde] = 0;
	if (e && e->npages) {
		char when[32];
		ago(e->opened, when, sizeof when);
		SDL_snprintf(right, sizeof right, "%d / %d   %s", MIN(e->page + 1, e->npages), e->npages, when);
	}
	Item *it = item_add(base, dir, right, tilde, e ? 1 : 0);
	if (e && good_title(e->title)) it->match2 = xstrdup(e->title);
}

static bool dir_item(void *user, const char *path, bool is_dir)
{
	(void)user;
	const char *dot = strrchr(path_base(path), '.');
	if (!is_dir && !(dot && (!SDL_strcasecmp(dot, ".pdf") || !SDL_strcasecmp(dot, ".epub") || !SDL_strcasecmp(dot, ".xps") || !SDL_strcasecmp(dot, ".oxps") || !SDL_strcasecmp(dot, ".cbz")))) return true;
	char name[PATH_CAP];
	SDL_snprintf(name, sizeof name, "%s%s", path_base(path), is_dir ? "/" : "");
	Item *it = item_add(name, "", "", name, 0);
	it->match2 = NULL;
	it->dir = is_dir;
	return fd.nitems < 5000;
}

static int by_text(const void *a, const void *b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	return strcmp(x, y);
}

/* History paths in order, to tell which files on disk are already listed. */
static const char **known; static int nknown;
static void add_disk(int from)
{
	for (int i = from; i < ndisk; i++)
		if (!nknown || !bsearch(&disk[i], known, (size_t)nknown, sizeof *known, by_text)) add_file(disk[i], NULL);
}

/* What ui_ask() and ui_choose() were given. */
static char ask_hint[128];
static char **asked; static int nasked;
static Answer answer;

static void asked_clear(void)
{
	for (int i = 0; i < nasked; i++) free(asked[i]);
	free(asked); asked = NULL; nasked = 0;
}

static void fill(void)
{
	items_clear();
	char buf[PATH_CAP + 64], keys[128];
	if (fd.in_dir) { plat_scan(*fd.dir ? fd.dir : "/", 1, dir_item, NULL); return; }
	switch (fd.kind) {
	case FIND_FILES: {
		hist_sort();
		for (int i = 0; i < nhist; i++) if (plat_stat(hist[i].path, NULL, NULL, NULL)) add_file(hist[i].path, &hist[i]);
		known = xrealloc(known, (size_t)MAX(nhist, 1) * sizeof *known);
		nknown = nhist;
		for (int i = 0; i < nhist; i++) known[i] = hist[i].path;
		if (nhist) qsort(known, (size_t)nhist, sizeof *known, by_text);
		add_disk(0);
		break;
	}
	case FIND_TABS:
		for (int i = 0; i < app.ndocs; i++) {
			char dir[PATH_CAP];
			path_tilde(app.docs[i]->path, dir, sizeof dir);
			SDL_snprintf(buf, sizeof buf, "%d", i + 1);
			item_add(path_base(app.docs[i]->path), dir, buf, dir, i);
		}
		break;
	case FIND_TOC: {
		Doc *d = cur_doc();
		for (int i = 0; d && i < d->ntoc; i++) {
			SDL_snprintf(buf, sizeof buf, "%d", d->toc[i].page + 1);
			item_add(d->toc[i].title, "", buf, d->toc[i].title, i)->level = MIN(d->toc[i].level, 8);
		}
		break;
	}
	case FIND_CHOICE:
		for (int i = 0; i < nasked; i++) item_add(asked[i], "", "", asked[i], i);
		break;
	case FIND_COMMANDS:
		for (int i = 0; i < ncommands; i++) if (commands[i].palette)
			item_add(commands[i].help, "", binds_for(&commands[i], keys, sizeof keys), commands[i].help, i)->match2 = xstrdup(commands[i].name);
		break;
	}
}

static int by_score(const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b;
	return fd.items[x].score != fd.items[y].score ? (fd.items[x].score < fd.items[y].score ? 1 : -1) : x - y;
}

static char kept[PATH_CAP];
static void remember_selection(void) { SDL_strlcpy(kept, fd.sel < fd.nshown ? fd.items[fd.shown[fd.sel]].match : "", sizeof kept); }

static void filter(bool keep_sel)
{
	/* By name, not index: the list may have been rebuilt around the selection. */
	const char *keep = keep_sel ? kept : "";
	fd.stale = 0;
	const char *q = fd.in.buf;
	if (fd.in_dir) { const char *s = strrchr(q, '/'); q = s ? s + 1 : q; }
	fd.shown = xrealloc(fd.shown, (size_t)MAX(fd.nitems, 1) * sizeof *fd.shown);
	fd.nshown = 0;
	bool all = !*q || q[strspn(q, " ")] == 0;
	for (int i = 0; i < fd.nitems; i++) {
		Item *it = &fd.items[i];
		it->npos = 0; it->on_title = false; it->score = 0;
		if (!all) {
			it->score = fuzzy_match(q, it->match, NULL, NULL);
			int t = it->match2 ? fuzzy_match(q, it->match2, NULL, NULL) : -1;
			if (t > it->score) { it->score = t; it->on_title = true; }
			if (it->score < 0) continue;
			if (fd.kind == FIND_FILES && it->id) it->score += 60; /* read before */
		}
		fd.shown[fd.nshown++] = i;
	}
	if (!all && fd.nshown) qsort(fd.shown, (size_t)fd.nshown, sizeof *fd.shown, by_score);
	fd.nfound = fd.nshown;
	fd.nshown = MIN(fd.nshown, MAX_SHOWN);
	for (int k = 0; k < fd.nshown && !all; k++) { /* positions only for what can be seen */
		Item *it = &fd.items[fd.shown[k]];
		fuzzy_match(q, it->on_title ? it->match2 : it->match, it->pos, &it->npos);
	}
	fd.sel = 0;
	for (int i = 0; *keep && i < fd.nshown; i++) if (!strcmp(fd.items[fd.shown[i]].match, keep)) fd.sel = i;
	app.dirty = true;
}

/* A query that starts like a path browses that folder instead. */
static void changed(void)
{
	if (fd.kind == FIND_INPUT) { app.dirty = true; return; }
	if (fd.in.buf[0] && fd.in.buf[1] == ':') /* C:\Users\... as Windows writes it */
		for (char *c = fd.in.buf; *c; c++) if (*c == '\\') *c = '/';
	bool path = fd.kind == FIND_FILES && (plat_is_absolute(fd.in.buf) || !strncmp(fd.in.buf, "~/", 2));
	if (path) {
		char dir[PATH_CAP];
		path_expand(fd.in.buf, dir, sizeof dir);
		char *s = strrchr(dir, '/');
		if (s) s[s == dir || s[-1] == ':' ? 1 : 0] = 0;
		if (!fd.in_dir || strcmp(dir, fd.dir)) { fd.in_dir = true; SDL_strlcpy(fd.dir, dir, sizeof fd.dir); fill(); }
	} else if (fd.in_dir) {
		fd.in_dir = false;
		fill();
	}
	filter(false);
	scroll_y = 0; sel_y = 0;
}

bool ui_find_is(int kind) { return app.mode == MODE_FINDER && fd.kind == kind; }

bool ui_find_has(const char *text)
{
	for (int i = 0; app.mode == MODE_FINDER && i < fd.nshown; i++)
		if (strstr(fd.items[fd.shown[i]].main, text)) return true;
	return false;
}

static bool ask_secretly; /* the question now asked is for a key */

bool ui_secret_field(void)
{
	return app.mode == MODE_FINDER && (fd.kind == FIND_PASSWORD || (fd.kind == FIND_INPUT && ask_secretly));
}

void ui_find(int kind)
{
	app_end_present();
	fd.kind = kind;
	fd.in_dir = false;
	ask_secretly = false;
	rest_pointer();
	field_set(&fd.in, "");
	if (kind == FIND_FILES) { app_note_positions(); if (scan_start()) disk_fresh = true; }
	fill();
	fd.nshown = 0;
	filter(false);
	Doc *d = cur_doc();
	if (kind == FIND_TOC && d) { /* start at the section being read */
		double y = d->ty + vh / d->ts * .3;
		for (int i = 0; i < d->ntoc; i++) if (d->pages[d->toc[i].page].ly + d->toc[i].y <= y) fd.sel = i;
	}
	if (kind == FIND_TABS) fd.sel = app.cur;
	if (kind == FIND_FILES && fd.nshown > 1 && d && nhist && !strcmp(d->path, hist[0].path)) fd.sel = 1; /* o Enter: the previous file */
	scroll_y = sel_y = -1; /* snap to the selection on the first frame */
	if (app.mode != MODE_FINDER) { app.mode = MODE_FINDER; app.pending[0] = 0; app.count = 0; app.hold.code = 0; SDL_StartTextInput(app.win); }
	app.dirty = true;
}

void ui_ask_secret(const char *hint, Answer done)
{
	ui_ask(hint, "", done);
	ask_secretly = true;
}

void ui_ask(const char *hint, const char *value, Answer done)
{
	SDL_strlcpy(ask_hint, hint, sizeof ask_hint);
	answer = done;
	ui_find(FIND_INPUT);
	field_set(&fd.in, value);
}

void ui_choose(const char *hint, char *const *options, int n, Answer done)
{
	SDL_strlcpy(ask_hint, hint, sizeof ask_hint);
	answer = done;
	asked_clear();
	asked = xcalloc((size_t)MAX(n, 1), sizeof *asked);
	for (int i = 0; i < n; i++) asked[nasked++] = xstrdup(options[i]);
	ui_find(FIND_CHOICE);
}

void ui_find_close(void)
{
	app.mode = MODE_NORMAL;
	SDL_StopTextInput(app.win);
	app.dirty = true;
}

void ui_find_files(char **files, int n, bool done)
{
	static int before;
	if (disk_fresh) { /* first batch of a new scan replaces the old list */
		before = ndisk;
		for (int i = 0; i < ndisk; i++) free(disk[i]);
		ndisk = 0; disk_fresh = disk_done = false;
	}
	int had = ndisk;
	for (int i = 0; i < n; i++) VEC_PUSH(disk, ndisk, cdisk, files[i]);
	free(files);
	disk_done = done;
	if (!ui_find_is(FIND_FILES) || fd.in_dir) return;
	/* The first scan fills the list as it goes. Later ones leave the old list
	 * on screen until the new one is whole. */
	if (before) { if (done) { remember_selection(); fill(); filter(true); } }
	else { if (done) remember_selection(); add_disk(had); if (fd.stale == 0) fd.stale = app.now; if (done) filter(true); }
}

static void accept(void)
{
	Doc *d = cur_doc();
	Item *it = fd.nshown ? &fd.items[fd.shown[fd.sel]] : NULL;
	char *q = fd.in.buf, path[PATH_CAP * 2];
	switch (fd.kind) {
	case FIND_INPUT: case FIND_CHOICE: {
		if (fd.kind == FIND_CHOICE && !it) return;
		int choice = fd.kind == FIND_CHOICE && it ? it->id : -1;
		char *text = xstrdup(fd.kind == FIND_CHOICE && it ? it->main : q);
		if (ask_secretly) memset(&fd.in, 0, sizeof fd.in);
		ui_find_close();
		answer(text, choice);
		memset(text, 0, strlen(text));
		free(text);
		return;
	}
	case FIND_PASSWORD:
		if (d && d->state == DOC_LOCKED) {
			Doc *n = doc_open(d->path, q, NULL); /* try again with the password */
			n->start = d->start; n->start_x = d->start_x; n->start_zoom = d->start_zoom; n->has_start = d->has_start;
			n->fit = d->fit; n->rot = d->rot; n->spread = d->spread;
			memcpy(n->marks, d->marks, sizeof n->marks);
			app.docs[app.cur] = n;
			doc_close(d);
		}
		memset(&fd.in, 0, sizeof fd.in);
		ui_find_close();
		return;
	case FIND_FILES:
		if (!it) {
			if (!*q) return;
			ui_find_close();
			app_open(q, true);
			return;
		}
		if (fd.in_dir) {
			SDL_snprintf(path, sizeof path, "%s%s%s", fd.dir, fd.dir[0] && fd.dir[strlen(fd.dir) - 1] == '/' ? "" : "/", it->main);
			if (it->dir) { char t[PATH_CAP]; path_tilde(path, t, sizeof t); field_set(&fd.in, t); changed(); return; }
		} else {
			SDL_strlcpy(path, it->match, sizeof path);
		}
		ui_find_close();
		app_open(path, true);
		return;
	case FIND_TABS:
		if (it) { int i = it->id; ui_find_close(); app_focus(i); }
		return;
	case FIND_TOC:
		if (it && d && d->placed && it->id < d->ntoc) {
			TocItem t = d->toc[it->id];
			ui_find_close();
			const Page *p = &d->pages[t.page];
			view_push_jump(d);
			view_goto_y(d, view_anchor_y(d, t.page, d->rot ? 0 : CLAMP(t.y - p->oy, 0, p->h)));
			app.pill_until = app.now + 1.4;
		}
		return;
	case FIND_COMMANDS: {
		static const char *const alias[][2] = {{"q", "close-tab"}, {"qa", "quit"}, {"q!", "close-tab"}, {"qa!", "quit"}, {"wq", "close-tab"}, {"noh", "clear"},
			{"e", "open"}, {"bd", "close-tab"}, {"ls", "tabs"}, {"b", "tabs"}, {"toc", "contents"}, {"h", "help"}};
		ui_find_close();
		while (*q == ' ' || *q == ':') q++;
		char *end;
		long page = strtol(q, &end, 10);
		if (end != q && !*end) { app_goto_page_number((int)CLAMP(page, 1, 1 << 24)); return; }
		if (end != q && !strcmp(end, "%")) { cmd_run(cmd_find("percent"), (int)page, 0); return; }
		if (!strncmp(q, "e ", 2) || !strncmp(q, "open ", 5)) { app_open(strchr(q, ' ') + 1, true); return; }
		const Command *c = cmd_find(q);
		for (int i = 0; i < COUNT(alias) && !c; i++) if (!strcmp(q, alias[i][0])) c = cmd_find(alias[i][1]);
		if (!c && it) c = &commands[it->id];
		if (c) cmd_run(c, 0, 0); else app_toast("No such command: %s", q);
		return;
	}
	}
}

static int rows_visible(void)
{
	int fit = (int)((vh - 2 * EDGE - HEAD - 40 * u) / ROW);
	return CLAMP(MIN(fd.nshown, fit), 0, 12);
}

static bool forgettable(int row)
{
	const Item *it = &fd.items[fd.shown[row]];
	return (fd.kind == FIND_FILES && !fd.in_dir && it->id) || (fd.kind == FIND_TABS && app.ndocs > 1);
}

/* Drops a row: a file from the history, or an open tab. */
static void forget(int row)
{
	if (row < 0 || row >= fd.nshown || !forgettable(row)) return;
	const Item *it = &fd.items[fd.shown[row]];
	if (fd.kind == FIND_FILES) {
		char p[PATH_CAP];
		path_expand(it->match, p, sizeof p);
		hist_remove(p);
		hist_save();
	} else {
		app_close_tab(it->id);
		if (!ui_find_is(FIND_TABS)) return;
	}
	fill(); filter(false);
	fd.sel = CLAMP(row, 0, MAX(0, fd.nshown - 1));
}

static void act_forget(int row) { forget(row); }
static void act_find_close(int unused) { (void)unused; ui_find_close(); }
static void act_unlock(int unused) { (void)unused; accept(); }

void ui_find_drag(float dy)
{
	int n = rows_visible();
	float max = MAX(0, fd.nshown * ROW - n * ROW);
	scroll_to = scroll_y = CLAMP(scroll_y - dy, 0, max);
	if (n) fd.sel = CLAMP(fd.sel, (int)ceilf(scroll_y / ROW), (int)((scroll_y + n * ROW) / ROW) - 1);
	app.dirty = true;
}

bool ui_find_key(const SDL_KeyboardEvent *k)
{
	bool ctrl = k->mod & MOD_PRIMARY, shift = k->mod & SDL_KMOD_SHIFT;
	int page = MAX(1, rows_visible() - 1), move = 0;
	app.dirty = true;
	switch (k->key) {
	case SDLK_ESCAPE: ui_find_close(); return true;
	case SDLK_LEFTBRACKET: case SDLK_C: if (ctrl) { ui_find_close(); return true; } break;
	case SDLK_BACKSPACE: if (!fd.in.len && fd.kind == FIND_COMMANDS) { ui_find_close(); return true; } break;
	case SDLK_RETURN: case SDLK_KP_ENTER: accept(); return true;
	case SDLK_DOWN: move = 1; break;
	case SDLK_UP: move = -1; break;
	case SDLK_PAGEDOWN: move = page; break;
	case SDLK_PAGEUP: move = -page; break;
	case SDLK_J: case SDLK_N: if (ctrl) move = 1; break;
	case SDLK_K: case SDLK_P: if (ctrl) move = -1; break;
	case SDLK_D: if (ctrl) move = page / 2 + 1; break;
	case SDLK_TAB:
		if (fd.in_dir && fd.nshown && fd.items[fd.shown[fd.sel]].dir) { accept(); return true; }
		move = shift ? -1 : 1;
		break;
	case SDLK_X:
		if (!ctrl || !fd.nshown) break;
		forget(fd.sel);
		return true;
	default: break;
	}
	if (move) {
		if (!fd.nshown) return true;
		int to = fd.sel + move;
		if (abs(move) == 1 && !k->repeat) to = (to + fd.nshown) % fd.nshown; /* wrap, but not while holding */
		fd.sel = CLAMP(to, 0, fd.nshown - 1);
		rest_pointer();
		return true;
	}
	if (field_key(&fd.in, k)) changed();
	return true;
}

void ui_find_text(const char *s) { if (field_text(&fd.in, s)) changed(); }

static Rect find_box(void)
{
	float w = MIN(700 * u, vw - 24 * u), h = HEAD + (fd.kind == FIND_PASSWORD || fd.kind == FIND_INPUT ? 0 : rows_visible() * ROW + (rows_visible() ? 8 * u : 0));
	float x = floorf((vw - w) / 2), y = floorf(EDGE);
	return (Rect){x, y, x + w, y + h};
}

bool ui_find_mouse(float x, float y, bool click, float wheel)
{
	Rect b = find_box();
	if (wheel != 0) { /* the list scrolls; the selection only stays in view */
		int n = rows_visible();
		scroll_to = CLAMP(scroll_to - wheel * ROW, 0, MAX(0, fd.nshown * ROW - n * ROW));
		if (n) fd.sel = CLAMP(fd.sel, (int)ceilf(scroll_to / ROW), (int)((scroll_to + n * ROW) / ROW) - 1);
		rest_pointer();
		app.dirty = true;
		return true;
	}
	if (!rect_has(b, x, y)) { if (click) ui_find_close(); return false; }
	if (rest.resting && hypotf(x - rest.x, y - rest.y) < 8 * u && !click) return true;
	rest.resting = false;
	int row = (int)floorf((y - b.y0 - HEAD - 4 * u + scroll_y) / ROW);
	if (y < b.y0 + HEAD || row < 0 || row >= fd.nshown) return true;
	fd.sel = row;
	app.dirty = true;
	if (click) accept();
	return true;
}

int ui_find_selected(void) { return fd.sel; }

/* The list's scroll thumb. It stops short of the sheet's rounded corners. */
Rect ui_find_thumb(Rect box, float unit, int visible, int total, float scroll)
{
	float top = box.y0 + 54 * unit, track = visible * 36 * unit - 12 * unit;
	float h = MAX(track * (float)visible / (float)total, 16 * unit), span = (float)(total - visible) * 36 * unit;
	float y = top + (track - h) * (span > 0 ? CLAMP(scroll / span, 0, 1) : 0);
	return (Rect){box.x1 - 9 * unit, y, box.x1 - 6.5f * unit, y + h};
}

static void draw_field(const Field *f, float x, float y, float maxw, float size, bool secret, float a, const char *hint)
{
	char dots[1024];
	const char *s = f->buf;
	int cur = f->cur;
	if (secret) {
		int n = 0;
		uint32_t cp;
		cur = 0;
		for (int off = 0, k; (k = utf8_decode(f->buf + off, &cp)) && n + 4 < (int)sizeof dots; off += k) { memcpy(dots + n, "\xe2\x80\xa2", 3); n += 3; if (off < f->cur) cur = n; }
		dots[n] = 0;
		s = dots;
	}
	if (!*s) gfx_text(FONT_REGULAR, size, x + 3 * u, y, with_alpha(theme.faint, a), hint);
	char *left = xstrdup(s);
	left[cur] = 0;
	float cw = gfx_text_width(FONT_REGULAR, size, left), shift = MAX(0, cw - maxw + 4 * u);
	free(left);
	Rect clip = {x - u, y - size * 1.4f, x + maxw, y + size * .7f};
	gfx_clip(&clip);
	gfx_text(FONT_REGULAR, size, x - shift, y, with_alpha(theme.text, a), s);
	gfx_rect((Rect){floorf(x + cw - shift), y - size, floorf(x + cw - shift) + MAX(1, 1.5f * u), y + size * .25f}, 0, with_alpha(theme.accent, a));
	gfx_clip(NULL);
}

static void draw_row(const Item *it, Rect r, bool sel, float a)
{
	float size = 13.5f * u, small = 12 * u, base = floorf((r.y0 + r.y1) / 2 + size * .36f);
	float x = r.x0 + 14 * u + it->level * 16 * u, right = r.x1 - 14 * u;
	Color main = with_alpha(theme.text, a), dim = with_alpha(sel ? theme.dim : mix_color(theme.dim, theme.faint, .4f), a), hl = with_alpha(theme.accent, a);
	if (*it->right) {
		float w = gfx_text_width(FONT_REGULAR, small, it->right);
		gfx_text(FONT_REGULAR, small, right - w, base, dim, it->right);
		right -= w + 14 * u;
	}
	Rect clip = {MAX(r.x0, 0), MAX(r.y0, find_box().y0 + HEAD), right, MIN(r.y1, find_box().y1)};
	if (fd.kind == FIND_FILES && !fd.in_dir) {
		int pos[FUZZY_MAX_HITS], n = 0, m = 0, off = (int)(strlen(it->match) - strlen(it->main)), dpos[FUZZY_MAX_HITS];
		for (int i = 0; i < it->npos && !it->on_title; i++) if (it->pos[i] >= off) pos[n++] = it->pos[i] - off; else dpos[m++] = it->pos[i];
		float w = gfx_text_width(FONT_BOLD, size, it->main), room = right - x;
		if (w > room) { gfx_text_fit(FONT_BOLD, size, x, base, room, false, main, it->main); return; }
		x = gfx_text_hl(FONT_BOLD, size, x, base, main, hl, it->main, pos, n) + 12 * u;
		if (right - x < 40 * u) return;
		if (it->match2) {
			if (gfx_text_width(FONT_REGULAR, small, it->match2) > right - x) gfx_text_fit(FONT_REGULAR, small, x, base, right - x, false, dim, it->match2);
			else {
				x = gfx_text_hl(FONT_REGULAR, small, x, base, dim, hl, it->match2, it->pos, it->on_title ? it->npos : 0) + 12 * u;
				if (right - x > 60 * u) gfx_text_fit(FONT_REGULAR, small, x, base, right - x, true, with_alpha(theme.faint, a), it->sub);
			}
		} else if (gfx_text_width(FONT_REGULAR, small, it->sub) > right - x) {
			gfx_text_fit(FONT_REGULAR, small, x, base, right - x, true, dim, it->sub);
		} else {
			gfx_text_hl(FONT_REGULAR, small, x, base, dim, hl, it->sub, dpos, m);
		}
		return;
	}
	gfx_clip(&clip);
	bool plain = it->on_title || fd.kind == FIND_TABS;
	x = gfx_text_hl(it->level || fd.kind != FIND_TOC ? FONT_REGULAR : FONT_BOLD, size, x, base, main, hl, it->main, it->pos, plain ? 0 : it->npos);
	if (*it->sub && right - x > 80 * u) gfx_text_fit(FONT_REGULAR, small, x + 12 * u, base, right - x - 12 * u, true, dim, it->sub);
	gfx_clip(NULL);
}

static void act_end_present(int i) { (void)i; cmd_run(cmd_find("present"), 0, 0); }

static void act_paste(int unused)
{
	(void)unused;
	char *s = SDL_GetClipboardText();
	if (s) ui_find_text(s);
	SDL_free(s);
}

static void draw_find(void)
{
	if (a_find < .01f) return;
	float a = a_find;
	Rect b = find_box();
	float dy = (1 - a) * -10 * u;
	b.y0 += dy; b.y1 += dy;
	gfx_rect((Rect){0, 0, (float)vw, (float)vh}, 0, with_alpha(0x000000ff, (app.dark > .5f ? .3f : .12f) * a));
	w_glass(b, 22 * u, a, GLASS_SHEET);
	static const char *const hints[] = {"Find a file", "Find a tab", "Find a section", "Command or page number", "Password"};
	float size = 15 * u, base = floorf(b.y0 + HEAD / 2 + size * .36f);
	bool live = app.mode == MODE_FINDER;
	Rect close = {b.x1 - BTN - 7 * u, b.y0 + (HEAD - BTN) / 2, b.x1 - 7 * u, b.y0 + (HEAD + BTN) / 2};
	w_button("close", close, ICON_CLOSE, NULL, false, live ? a : 0, act_find_close, 0);
	float right = close.x0 - 6 * u;
	if (fd.kind == FIND_PASSWORD) {
		Rect go = {right - 84 * u, close.y0, right, close.y1};
		w_button("unlock", go, -1, "Unlock", true, live ? a : 0, act_unlock, 0);
		right = go.x0 - 8 * u;
	}
	if (fd.kind == FIND_INPUT) {
		Rect go = {right - 72 * u, close.y0, right, close.y1};
		w_button("save", go, -1, "Save", true, live ? a : 0, act_unlock, 0);
		right = go.x0 - 8 * u;
		if (ask_secretly) { /* a key is copied from a web page, also by a finger */
			Rect paste = {right - 72 * u, close.y0, right, close.y1};
			w_button("paste", paste, -1, "Paste", false, live ? a : 0, act_paste, 0);
			right = paste.x0 - 8 * u;
		}
	}
	char count[64] = "";
	if (fd.kind != FIND_PASSWORD && fd.kind != FIND_INPUT) SDL_snprintf(count, sizeof count, "%d%s", fd.nfound, fd.kind == FIND_FILES && !disk_done && !fd.in_dir ? " \xe2\x80\xa6" : "");
	float cw = gfx_text_width(FONT_REGULAR, 12 * u, count);
	gfx_text(FONT_REGULAR, 12 * u, right - cw, base, with_alpha(theme.faint, a), count);
	draw_field(&fd.in, b.x0 + 20 * u, base, right - cw - 12 * u - b.x0 - 20 * u, size, fd.kind == FIND_PASSWORD || (fd.kind == FIND_INPUT && ask_secretly), a, fd.kind >= FIND_INPUT ? ask_hint : hints[fd.kind]);
	int n = rows_visible();
	if (!n) return;
	gfx_rect((Rect){b.x0 + 14 * u, b.y0 + HEAD - u, b.x1 - 14 * u, b.y0 + HEAD}, 0, with_alpha(theme.border, a));
	Rect list = {b.x0, b.y0 + HEAD, b.x1, b.y0 + HEAD + n * ROW + 4 * u};
	gfx_clip(&list);
	float top = list.y0 + 4 * u;
	gfx_rect((Rect){b.x0 + 8 * u, top + sel_y - scroll_y, b.x1 - 8 * u, top + sel_y - scroll_y + ROW}, 12 * u, with_alpha(theme.text, .09f * a));
	int first = MAX(0, (int)(scroll_y / ROW));
	for (int i = first; i < fd.nshown && i <= first + n; i++) {
		float y = floorf(top + i * ROW - scroll_y);
		/* a finger cannot select a row without opening it: show every cross */
		bool cross = (i == fd.sel || app.touch_input) && forgettable(i) && y >= list.y0 && y + ROW <= list.y1;
		gfx_clip(&list);
		draw_row(&fd.items[fd.shown[i]], (Rect){b.x0 + 8 * u, y, b.x1 - (cross ? 40 : 8) * u, y + ROW}, i == fd.sel, a);
		if (cross) w_button("forget", (Rect){b.x1 - 44 * u, y + 2 * u, b.x1 - 12 * u, y + ROW - 2 * u}, ICON_CLOSE, NULL, false, live ? a : 0, act_forget, i);
	}
	gfx_clip(NULL);
	if (fd.nshown > n) /* how far down the list we are */
		gfx_rect(ui_find_thumb(b, u, n, fd.nshown, scroll_y), 2 * u, with_alpha(theme.faint, .6f * a));
}

/* ---- link hints ---- */

typedef struct { Link link; Rect r; int in; char label[4]; } Hint; /* r is where the view is heading */
static Hint *hints; static int nhints, chints;

int ui_hint_count(void) { return nhints; }

static void hints_clear(void) { for (int i = 0; i < nhints; i++) free(hints[i].link.uri); nhints = 0; }

void ui_hints_build(Doc *d)
{
	static const char keys[] = "fjdksleiwoghru";
	const int k = (int)sizeof keys - 1;
	hints_clear();
	float off = (float)((d->y - d->ty) * d->s); /* a scroll may still be under way */
	for (int i = 0; i < d->npages; i++) {
		const Page *p = &d->pages[i];
		if (!p->nlinks ) continue;
		for (int j = 0; j < p->nlinks && nhints < k * k; j++) {
			Rect r = view_to_px(d, i, p->links[j].r);
			r.y0 += off; r.y1 += off;
			if (r.y1 < 4 * u || r.y0 > vh - 4 * u || r.x1 < 0 || r.x0 > vw) continue;
			bool dup = false; /* one link broken over lines is still one link */
			for (int q = MAX(0, nhints - 2); q < nhints; q++) {
				const Link *o = &hints[q].link, *l = &p->links[j];
				dup |= l->page >= LINK_WEB && o->page == l->page && fabsf(o->y - l->y) < 1 && fabsf(hints[q].r.y0 - r.y0) < 30 * u && (o->page >= 0 ? o->x == l->x : !strcmp(o->uri, l->uri));
			}
			if (dup) continue;
			Hint h = {.link = p->links[j], .r = r, .in = i};
			if (h.link.uri) h.link.uri = xstrdup(h.link.uri);
			VEC_PUSH(hints, nhints, chints, h);
		}
	}
	for (int i = 0; i < nhints; i++) {
		if (nhints <= k) hints[i].label[0] = keys[i];
		else { hints[i].label[0] = keys[i / k]; hints[i].label[1] = keys[i % k]; }
	}
}

const Link *ui_hint_match(const char *typed, bool *partial)
{
	*partial = false;
	for (int i = 0; i < nhints; i++) {
		if (!strcmp(hints[i].label, typed)) return &hints[i].link;
		*partial |= !strncmp(hints[i].label, typed, strlen(typed));
	}
	return NULL;
}

int ui_hint_page(const Link *l) { return ((const Hint *)l)->in; } /* its first member */

static void draw_hints(const Doc *d)
{
	if (app.mode != MODE_HINTS) return;
	size_t n = strlen(app.hint);
	float size = 12 * u;
	for (int i = 0; i < nhints; i++) {
		if (strncmp(hints[i].label, app.hint, n)) continue;
		char up[4] = {0};
		for (int j = 0; hints[i].label[j]; j++) up[j] = (char)(hints[i].label[j] - 32);
		float w = gfx_text_width(FONT_BOLD, size, up) + 8 * u, h = 17 * u;
		Rect at = view_to_px(d, hints[i].in, hints[i].link.r);
		float x = CLAMP(at.x0 - 4 * u, 2 * u, vw - w - 2 * u), y = CLAMP(at.y0 - h * .55f, 2 * u, vh - h - 2 * u);
		Rect r = {x, y, x + w, y + h};
		w_glass(r, 7 * u, 1, GLASS_ACCENT);
		static const int first[] = {0};
		gfx_text_hl(FONT_BOLD, size, x + 4 * u, floorf(y + h / 2 + size * .37f), 0xffffffff, 0xffffff80, up, first, n ? 1 : 0);
	}
}

/* ---- help ---- */

static float help_h, help_view;
void ui_help_reset(void) { help_y = help_to = 0; about_sheet = false; }
void ui_about(bool about) { about_sheet = about; }
void ui_help_scroll(float d) { help_to = CLAMP(help_to + d, 0, MAX(0, help_h - help_view)); app.dirty = true; }

bool ui_help_key(const SDL_KeyboardEvent *k)
{
	switch (k->key) {
	case SDLK_J: case SDLK_DOWN: ui_help_scroll(60 * u); return true;
	case SDLK_K: case SDLK_UP: ui_help_scroll(-60 * u); return true;
	case SDLK_D: case SDLK_PAGEDOWN: case SDLK_SPACE: ui_help_scroll(help_view * .6f); return true;
	case SDLK_U: case SDLK_PAGEUP: ui_help_scroll(-help_view * .6f); return true;
	default: return k->key >= SDLK_CAPSLOCK; /* modifiers alone do nothing */
	}
}

static bool has_key(const Command *c)
{
	for (int i = 0; i < nbinds; i++) if (binds[i].cmd == c) return true;
	return false;
}

/* As many of a command's keys as fit the column, in order of preference. */
static void draw_keys(const Command *c, float x, float y, float maxw, float size, Color col)
{
	float end = x + maxw;
	bool any = false;
	for (int i = 0; i < nbinds; i++) {
		if (binds[i].cmd != c) continue;
		if (any && x + gfx_text_width(FONT_BOLD, size, binds[i].keys) > end) continue;
		x = gfx_text_fit(FONT_BOLD, size, x, y, end - x, false, col, binds[i].keys) + 9 * u;
		any = true;
	}
}

static void centered(const char *s, int font, float size, float y, Color c)
{
	float w = gfx_text_width(font, size, s);
	if (w > vw - 24 * u) gfx_text_fit(font, size, 12 * u, y, vw - 24 * u, false, c, s);
	else gfx_text(font, size, floorf((vw - w) / 2), y, c, s);
}

#define PROJECT_URL "https://github.com/txtyash/pagemoth"

static void act_project(int unused)
{
	(void)unused;
	if (!script_open_url(PROJECT_URL)) app_toast("Could not open %s", PROJECT_URL);
	else app_toast("Opened %s", PROJECT_URL);
}

static void draw_about(void)
{
	float a = a_help, w = MIN(380 * u, vw - 24 * u), h = 300 * u;
	Rect b = {floorf((vw - w) / 2), floorf(EDGE - (1 - a) * 10 * u), 0, 0};
	b.x1 = b.x0 + w; b.y1 = b.y0 + h;
	gfx_rect((Rect){0, 0, (float)vw, (float)vh}, 0, with_alpha(0x000000ff, (app.dark > .5f ? .3f : .12f) * a));
	w_glass(b, 22 * u, a, GLASS_SHEET);
	gfx_logo(vw / 2.f, b.y0 + 62 * u, 68 * u, a);
	centered("pagemoth", FONT_BOLD, 22 * u, floorf(b.y0 + 130 * u), with_alpha(theme.text, a));
	centered("Version " APP_VERSION, FONT_REGULAR, 12.5f * u, floorf(b.y0 + 152 * u), with_alpha(theme.dim, a));
	centered("A quiet PDF reader", FONT_REGULAR, 13.5f * u, floorf(b.y0 + 180 * u), with_alpha(theme.text, a));
	centered("Free software under the AGPL, version 3 or later", FONT_REGULAR, 12 * u, floorf(b.y0 + 204 * u), with_alpha(theme.dim, a));
	centered("Built with MuPDF, SDL, Inter and Open English WordNet", FONT_REGULAR, 12 * u, floorf(b.y0 + 222 * u), with_alpha(theme.dim, a));
	float live = app.mode == MODE_HELP ? a : 0, bw = 150 * u;
	Rect go = {floorf((vw - bw) / 2), b.y1 - 56 * u, floorf((vw + bw) / 2), b.y1 - 20 * u};
	w_button("project", go, -1, "Project page", true, live, act_project, 0);
	w_button("close", (Rect){b.x1 - BTN - 8 * u, b.y0 + 8 * u, b.x1 - 8 * u, b.y0 + 8 * u + BTN}, ICON_CLOSE, NULL, false, live, act_cancel, 0);
}

static void draw_help(void)
{
	if (a_help < .01f) return;
	if (about_sheet) { draw_about(); return; }
	float a = a_help, size = 12.5f * u, line = 23 * u, pad = 22 * u;
	int cols = CLAMP((int)((vw - 40 * u) / (340 * u)), 1, 3);
	float colw = MIN(340 * u, vw - 40 * u - pad), y[3] = {0, 0, 0};
	int col_of[8] = {0};
	float at[8];
	for (int g = 0; g < ngroups; g++) { /* shortest column takes the next group */
		int n = 0, c = 0;
		for (int i = 0; i < ncommands; i++) n += commands[i].group == g && has_key(&commands[i]);
		for (int i = 1; i < cols; i++) if (y[i] < y[c] - 1) c = i; /* NOLINT(clang-analyzer-core.UndefinedBinaryOperatorResult): cols <= 3 */
		col_of[g] = c; at[g] = y[c];
		y[c] += n * line + 46 * u;
	}
	help_h = MAX(y[0], MAX(y[1], y[2])) - 14 * u;
	help_view = MIN(help_h, vh - 2 * EDGE - 2 * pad);
	float w = cols * colw + pad * 2 - 16 * u;
	Rect b = {floorf((vw - w) / 2), floorf(EDGE - (1 - a) * 10 * u), 0, 0};
	b.x1 = b.x0 + w; b.y1 = b.y0 + help_view + pad * 2;
	gfx_rect((Rect){0, 0, (float)vw, (float)vh}, 0, with_alpha(0x000000ff, (app.dark > .5f ? .3f : .12f) * a));
	w_glass(b, 22 * u, a, GLASS_SHEET);
	Rect clip = {b.x0, b.y0 + pad * .6f, b.x1, b.y1 - pad * .6f};
	gfx_clip(&clip);
	for (int g = 0; g < ngroups; g++) {
		float x = b.x0 + pad + col_of[g] * colw, yy = floorf(b.y0 + pad + at[g] - help_y + 13 * u);
		gfx_text(FONT_BOLD, 13 * u, x, yy, with_alpha(theme.accent, a), group_names[g]);
		yy += line + 2 * u;
		for (int i = 0; i < ncommands; i++) {
			if (commands[i].group != g || !has_key(&commands[i])) continue;
			if (yy > clip.y0 - line && yy < clip.y1 + line) {
				draw_keys(&commands[i], x, yy, 112 * u, size, with_alpha(theme.text, a));
				gfx_text_fit(FONT_REGULAR, size, x + 122 * u, yy, colw - 138 * u, false, with_alpha(theme.dim, a), commands[i].help);
			}
			yy += line;
		}
	}
	gfx_clip(NULL);
	if (help_h > help_view + 1) {
		float track = b.y1 - b.y0 - 24 * u, h = track * help_view / help_h, yy = b.y0 + 12 * u + (track - h) * help_y / (help_h - help_view);
		gfx_rect((Rect){b.x1 - 6 * u, yy, b.x1 - 3 * u, yy + h}, 2 * u, with_alpha(theme.faint, .7f * a));
	}
	w_button("close", (Rect){b.x1 - BTN - 8 * u, b.y0 + 8 * u, b.x1 - 8 * u, b.y0 + 8 * u + BTN}, ICON_CLOSE, NULL, false,
		app.mode == MODE_HELP ? a : 0, act_cancel, 0);
}

/* ---- the bar ---- */

static bool vertical(void) { return app.bar == BAR_LEFT || app.bar == BAR_RIGHT; }
static float reserved(void) { return cfg.toolbar == TOOLBAR_NEVER || app.fullscreen ? 0 : 62 * dpi; }
/* A print leaves its scenery beside the page. */
static float surround(bool sideways)
{
	if (app.present || app.style == STYLE_GLASS) return 0;
	return sideways ? floorf(vw * .11f) : 0;
}
float ui_inset_top(void) { return (!app.present && app.bar == BAR_TOP ? reserved() : 0) + surround(false); }
float ui_inset_bottom(void) { return (!app.present && app.bar == BAR_BOTTOM ? reserved() : 0) + surround(false); }
float ui_inset_side(void) { return (!app.present && vertical() ? reserved() : 0) + surround(true); }

/* Where the bar's strip starts across the window: y for a row, x for a column.
 * On the right it leaves room for the scrollbar. It slides in from its edge. */
static float bar_origin(float a)
{
	float away = (1 - a) * 12 * u;
	switch (app.bar) {
	case BAR_TOP: return floorf(EDGE - away);
	case BAR_LEFT: return floorf(EDGE - away);
	case BAR_RIGHT: return floorf(vw - EDGE - 8 * u - BAR_H + away);
	default: return floorf(vh - EDGE - BAR_H + away);
	}
}

static void capsule(Rect r, float a)
{
	w_glass(r, BAR_H / 2, a, GLASS_BAR);
	if (a > .5f) w_block(r);
}

static void act_menu(int unused)
{
	(void)unused;
	if (menu.pinned) { menu.pinned = menu.hover = false; menu.held_off = true; }
	else menu.pinned = true;
}

bool ui_menu_open(void) { return menu.pinned || menu.hover; }
/* The dance stops a while after the last key or movement: idle means idle. */
static double wiggle_until;
void ui_wiggle(void) { wiggle_until = app.now + 8; }
bool ui_wiggling(void) { return app.mode == MODE_TOOLBAR && cfg.animations && app.now < wiggle_until; }
/* While the bar is rearranged, each component on it and in the menu rocks as
 * the icons of a phone do: about its own middle, a few degrees, none in step
 * with the next. The wide ones turn less, so that no corner travels far. */
static int danced, dancing;
int ui_jiggling(void) { return danced; }
static void jiggle(Rect r, int seat)
{
	if (!ui_wiggling()) return;
	float fade = (float)MIN(1, wiggle_until - app.now), half = MAX(r.x1 - r.x0, r.y1 - r.y0) / 2;
	float most = MIN(.075f, 1.7f * u / MAX(half, 1)), t = (float)app.now * (23 + (float)(seat % 3) * 1.7f) + (float)seat * 2.4f;
	gfx_spin(sinf(t) * most * fade, (r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2, sinf(t * 1.31f + 1) * .6f * u * fade);
	dancing++;
}
static void still_again(void) { gfx_spin(0, 0, 0, 0); }

static uint64_t cut; /* a bit for each tool there was no room for */
bool ui_bar_cut(const char *tool) { int t = tool_find(tool); return t >= 0 && t < 64 && (cut >> t & 1); }

void ui_menu_close(void) { menu.pinned = menu.hover = menu.styles = false; menu.until = 0; app.dirty = true; }
bool ui_menu_has(float x, float y) { return rect_has(menu.button, x, y) || (ui_menu_open() && (rect_has(menu.panel, x, y) || (menu.styles && rect_has(menu.list, x, y)))); }

/* ---- tabs ---- */

#define MAX_TABS 64
static Rect tab_rects[MAX_TABS]; static int ntab_rects;
static float tab_grow[MAX_TABS];
static int tab_hot = -1;

int ui_tab_expanded(void) { return tab_hot; }

int ui_tab_at(float x, float y)
{
	if (a_tool < .5f) return -1;
	for (int i = 0; i < ntab_rects; i++) if (rect_has(tab_rects[i], x, y)) return i;
	return -1;
}

/* The one zoom button: its level at rest, minus and plus under the pointer.
 * It may sit on the bar and in the menu at once; only one is pointed at. */
static struct { int at; bool over; float open; Rect slot[2]; } zoom;
static bool rect_empty(Rect r) { return r.x1 <= r.x0; }
static bool near_rect(Rect r, float x, float y) { return r.x1 > r.x0 && rect_has(rect_grow(r, 4 * u), x, y); }

/* Hover is judged only when the pointer moves, so tabs that shift as one grows
 * cannot take it from each other. */
void ui_pointer(float x, float y)
{
	u = dpi;
	bool on_page = a_tool > .5f && app.mode == MODE_NORMAL && rect_has(peek.chip, x, y);
	if (!on_page) peek.arm = 0;
	else if (!peek.arm) peek.arm = app.now + .25;
	if (pages_peeking()) {
		Rect b = pages_bounds(), c = peek.chip;
		Rect both = {MIN(b.x0, c.x0), MIN(b.y0, c.y0), MAX(b.x1, c.x1), MAX(b.y1, c.y1)};
		if (rect_has(rect_grow(both, 14 * dpi), x, y)) peek.leave = 0;
		else if (!peek.leave) peek.leave = app.now + .3;
	}
	int at = -1;
	for (int i = 0; i < 2; i++) if ((i ? a_menu : a_tool) > .5f && app.mode == MODE_NORMAL && near_rect(zoom.slot[i], x, y)) at = i;
	if (at >= 0 && at != zoom.at) { zoom.at = at; zoom.open = 0; app.dirty = true; }
	if ((at >= 0) != zoom.over) { zoom.over = at >= 0; app.dirty = true; }
	int tab = ui_tab_at(x, y);
	if (tab != tab_hot) { tab_hot = tab; app.dirty = true; }
	bool on_button = a_tool > .5f && rect_has(menu.button, x, y);
	if (!on_button) menu.held_off = false;
	else if (pages_peeking()) app_peek_pages(false); /* the menu takes the peek's place */
	if (on_button && !menu.held_off) {
		if (!menu.hover) app.dirty = true;
		menu.hover = true;
		menu.until = 0;
	} else if (menu.hover) { /* leaving: a moment's grace, across the gap too */
		if (ui_menu_open() && (rect_has(rect_grow(menu.panel, 14 * dpi), x, y) || (menu.styles && rect_has(rect_grow(menu.list, 14 * dpi), x, y)))) menu.until = 0;
		else if (!menu.until) menu.until = app.now + .3;
	}
}

static void tab_button(int i, Rect r, Rect area, float a)
{
	Rect hit = {MAX(r.x0, area.x0), MAX(r.y0, area.y0), MIN(r.x1, area.x1), MIN(r.y1, area.y1)};
	ntab_rects = i + 1;
	tab_rects[i] = hit;
	if (hit.x1 - hit.x0 < 4 * u || hit.y1 - hit.y0 < 4 * u) { tab_rects[i] = (Rect){0}; return; }
	bool cur = i == app.cur;
	char name[24];
	SDL_snprintf(name, sizeof name, "tab-%d", i + 1);
	gfx_rect(r, (r.y1 - r.y0) / 2, with_alpha(theme.text, (cur ? .15f : i == tab_hot ? .12f : .05f) * a));
	w_button(name, hit, -1, NULL, false, a, act_tab, i);
}

static void tab_cross(int i, Rect r, float a)
{
	if (i != app.cur && i != tab_hot) return;
	float h = r.y1 - r.y0;
	Rect c = {r.x1 - h, r.y0, r.x1, r.y1};
	char name[24];
	SDL_snprintf(name, sizeof name, "close-tab-%d", i + 1);
	w_button(name, rect_grow(c, -3 * u), -1, NULL, false, a, act_close_tab, i);
	w_icon(ICON_CLOSE, (c.x0 + c.x1) / 2, (c.y0 + c.y1) / 2, 13 * u, with_alpha(theme.dim, a));
}

/* A row of named pills between x0 and x1. */
static void draw_tab_row(float x0, float x1, float y, float a)
{
	float size = 12 * u, gap = 6 * u, pad = 5 * u, h = BAR_H - pad * 2, room = x1 - x0 - pad * 2;
	int n = MIN(app.ndocs, MAX_TABS);
	if (!n || room < 40 * u) return;
	float w[MAX_TABS] = {0}, total = -gap, grown = 0, before = 0, cur_w = 0;
	float each = CLAMP(room / n - gap, 76 * u, 200 * u);
	for (int i = 0; i < n; i++) {
		float full = gfx_text_width(FONT_BOLD, size, path_base(app.docs[i]->path)) + 44 * u;
		float base = MIN(full, MIN(each, room));
		if (i < app.cur) before += base + gap;
		if (i == app.cur) cur_w = base;
		w[i] = lerpf(base, MIN(full, room), tab_grow[i]);
		total += base + gap;
		grown += w[i] - base;
	}
	/* more tabs than fit: keep the current one in view */
	float shift = total > room ? CLAMP(before + cur_w / 2 - room / 2, 0, total - room) : 0;
	float width = MIN(total + grown, room) + pad * 2;
	Rect back = {x0, y, x0 + width, y + BAR_H};
	capsule(back, a);
	Rect area = {back.x0 + pad, back.y0, back.x1 - pad, back.y1};
	float x = area.x0 - shift;
	/* a grown pill must end inside the window */
	if (tab_hot >= 0 && tab_hot < n) {
		float end = area.x0 - shift;
		for (int i = 0; i <= tab_hot; i++) end += w[i] + (i ? gap : 0);
		x -= MAX(0, end - (area.x0 + room));
	}
	gfx_clip(&area);
	for (int i = 0; i < n; i++) {
		Rect r = {floorf(x), y + pad, floorf(x + w[i]), y + pad + h};
		tab_button(i, r, area, a);
		if (tab_rects[i].x1 > tab_rects[i].x0) {
			bool cur = i == app.cur;
			gfx_clip(&area);
			gfx_text_fit(cur ? FONT_BOLD : FONT_REGULAR, size, r.x0 + 13 * u, floorf(y + BAR_H / 2 + size * .36f), w[i] - 42 * u, false,
				with_alpha(cur || i == tab_hot ? theme.text : theme.dim, a), path_base(app.docs[i]->path));
			tab_cross(i, r, a);
		}
		x += w[i] + gap;
	}
	gfx_clip(NULL);
}

/* A column of numbered pills between y0 and y1; the hovered one reaches into
 * the window to show its name. */
static void draw_tab_column(float y0, float y1, float x, float a)
{
	float size = 12 * u, gap = 6 * u, pad = 4 * u, h = BAR_H - pad * 2, room = y1 - y0 - pad * 2;
	int n = MIN(app.ndocs, MAX_TABS);
	if (!n || room < h) return;
	float total = n * (h + gap) - gap, shift = total > room ? CLAMP(app.cur * (h + gap) + h / 2 - room / 2, 0, total - room) : 0;
	Rect back = {x, y0, x + BAR_H, y0 + MIN(total, room) + pad * 2};
	capsule(back, a);
	Rect area = {0, back.y0 + pad, (float)vw, back.y1 - pad};
	memset(tab_rects, 0, sizeof tab_rects); /* pills scrolled away cannot be hit */
	for (int i = 0; i < n; i++) {
		float y = floorf(back.y0 + pad + i * (h + gap) - shift);
		Rect r = {x + pad, y, x + pad + h, y + h};
		if (i == tab_hot || y + h <= area.y0 || y >= area.y1) continue;
		gfx_clip(&area);
		tab_button(i, r, area, a);
		char num[8];
		SDL_snprintf(num, sizeof num, "%d", i + 1);
		gfx_text(i == app.cur ? FONT_BOLD : FONT_REGULAR, size, floorf((r.x0 + r.x1 - gfx_text_width(FONT_BOLD, size, num)) / 2),
			floorf((r.y0 + r.y1) / 2 + size * .36f), with_alpha(i == app.cur ? theme.text : theme.dim, a), num);
	}
	gfx_clip(NULL);
	ntab_rects = n;
	if (tab_hot < 0 || tab_hot >= n) return;
	const char *name = path_base(app.docs[tab_hot]->path);
	float full = gfx_text_width(FONT_BOLD, size, name) + 54 * u, w = lerpf(h, MIN(full, vw - x - BAR_H), tab_grow[tab_hot]);
	if (app.bar == BAR_RIGHT) w = lerpf(h, MIN(full, x + BAR_H - EDGE), tab_grow[tab_hot]);
	float y = floorf(back.y0 + pad + tab_hot * (h + gap) - shift);
	Rect r = app.bar == BAR_RIGHT ? (Rect){x + BAR_H - pad - w, y, x + BAR_H - pad, y + h} : (Rect){x + pad, y, x + pad + w, y + h};
	w_glass(rect_grow(r, pad), BAR_H / 2, a * tab_grow[tab_hot], GLASS_SHEET);
	int keep = ntab_rects;
	tab_button(tab_hot, r, (Rect){0, 0, (float)vw, (float)vh}, a);
	ntab_rects = keep;
	gfx_text_fit(FONT_BOLD, size, r.x0 + 13 * u, floorf(y + h / 2 + size * .36f), MAX(0, w - 42 * u), false, with_alpha(theme.text, a), name);
	tab_cross(tab_hot, r, a);
}

/* ---- the buttons of the bar, and rearranging them ---- */

#define TRAY BAR_MAX
static Rect item_rects[BAR_MAX], badge_rects[BAR_MAX], tray_rects[TRAY], tray_badges[TRAY], cell_rects[BAR_MAX], zone_rects[ZONES], strip, sheet;
static int item_tools[BAR_MAX], tray_tools[TRAY], nitems_shown, ntray, ncells, edit_cursor, bar_hidden, grid_cols = 1;
enum { FROM_ALL, FROM_BAR, FROM_MENU };
static struct { bool on, moved; int from, tool; float x0, y0; } drag;

static void act_nothing(int unused) { (void)unused; }

static void act_remove(int tool)
{
	Bar b = app.buttons;
	bar_remove(&b, tool);
	app_set_buttons(&b);
}

static void act_menu_remove(int tool)
{
	Bar b = app.menu_buttons;
	bar_remove(&b, tool);
	app_set_menu(&b);
}

/* A new button joins the pill at the start; the page number, the far end. */
static void toggle_tool(int tool)
{
	Bar b = app.buttons;
	if (bar_index(&b, tool) >= 0) bar_remove(&b, tool);
	else bar_add(&b, tool, !strcmp(tools[tool].name, "page") ? ZONE_END : ZONE_START, -1);
	app_set_buttons(&b);
}

static void toggle_menu_tool(int tool)
{
	Bar b = app.menu_buttons;
	if (bar_index(&b, tool) >= 0) bar_remove(&b, tool);
	else bar_add(&b, tool, ZONE_START, -1);
	app_set_menu(&b);
}

static bool tool_usable(int tool, const Doc *d)
{
	const char *n = tools[tool].name;
	static const char *const always[] = {"open", "more", "theme", "fullscreen", "page", "colours", "move-bar", "style", "help", "tutorial", "about"};
	for (int i = 0; i < COUNT(always); i++) if (!strcmp(n, always[i])) return true;
	if (!d || !d->placed) return false;
	if (!strcmp(n, "contents")) return d->ntoc > 0;
	if (!strcmp(n, "back")) return d->ijump > 0;
	return true;
}

static int theme_icon(void)
{
	int mode = app.theme % THEME_MODES;
	return mode == THEME_LIGHT ? ICON_SUN : mode == THEME_DARK ? ICON_MOON : ICON_THEME;
}

static int tool_picture(int tool)
{
	const char *n = tools[tool].name;
	if (!strcmp(n, "theme")) return theme_icon();
	return tools[tool].icon;
}

/* The picture of a tool, as it stands for it while the bar is rearranged. */
static void tool_face(int tool, Rect r, const Doc *d, float a)
{
	float cx = (r.x0 + r.x1) / 2, cy = (r.y0 + r.y1) / 2;
	if (tools[tool].icon >= 0) { w_icon(tool_picture(tool), cx, cy, 20 * u, with_alpha(theme.text, a)); return; }
	char s[24];
	if (!strcmp(tools[tool].name, "zoom")) SDL_snprintf(s, sizeof s, "%d%%", d && d->placed ? (int)(d->ts / view_zoom100() * 100 + .5) : 100);
	else SDL_strlcpy(s, "1/9", sizeof s);
	gfx_text(FONT_BOLD, 12 * u, floorf(cx - gfx_text_width(FONT_BOLD, 12 * u, s) / 2), floorf(cy + 12 * u * .36f), with_alpha(theme.text, a), s);
}

/* A round minus at a button's corner, as phones have it. */
static Rect badge(const char *prefix, int tool, Rect r, float a, Action fn)
{
	float s = 16 * u;
	Rect b = {floorf(r.x1 - s * .7f), floorf(r.y0 - s * .45f), 0, 0};
	b.x1 = b.x0 + s; b.y1 = b.y0 + s;
	gfx_rect(b, s / 2, with_alpha(theme.text, a));
	gfx_rect((Rect){b.x0 + 4 * u, (b.y0 + b.y1) / 2 - u, b.x1 - 4 * u, (b.y0 + b.y1) / 2 + u}, u, with_alpha(theme.panel, a));
	char name[32];
	SDL_snprintf(name, sizeof name, "%s-%s", prefix, tools[tool].name);
	w_button(name, b, -1, NULL, false, a, fn, tool);
	return b;
}

static void zoom_text(char *out, size_t cap, const Doc *d)
{
	SDL_snprintf(out, cap, "%d%%", d && d->placed ? (int)(d->ts / view_zoom100() * 100 + .5) : 100);
}

static void act_zoom(int way)
{
	if (app.touch_input) app.zoom_until = app.now + 4;
	cmd_run(cmd_find(way < 0 ? "zoom-out" : "zoom-in"), 0, 0);
}

/* The level, on the bar (0) or in the menu (1). A finger has no hover: its
 * touch opens the button it was put on. */
static void act_zoom_level(int place)
{
	if (!app.touch_input) { cmd_run(cmd_find("zoom-reset"), 0, 0); return; }
	if (zoom.at != place) { zoom.at = place; zoom.open = 0; }
	app.zoom_until = app.now + 4;
	app.dirty = true;
}

/* The level at rest; pointed at, minus and plus take its place in the same
 * room, so nothing around it moves. */
static void zoom_button(Rect r, const Doc *d, float a, int place)
{
	float o = zoom.at == place ? zoom.open : 0, cx = (r.x0 + r.x1) / 2, cy = (r.y0 + r.y1) / 2;
	bool up = r.y1 - r.y0 > r.x1 - r.x0;
	zoom.slot[place] = r;
	char text[16];
	zoom_text(text, sizeof text, d);
	if (o < .5f) {
		w_button("zoom", r, -1, text, false, a * (1 - 2 * o), act_zoom_level, place);
		return;
	}
	w_area("zoom", r, act_nothing, 0);
	Rect m = up ? (Rect){r.x0, r.y0, r.x1, cy} : (Rect){r.x0, r.y0, cx, r.y1};
	Rect p = up ? (Rect){r.x0, cy, r.x1, r.y1} : (Rect){cx, r.y0, r.x1, r.y1};
	w_button("zoom-out", m, ICON_MINUS, NULL, false, a * (2 * o - 1), act_zoom, -1);
	w_button("zoom-in", p, ICON_PLUS, NULL, false, a * (2 * o - 1), act_zoom, 1);
}

/* A tool as a button that works, in the bar (place 0) or the menu (1). */
static void tool_button(int tool, Rect r, const Doc *d, float a, int place)
{
	const Tool *t = &tools[tool];
	if (!tool_usable(tool, d)) { tool_face(tool, r, d, .4f * a); return; }
	if (!strcmp(t->name, "zoom")) zoom_button(r, d, a, place);
	else if (!strcmp(t->name, "page")) {
		char text[48];
		SDL_snprintf(text, sizeof text, "%d / %d", d && d->placed ? view_page(d) + 1 : 1, d && d->placed ? d->npages : 1);
		command_button(t->name, r, -1, text, false, a, t->command);
	} else if (!strcmp(t->name, "fit")) w_button(t->name, r, t->icon, NULL, false, a, act_fit, 0);
	else command_button(t->name, r, tool_picture(tool), NULL, (!strcmp(t->name, "fullscreen") && app.fullscreen) || (!strcmp(t->name, "tutorial") && app.tour), a, t->command);
}

/* One button on the bar. */
static void bar_button(int tool, Rect r, const Doc *d, float a)
{
	const Tool *t = &tools[tool];
	if (app.mode == MODE_TOOLBAR) {
		int i = nitems_shown++;
		item_rects[i] = r; item_tools[i] = tool;
		char name[32];
		SDL_snprintf(name, sizeof name, "item-%s", t->name);
		jiggle(r, i);
		gfx_rect(r, (r.y1 - r.y0) / 2, with_alpha(theme.text, .07f * a));
		if (!(drag.on && drag.moved && drag.tool == tool)) tool_face(tool, r, d, a);
		w_area(name, r, act_nothing, tool);
		badge_rects[i] = badge("remove", tool, r, a, act_remove);
		still_again();
		return;
	}
	tool_button(tool, r, d, a, 0);
}

bool ui_edit_press(float x, float y)
{
	for (int i = 0; i < nitems_shown; i++) if (rect_has(badge_rects[i], x, y)) return false;
	for (int i = 0; i < ntray; i++) if (rect_has(tray_badges[i], x, y)) return false;
	int tool = -1, from = FROM_ALL;
	for (int i = 0; i < nitems_shown && tool < 0; i++) if (rect_has(item_rects[i], x, y)) { tool = item_tools[i]; from = FROM_BAR; }
	for (int i = 0; i < ntray && tool < 0; i++) if (rect_has(tray_rects[i], x, y)) { tool = tray_tools[i]; from = FROM_MENU; }
	for (int i = 0; i < ncells && tool < 0; i++) if (rect_has(cell_rects[i], x, y)) tool = edit_cursor = i;
	if (tool < 0) return false;
	drag.on = true; drag.moved = false; drag.from = from; drag.tool = tool; drag.x0 = x; drag.y0 = y;
	app.dirty = true;
	return true;
}

void ui_edit_move(float x, float y)
{
	if (!drag.on) { app.dirty = true; return; }
	if (hypotf(x - drag.x0, y - drag.y0) > 6 * dpi) drag.moved = true;
	app.dirty = true;
}

/* Which pill a drop on the bar is meant for: the one under it, else by the
 * third of the bar it fell in. */
static int drop_zone(float x, float y)
{
	for (int z = 0; z < ZONES; z++) if (near_rect(zone_rects[z], x, y)) return z;
	float at = vertical() ? (y - strip.y0) / (strip.y1 - strip.y0) : (x - strip.x0) / (strip.x1 - strip.x0);
	return at < 1 / 3.f ? ZONE_START : at < 2 / 3.f ? ZONE_MIDDLE : ZONE_END;
}

bool ui_edit_release(float x, float y)
{
	if (!drag.on) return false;
	drag.on = false;
	app.dirty = true;
	if (!drag.moved) {
		if (drag.from == FROM_ALL) toggle_tool(drag.tool);
		return true;
	}
	Bar b = app.buttons, m = app.menu_buttons;
	if (near_rect(menu.panel, x, y)) { /* into the menu, ahead of what it was dropped before */
		int before = -1;
		for (int i = 0; i < ntray && before < 0; i++) {
			Rect r = tray_rects[i];
			bool block = tools[tray_tools[i]].span == 10;
			if (tray_tools[i] != drag.tool && (y < r.y0 || (y < r.y1 && (block ? y < (r.y0 + r.y1) / 2 : x < (r.x0 + r.x1) / 2)))) before = tray_tools[i];
		}
		bar_remove(&m, drag.tool);
		bar_add(&m, drag.tool, ZONE_START, before < 0 ? -1 : bar_index(&m, before));
		app_set_menu(&m);
		if (drag.from == FROM_BAR) act_remove(drag.tool);
	} else if (near_rect(sheet, x, y)) { /* back among the others: off where it came from */
		if (drag.from == FROM_BAR) act_remove(drag.tool);
		if (drag.from == FROM_MENU) act_menu_remove(drag.tool);
	} else if (rect_has(rect_grow(strip, 18 * u), x, y)) {
		bool up = vertical();
		int zone = drop_zone(x, y), before = -1;
		for (int i = 0; i < nitems_shown && before < 0; i++) {
			/* the page number keeps the far end of its pill wherever it is listed */
			int t = item_tools[i];
			if (t == drag.tool || !strcmp(tools[t].name, "page")) continue;
			if (b.zone[bar_index(&b, t)] != zone) continue;
			Rect r = item_rects[i];
			if (up ? y < (r.y0 + r.y1) / 2 : x < (r.x0 + r.x1) / 2) before = t;
		}
		bar_remove(&b, drag.tool);
		bar_add(&b, drag.tool, zone, before < 0 ? -1 : bar_place(&b, before));
		app_set_buttons(&b);
		if (drag.from == FROM_MENU) act_menu_remove(drag.tool);
	}
	return true; /* dropped elsewhere: as it was */
}

/* Back to the bar and menu as the config file has them, or as they come. */
static void act_bar_reset(int unused)
{
	(void)unused;
	app_reset_buttons();
}

/* One place along the bar, on into the next pill at a pill's end. */
static void shift_tool(int tool, int way)
{
	Bar b = app.buttons;
	int i = bar_index(&b, tool);
	if (i < 0) return;
	int zone = b.zone[i], to = i + way;
	while (to >= 0 && to < b.n && !strcmp(tools[b.item[to]].name, "page")) to += way;
	if (to >= 0 && to < b.n && b.zone[to] == zone) bar_add(&b, tool, zone, bar_place(&b, b.item[to]));
	else if (zone + way >= 0 && zone + way < ZONES) bar_add(&b, tool, zone + way, way > 0 ? 0 : -1);
	else return;
	app_set_buttons(&b);
}

/* One place earlier or later in the menu. */
static void shift_menu_tool(int tool, int way)
{
	Bar b = app.menu_buttons;
	int i = bar_index(&b, tool);
	if (i < 0 || i + way < 0 || i + way >= b.n) return;
	bar_add(&b, tool, ZONE_START, i + way);
	app_set_menu(&b);
}

bool ui_edit_key(const SDL_KeyboardEvent *k)
{
	static bool g; /* the first half of gb, which opened this and closes it */
	bool closing = g && k->key == SDLK_B;
	g = k->key == SDLK_G && !(k->mod & SDL_KMOD_SHIFT);
	if (closing) return false;
	SDL_Keycode c = k->key;
	bool shift = k->mod & SDL_KMOD_SHIFT;
	int dx = c == SDLK_LEFT || c == SDLK_H ? -1 : c == SDLK_RIGHT || c == SDLK_L ? 1 : 0;
	int dy = c == SDLK_UP || c == SDLK_K ? -1 : c == SDLK_DOWN || c == SDLK_J ? 1 : 0;
	if (c == SDLK_ESCAPE || c == SDLK_Q) return false;
	if (dy && shift) shift_menu_tool(edit_cursor, dy);
	else if (dx && shift) shift_tool(edit_cursor, dx);
	else if (dx) edit_cursor = (edit_cursor + dx + ntools) % ntools;
	else if (dy && edit_cursor + dy * grid_cols >= 0 && edit_cursor + dy * grid_cols < ntools) edit_cursor += dy * grid_cols;
	else if (c == SDLK_RETURN || c == SDLK_KP_ENTER || c == SDLK_SPACE) toggle_tool(edit_cursor);
	else if (c == SDLK_M) toggle_menu_tool(edit_cursor);
	else if (c >= SDLK_1 && c <= SDLK_3) {
		Bar b = app.buttons;
		bar_add(&b, edit_cursor, (int)(c - SDLK_1), -1);
		app_set_buttons(&b);
	} else if (c == SDLK_R && !shift) act_bar_reset(0);
	app.dirty = true;
	return true;
}

/* A pill along the bar, from one place to another. */
static Rect along(float o, float from, float to)
{
	return vertical() ? (Rect){o, from, o + BAR_H, to} : (Rect){from, o, to, o + BAR_H};
}

/* The page number's own pill, at from. */
static void page_pill(float o, float from, float to, const Doc *d, float a)
{
	float pad = 4 * u;
	bool live = d && d->placed, up = vertical(), editing = app.mode == MODE_TOOLBAR;
	int at = live ? view_page(d) : 0, npages = live ? d->npages : 1;
	char page[48], num[16], count[16];
	SDL_snprintf(page, sizeof page, "%d / %d", at + 1, npages);
	SDL_snprintf(num, sizeof num, "%d", at + 1);
	SDL_snprintf(count, sizeof count, "%d", npages);
	Rect p = along(o, from, to);
	if (editing) jiggle(p, nitems_shown);
	capsule(p, a);
	if (!editing) peek.chip = p;
	if (editing) w_area("item-page", rect_grow(p, -pad), act_nothing, 0);
	else command_button("page", rect_grow(p, -pad), -1, up ? NULL : page, false, a, "commands");
	if (up) {
		gfx_text(FONT_BOLD, 13 * u, floorf(o + (BAR_H - gfx_text_width(FONT_BOLD, 13 * u, num)) / 2), floorf(p.y0 + 22 * u), with_alpha(theme.text, a), num);
		gfx_text(FONT_REGULAR, 11 * u, floorf(o + (BAR_H - gfx_text_width(FONT_REGULAR, 11 * u, count)) / 2), floorf(p.y0 + 39 * u), with_alpha(theme.dim, a), count);
	} else if (editing) gfx_text(FONT_BOLD, 13 * u, p.x0 + pad + 13 * u, floorf(o + BAR_H / 2 + 13 * u * .36f), with_alpha(theme.text, a), page);
	if (editing) {
		int i = nitems_shown++, tool = tool_find("page");
		item_rects[i] = p; item_tools[i] = tool;
		badge_rects[i] = badge("remove", tool, p, a, act_remove);
		still_again();
	}
}

static void draw_bar(const Doc *d, float a)
{
	float o = bar_origin(a), pad = 4 * u, gap = 8 * u;
	bool live = d && d->placed, up = vertical();
	ntab_rects = 0;
	Rect m = up ? (Rect){o, EDGE, o + BAR_H, EDGE + BAR_H} : (Rect){EDGE, o, EDGE + BAR_H, o + BAR_H};
	capsule(m, a);
	menu.button = m;
	w_button("menu", rect_grow(m, -pad), ICON_MENU, NULL, ui_menu_open(), a, act_menu, 0);
	float first = up ? m.y1 : m.x1, start = first + gap, end = (up ? vh : vw) - EDGE, last = end;
	bool editing = app.mode == MODE_TOOLBAR;
	nitems_shown = 0;
	peek.chip = zoom.slot[0] = (Rect){0};
	strip = along(o, first, end);

	/* the page number keeps the outer end of its pill */
	int page = tool_find("page"), page_zone = -1;
	float page_size = 0;
	int pi = bar_index(&app.buttons, page);
	if (pi >= 0 && (live || editing)) {
		page_zone = app.buttons.zone[pi];
		char text[48];
		SDL_snprintf(text, sizeof text, "%d / %d", live ? view_page(d) + 1 : 1, live ? d->npages : 1);
		page_size = up ? BAR_H + 6 * u : floorf(gfx_text_width(FONT_BOLD, 13 * u, text) + 26 * u + pad * 2);
	}
	/* as many of the buttons as fit, leaving the tabs some room: the ends first */
	float room = end - start - (app.ndocs && !editing ? 120 * u : 0) - (page_size ? page_size + gap : 0), used = 0;
	float size[BAR_MAX], width[ZONES] = {0};
	int ids[BAR_MAX], zones[BAR_MAX], n = 0, hidden = 0;
	static const int order[ZONES] = {ZONE_START, ZONE_END, ZONE_MIDDLE};
	cut = 0;
	for (int k = 0; k < ZONES; k++) {
		int zone = order[k];
		for (int i = 0; i < app.buttons.n; i++) {
			int t = app.buttons.item[i];
			if (app.buttons.zone[i] != zone || t == page) continue;
			float w = !strcmp(tools[t].name, "zoom") ? 2 * BTN : BTN;
			float need = w + (width[zone] ? 0 : pad * 2 + gap);
			if (used + need > room) { hidden++; if (t < 64) cut |= 1ull << t; continue; }
			used += need;
			width[zone] += need - (width[zone] ? 0 : gap);
			ids[n] = t; zones[n] = zone; size[n++] = w;
		}
	}
	if (editing) bar_hidden = hidden;

	float from[ZONES], to[ZONES];
	/* the far end, inward: the page number, then that pill */
	if (page_zone == ZONE_END) { page_pill(o, end - page_size, end, d, a); end -= page_size + gap; }
	from[ZONE_END] = end - width[ZONE_END]; to[ZONE_END] = end;
	if (width[ZONE_END]) end -= width[ZONE_END] + gap;
	if (page_zone == ZONE_START) { page_pill(o, start, start + page_size, d, a); start += page_size + gap; }
	from[ZONE_START] = start; to[ZONE_START] = start + width[ZONE_START];
	if (width[ZONE_START]) start += width[ZONE_START] + gap;
	/* the middle pill is centred on the window, unless a neighbour is in the way */
	float middle = width[ZONE_MIDDLE] + (page_zone == ZONE_MIDDLE ? page_size + (width[ZONE_MIDDLE] ? gap : 0) : 0);
	float centre = floorf(((up ? vh : vw) - middle) / 2);
	centre = MAX(start, MIN(centre, end - middle));
	from[ZONE_MIDDLE] = centre; to[ZONE_MIDDLE] = centre + width[ZONE_MIDDLE];
	if (page_zone == ZONE_MIDDLE) {
		float at = centre + middle - page_size;
		page_pill(o, at, at + page_size, d, a);
	}

	static const char *const zone_names[ZONES] = {"zone-start", "zone-middle", "zone-end"};
	for (int z = 0; z < ZONES; z++) {
		zone_rects[z] = width[z] ? along(o, from[z], to[z]) : (Rect){0};
		if (!editing && !width[z]) continue;
		if (width[z]) capsule(zone_rects[z], a);
		else { /* room to drop into */
			float len = BTN + pad * 2, at = z == ZONE_START ? from[z] : z == ZONE_END ? to[z] - len : floorf(((up ? vh : vw) - len) / 2);
			if (z == ZONE_MIDDLE) at = MAX(start, MIN(at, end - len));
			if (at < first + gap || at + len > last || (z == ZONE_MIDDLE && at + len > end)) { zone_rects[z] = (Rect){0}; continue; }
			zone_rects[z] = along(o, at, at + len);
			w_glass(zone_rects[z], BAR_H / 2, .6f * a, GLASS_BAR);
			w_block(zone_rects[z]);
			gfx_border(rect_grow(zone_rects[z], -pad), (BAR_H - 2 * pad) / 2, 1.4f * u, with_alpha(theme.accent, .7f * a));
		}
		if (editing) w_area(zone_names[z], zone_rects[z], act_nothing, z);
		float at = from[z] + pad;
		for (int i = 0; i < n; i++) {
			if (zones[i] != z) continue;
			Rect b = up ? (Rect){o + pad, at, o + pad + BTN, at + size[i]} : (Rect){at, o + pad, at + size[i], o + pad + BTN};
			bar_button(ids[i], b, d, a);
			at += size[i];
		}
	}
	if (editing) return; /* the tabs step aside while the bar is rearranged */
	/* the tabs take the wider of the gaps the pills leave */
	float t0 = start, t1 = end;
	if (middle) {
		if (centre - gap - start >= end - (centre + middle + gap)) t1 = centre - gap;
		else t0 = centre + middle + gap;
	}
	if (up) draw_tab_column(t0, t1, o, a);
	else draw_tab_row(t0, t1, o, a);
}

/* ---- the menu ---- */

static void act_theme(int family)
{
	cmd_run(cmd_find((const char *[]){"theme-default", "theme-solarized", "theme-gruvbox", "theme-kanagawa", "theme-rose-pine"}[family]), 0, 0);
}
static void act_bar(int bar) { app_set_bar(bar); ui_menu_close(); }
static void act_styles(int unused) { (void)unused; menu.styles = !menu.styles; app.dirty = true; }

static void chevron(float x, float y, bool up, float a)
{
	float s = 4 * u, d = up ? -1.f : 1.f;
	for (int i = -3; i <= 3; i++) {
		float dx = (float)i / 3 * s;
		gfx_rect((Rect){x + dx - u, y + d * (s / 2 - fabsf(dx)) - u, x + dx + u, y + d * (s / 2 - fabsf(dx)) + u}, u, with_alpha(theme.dim, a));
	}
}

#define CELL (48 * u)
#define MENU_W (5 * CELL + 20 * u)

static void menu_label(float x, float y, const char *s, float a)
{
	gfx_text(FONT_BOLD, 11 * u, x + 6 * u, floorf(y + 14 * u), with_alpha(theme.faint, a), s);
}

static Rect cell(float x, float y, int i, int per_row, float w, float h)
{
	float cx = x + (i % per_row) * w, cy = y + (i / per_row) * h, s = MIN(BTN, h); /* rows close up on a short window */
	return (Rect){floorf(cx + (w - s) / 2), floorf(cy + (h - s) / 2), floorf(cx + (w + s) / 2), floorf(cy + (h + s) / 2)};
}

/* The menu is its list of components, laid out in rows of ten tenths: a button
 * takes two, a block all ten. Heights are as on a window tall enough. */
typedef struct { float x, y, w, h; } Slot;

static float part_height(int tool)
{
	const char *n = tools[tool].name;
	if (!strcmp(n, "colours")) return 22 * u + (float)((nfamilies + 5) / 6) * 38 * u;
	if (!strcmp(n, "move-bar")) return 22 * u + 42 * u;
	if (!strcmp(n, "style")) return 22 * u + 36 * u;
	if (!strcmp(n, "help") || !strcmp(n, "tutorial") || !strcmp(n, "about")) return BTN;
	return 42 * u;
}

static float menu_flow(Slot *slots, float inner)
{
	float x = 0, y = 0, row = 0;
	int used = 0;
	for (int i = 0; i < app.menu_buttons.n; i++) {
		int t = app.menu_buttons.item[i], span = tools[t].span;
		float h = part_height(t);
		/* what is another height starts a row of its own */
		if (used && (used + span > 10 || h != row)) { y += row; used = 0; x = 0; }
		row = h;
		slots[i] = (Slot){x, y, inner * (float)span / 10, h};
		x += slots[i].w;
		used += span;
	}
	return y + (used ? row : 0);
}

static Rect style_pick;

/* The room between the menu and the window's far side. */
static void beside_menu(Rect panel, float *left, float *right)
{
	float bar = 70 * u;
	*left = app.bar == BAR_LEFT ? bar : EDGE;
	*right = vw - (app.bar == BAR_RIGHT ? bar : EDGE);
	if (app.bar == BAR_RIGHT) *right = panel.x0 - 8 * u;
	else *left = panel.x1 + 8 * u;
}

/* The blocks: what is more than one button. */
static bool menu_block(const char *n, Rect at, float squeeze, float a, float live_a)
{
	float x = at.x0, y = at.y0, inner = at.x1 - at.x0;
	if (!strcmp(n, "colours")) {
		menu_label(x, y, "Theme", a);
		y += 22 * u * squeeze;
		bool dark = app_theme_dark(); /* each family shows the side in use */
		for (int f = 0; f < nfamilies; f++) {
			Rect r = cell(x, y, f, 6, inner / 6, 38 * u * squeeze);
			const Look *l = theme_look(f * THEME_MODES, dark);
			Color paper = l ? l->paper : dark ? cfg.dark_bg : cfg.paper, ink = l ? l->accent : cfg.accent;
			float dot = 26 * u * squeeze, cx = (r.x0 + r.x1) / 2, cy = (r.y0 + r.y1) / 2;
			Rect s = {cx - dot / 2, cy - dot / 2, cx + dot / 2, cy + dot / 2};
			gfx_rect(s, dot / 2, with_alpha(paper, a));
			gfx_rect((Rect){cx - 4 * u, cy - 4 * u, cx + 4 * u, cy + 4 * u}, 4 * u, with_alpha(ink, a));
			gfx_border(s, dot / 2, u, with_alpha(theme.text, .25f * a));
			if (app.theme / THEME_MODES == f) gfx_border(rect_grow(s, 3.5f * u), dot / 2 + 3.5f * u, 2 * u, with_alpha(theme.accent, a));
			char name[32];
			SDL_snprintf(name, sizeof name, "theme-%s", f ? looks[(f - 1) * 2].name : "default");
			w_button(name, r, -1, NULL, false, live_a, act_theme, f);
		}
	} else if (!strcmp(n, "move-bar")) {
		menu_label(x, y, "Move the bar", a);
		y += 22 * u * squeeze;
		static const struct { int bar; const char *name; } sides[] = {{BAR_LEFT, "bar-left"}, {BAR_BOTTOM, "bar-bottom"}, {BAR_TOP, "bar-top"}, {BAR_RIGHT, "bar-right"}};
		for (int i = 0; i < 4; i++) {
			Rect r = cell(x, y, i, 4, inner / 4, 42 * u * squeeze);
			w_button(sides[i].name, r, -1, NULL, app.bar == sides[i].bar, live_a, act_bar, sides[i].bar);
			float cx = floorf((r.x0 + r.x1) / 2), cy = floorf((r.y0 + r.y1) / 2);
			Rect s = {cx - 11 * u, cy - 9 * u, cx + 11 * u, cy + 9 * u}, k = {s.x0 + 3 * u, s.y0 + 3 * u, s.x1 - 3 * u, s.y1 - 3 * u};
			gfx_border(s, 4 * u, 1.6f * u, with_alpha(theme.text, a));
			if (sides[i].bar == BAR_LEFT) k.x1 = k.x0 + 4 * u;
			if (sides[i].bar == BAR_RIGHT) k.x0 = k.x1 - 4 * u;
			if (sides[i].bar == BAR_TOP) k.y1 = k.y0 + 4 * u;
			if (sides[i].bar == BAR_BOTTOM) k.y0 = k.y1 - 4 * u;
			gfx_rect(k, u, with_alpha(theme.text, a));
		}
	} else if (!strcmp(n, "style")) {
		static const char *const style_labels[STYLES] = {"Glass", "Ukiyo-e"};
		menu_label(x, y, "Style", a);
		y += 22 * u * squeeze;
		Rect pick = {x + 2 * u, y + 2 * u, x + inner - 2 * u, y + 34 * u * squeeze};
		gfx_rect(pick, (pick.y1 - pick.y0) / 2, with_alpha(theme.text, .06f * a));
		w_button("style", pick, -1, style_labels[app.style], menu.styles, live_a, act_styles, 0);
		chevron(pick.x1 - 18 * u, (pick.y0 + pick.y1) / 2, !menu.styles, a);
		style_pick = pick;
	} else return false;
	return true;
}

/* The list of styles opens over what is above its button, or below when that
 * would leave the window. */
static void style_list(float squeeze, float a, float live_a)
{
	static const char *const style_labels[STYLES] = {"Glass", "Ukiyo-e"};
	static const char *const style_commands[STYLES] = {"style-glass", "style-ukiyo-e"};
	float tall = STYLES * 34 * u * squeeze + 8 * u, top = style_pick.y0 - 4 * u - tall;
	if (top < 4 * u) top = style_pick.y1 + 4 * u;
	Rect list = {style_pick.x0 - 2 * u, top, style_pick.x1 + 2 * u, top + tall};
	menu.list = list;
	gfx_backdrop(20 * u, 3);
	w_glass(list, 16 * u, a, GLASS_SHEET);
	w_block(list);
	for (int i = 0; i < STYLES; i++) {
		float y = list.y0 + 4 * u + (float)i * 34 * u * squeeze;
		Rect r = {list.x0 + 4 * u, y, list.x1 - 4 * u, y + 34 * u * squeeze};
		command_button(style_commands[i], r, -1, style_labels[i], app.style == i, live_a, style_commands[i]);
	}
}

static void draw_menu(const Doc *d)
{
	bool editing = app.mode == MODE_TOOLBAR;
	ntray = 0;
	if ((a_menu < .01f && !editing) || rect_empty(menu.button)) { menu.panel = (Rect){0}; menu.styles = false; zoom.slot[1] = (Rect){0}; return; }
	bool window = !cfg.titlebar && !app.fullscreen;
	float a = editing ? 1 : a_menu, live_a = ui_menu_open() || editing ? a : 0;
	float w = MIN(MENU_W, vw - 2 * EDGE), inner = w - 20 * u;
	Slot slots[BAR_MAX] = {0};
	float h = 10 * u + 40 * u + menu_flow(slots, inner) + 10 * u;
	/* an empty menu being filled still needs somewhere to drop into */
	if (editing && !app.menu_buttons.n) h += 42 * u;
	float slide = (1 - a) * 8 * u;
	Rect m = menu.button, b;
	if (app.bar == BAR_LEFT) b.x0 = m.x1 + 6 * u - slide;
	else if (app.bar == BAR_RIGHT) b.x0 = m.x0 - 6 * u - w + slide;
	else b.x0 = m.x0;
	b.x0 = floorf(CLAMP(b.x0, 4 * u, MAX(4 * u, vw - w - 4 * u)));
	b.x1 = b.x0 + w;
	/* on a short window everything closes up rather than running off it; where
	 * the components cannot stand beside it, they are given the other half */
	float room = vh - 2 * EDGE - BAR_H - 6 * u, left, right;
	beside_menu(b, &left, &right);
	if (editing && right - left < 300 * u) room /= 2;
	float squeeze = MIN(1.f, room / h);
	h *= squeeze;
	if (app.bar == BAR_BOTTOM) b.y0 = m.y0 - 6 * u - h + slide;
	else if (app.bar == BAR_TOP) b.y0 = m.y1 + 6 * u - slide;
	else b.y0 = m.y0;
	b.y0 = floorf(MAX(b.y0, 4 * u));
	b.y1 = b.y0 + h;
	menu.panel = b;
	w_glass(b, 20 * u, a, GLASS_SHEET);
	if (a > .5f) w_block(b);
	float x = b.x0 + 10 * u, y = b.y0 + 10 * u * squeeze;

	gfx_logo(x + 16 * u, y + 17 * u * squeeze, 24 * u * squeeze, a);
	gfx_text(FONT_BOLD, 13.5f * u, x + 36 * u, floorf(y + 17 * u * squeeze + 5 * u), with_alpha(theme.text, a), "pagemoth");
	{ /* the pencil is not a component: it is the way back to any of them */
		float px = b.x1 - 8 * u - (window ? 4 : 1) * 32 * u, size = 30 * u * squeeze;
		command_button("edit-toolbar", (Rect){px + u, y + 2 * u, px + u + size, y + 2 * u + size}, ICON_PENCIL, NULL, editing, live_a, "edit-toolbar");
	}
	if (window) { /* there is no title bar to hold these */
		static const struct { const char *name, *command; int icon; } win[] = {
			{"window-minimize", "minimize", ICON_MINUS}, {"window-maximize", "maximize", ICON_MAXIMIZE}, {"window-close", "quit", ICON_CLOSE}};
		for (int i = 0; i < 3; i++) {
			float wx = b.x1 - 8 * u - (3 - i) * 32 * u, size = 30 * u * squeeze;
			command_button(win[i].name, (Rect){wx + u, y + 2 * u, wx + u + size, y + 2 * u + size}, win[i].icon, NULL, false, live_a, win[i].command);
		}
	}
	y += 40 * u * squeeze;

	zoom.slot[1] = (Rect){0};
	bool styled = false;
	for (int i = 0; i < app.menu_buttons.n; i++) {
		int t = app.menu_buttons.item[i];
		const char *n = tools[t].name;
		const Slot *s = &slots[i];
		Rect at = {floorf(x + s->x), floorf(y + s->y * squeeze), floorf(x + s->x + s->w), floorf(y + (s->y + s->h) * squeeze)};
		float cx = floorf((at.x0 + at.x1) / 2), cy = floorf((at.y0 + at.y1) / 2), tall = MIN(BTN, at.y1 - at.y0);
		float wide = !strcmp(n, "zoom") || !strcmp(n, "page") ? 2 * BTN : BTN;
		Rect r = {cx - floorf(wide / 2), cy - floorf(tall / 2), cx + floorf(wide / 2), cy + floorf(tall / 2)};
		if (editing) jiggle(!strcmp(n, "colours") || !strcmp(n, "move-bar") || !strcmp(n, "style") || !strcmp(n, "help") || !strcmp(n, "tutorial") || !strcmp(n, "about") ? at : r, 20 + i);
		if (menu_block(n, at, squeeze, a, live_a)) { r = at; styled |= !strcmp(n, "style"); }
		else if (!strcmp(n, "help") || !strcmp(n, "tutorial") || !strcmp(n, "about")) {
			r = at;
			command_button(n, r, -1, !strcmp(n, "help") ? "All keys" : !strcmp(n, "tutorial") ? "Tour" : tools[t].label,
				!strcmp(n, "tutorial") && app.tour, live_a, tools[t].command);
		} else if (!(editing && !strcmp(n, "zoom"))) tool_button(t, r, d, live_a, 1);
		if (!editing) continue;
		int k = ntray++;
		tray_rects[k] = r; tray_tools[k] = t;
		gfx_rect(r, MIN(14 * u, (r.y1 - r.y0) / 2), with_alpha(theme.text, .07f * a));
		if (!strcmp(n, "zoom") && !(drag.on && drag.moved && drag.from == FROM_MENU && drag.tool == t)) tool_face(t, r, d, a);
		char name[32];
		SDL_snprintf(name, sizeof name, "menu-item-%s", n);
		w_area(name, r, act_nothing, t); /* over what is in it: nothing works while editing */
		tray_badges[k] = badge("menu-remove", t, r, a, act_menu_remove);
		still_again();
	}
	if (editing && !app.menu_buttons.n) menu_label(x, y, "Drop components here", a);

	/* the list opens over what is in the menu */
	if (menu.styles && !styled) menu.styles = false;
	if (menu.styles) style_list(squeeze, a, live_a);
}

/* ---- the components pane ---- */

/* Every component there is. It is looked at for a while, so it opens at the
 * top; the bar and the menu are rearranged where they are. */
static void draw_edit(const Doc *d)
{
	ncells = 0;
	sheet = (Rect){0};
	if (app.mode != MODE_TOOLBAR) return;
	float a = 1, pad = 14 * u, bar = 70 * u;
	float left = app.bar == BAR_LEFT ? bar : EDGE, right = vw - (app.bar == BAR_RIGHT ? bar : EDGE);
	float top = app.bar == BAR_TOP ? bar : EDGE, bottom = vh - (app.bar == BAR_BOTTOM ? bar : EDGE);
	/* beside the menu where there is room for both, else above or below it */
	if (!rect_empty(menu.panel)) {
		float l, r;
		beside_menu(menu.panel, &l, &r);
		if (r - l >= 300 * u) { left = l; right = r; }
		else if (app.bar != BAR_BOTTOM) top = menu.panel.y1 + 8 * u;
		else bottom = MIN(bottom, menu.panel.y0 - 8 * u);
	}
	float w = MIN(560 * u, right - left), inner = w - 2 * pad;
	int cols = MAX(3, (int)(inner / (48 * u))), rows = (ntools + cols - 1) / cols;
	grid_cols = cols;
	float h = 2 * pad + 36 * u + 22 * u + rows * 42 * u + 8 * u + 58 * u;
	float squeeze = CLAMP((bottom - top) / h, .1f, 1.f), row = 42 * u * squeeze, c = inner / cols;
	float x = floorf((left + right - w) / 2), y = floorf(top);
	sheet = (Rect){x, y, x + w, floorf(y + h * squeeze)};
	w_glass(sheet, 22 * u, a, GLASS_SHEET);
	w_block(sheet);
	x += pad;
	y += pad * squeeze;
	gfx_text(FONT_BOLD, 15 * u, x + 6 * u, floorf(y + 18 * u * squeeze + 5 * u), with_alpha(theme.text, a), "Components");
	command_button("edit-done", (Rect){x + inner - 76 * u, y, x + inner, y + 32 * u * squeeze}, -1, "Done", false, a, "edit-toolbar");
	w_button("edit-reset", (Rect){x + inner - 156 * u, y, x + inner - 80 * u, y + 32 * u * squeeze}, -1, "Reset", false, a, act_bar_reset, 0);
	y += 36 * u * squeeze;

	menu_label(x, y, "Drag to the bar or the menu", a);
	y += 22 * u * squeeze;
	int hover = edit_cursor;
	for (int i = 0; i < ntools; i++) {
		Rect r = cell(x, y, i, cols, c, row);
		cell_rects[ncells++] = r;
		if (bar_index(&app.buttons, i) >= 0 || bar_index(&app.menu_buttons, i) >= 0) gfx_rect(r, (r.y1 - r.y0) / 2, with_alpha(theme.accent, .22f * a));
		if (i == edit_cursor) gfx_border(r, (r.y1 - r.y0) / 2, 1.6f * u, with_alpha(theme.accent, a));
		if (app.mouse_in && rect_has(r, app.mouse_x, app.mouse_y)) hover = i;
		if (!(drag.on && drag.moved && drag.from == FROM_ALL && drag.tool == i)) tool_face(i, r, d, a);
		char name[32];
		SDL_snprintf(name, sizeof name, "add-%s", tools[i].name);
		w_area(name, r, act_nothing, i);
	}
	y += rows * row + 8 * u * squeeze;

	char note[128];
	if (bar_hidden) SDL_snprintf(note, sizeof note, "%s \u00b7 %d more on the bar than fit", tools[hover].label, bar_hidden);
	menu_label(x, y, bar_hidden ? note : tools[hover].label, a);
	menu_label(x, y + 18 * u * squeeze, "Enter: bar \u00b7 m: menu \u00b7 1 2 3: left, middle, right", a);
	menu_label(x, y + 36 * u * squeeze, "H L: move on the bar \u00b7 J K: in the menu \u00b7 r: reset", a);
}

/* ---- the scrollbar, page number and other small things ---- */

Rect ui_scrollbar(const Doc *d)
{
	double view = vh / d->ts, min = view_min_y(d), max = view_max_y(d), span = max - min;
	double total = MAX(span + view, view);
	float h = (float)MAX(vh * view / total, 32 * dpi), y = span > 0 ? (float)((vh - h) * CLAMP((d->y - min) / span, 0, 1)) : 0;
	return (Rect){(float)vw - 10 * dpi, y, (float)vw, y + h};
}

/* A small capsule, right-aligned; returns where the next one ends. With a
 * name it is also a button. */
static float chip(float right, float top, const char *s, int font, int kind, float a, const char *name, Action fn)
{
	float size = 12 * u, w = gfx_text_width(font, size, s) + 24 * u, h = 30 * u;
	Rect r = {floorf(right - w), floorf(top), floorf(right), floorf(top + h)};
	w_glass(r, h / 2, a, kind);
	if (name) w_button(name, r, -1, NULL, false, a, fn, 0);
	else if (a > .5f) w_block(r);
	gfx_text(font, size, r.x0 + 12 * u, floorf(r.y0 + h / 2 + size * .36f),
		with_alpha(kind == GLASS_ACCENT ? 0xffffffff : theme.text, a), s);
	return r.x0 - 8 * u;
}

static void act_copy(int unused) { (void)unused; cmd_run(cmd_find("copy"), 0, 0); }
static void act_highlight(int unused) { (void)unused; cmd_run(cmd_find("highlight"), 0, 0); }
static void act_note(int unused) { (void)unused; cmd_run(cmd_find("note"), 0, 0); }

static int hit_number(const Doc *d)
{
	if (d->cur_page < 0) return 0;
	int n = d->cur_hit + 1;
	for (int i = 0; i < d->cur_page; i++) n += d->pages[i].nhits;
	return n;
}

static void hit_label(const Doc *d, char *s, size_t cap)
{
	const char *more = d->searching ? "+" : "";
	if (!d->hits_total) SDL_strlcpy(s, d->searching ? "searching" : *app.query ? "no matches" : "", cap);
	else SDL_snprintf(s, cap, "%d of %d%s", hit_number(d), d->hits_total, more);
}

static void draw_scrollbar(const Doc *d)
{
	if (a_bar < .01f) return;
	Rect bar = ui_scrollbar(d);
	bool wide = app.drag_scrollbar || (app.mouse_in && app.mouse_x > vw - 14 * u);
	float w = (wide ? 6 : 3) * u;
	gfx_rect((Rect){vw - w - 2 * u, bar.y0 + 2 * u, vw - 2 * u, bar.y1 - 2 * u}, w / 2, with_alpha(app.dark > .5f ? 0xffffffff : 0x000000ff, (wide ? .5f : .32f) * a_bar));
}

/* The Copy button sits by the end of the selection, where the pointer let go. */
/* ---- the dictionary's popup ---- */

/* The word it was closed on: it stays away until another is selected. */
static struct { char word[64]; TextPos a, b; bool closed; char asked[64]; } defined;

static void act_define_close(int unused)
{
	(void)unused;
	defined.closed = true;
	app.dirty = true;
}
static void act_wiktionary(int unused) { (void)unused; cmd_run(cmd_find("wiktionary"), 0, 0); }
static void act_webster(int unused) { (void)unused; cmd_run(cmd_find("webster"), 0, 0); }
static void act_webster_key(int unused) { (void)unused; cmd_run(cmd_find("webster-key"), 0, 0); }

/* The selection, when it is a word or a short phrase taken whole. */
bool ui_selected_word(Doc *d, char *out, size_t cap)
{
	if (!d || !d->has_sel || d->sel_lines) return false;
	TextPos lo, hi;
	sel_range(d, &lo, &hi);
	const PageText *t = d->pages[lo.page].text;
	if (lo.page != hi.page || !t || hi.ch >= t->n || hi.ch - lo.ch > 60) return false;
	/* not a piece of a word, as visual mode's cursor often holds */
	int a, b;
	sel_word(t, lo.ch, &a, &b);
	if (a < lo.ch && t->ch[lo.ch].cp != ' ') return false;
	sel_word(t, hi.ch, &a, &b);
	if (b > hi.ch && t->ch[hi.ch].cp != ' ') return false;
	char *s = sel_copy(d);
	bool ok = dict_word(s, out, cap);
	free(s);
	return ok;
}

/* Lines of text wrapped to a width; draws when `draw`, returns the height. */
static float paragraph(float x, float y, float w, float size, Color color, const char *text, int most, bool draw)
{
	size_t fit = (size_t)MAX(12.f, w / (gfx_text_width(FONT_REGULAR, size, "abcdefghijklmnopqrstuvwxyz ") / 27));
	const char *p = text, *s;
	size_t len;
	float h = 0, step = floorf(size * 1.4f);
	for (int i = 0; i < most && (s = next_line(&p, fit, &len)); i++, h += step) {
		char line[400];
		SDL_snprintf(line, sizeof line, "%.*s%s", (int)len, s, i == most - 1 && *p ? "\u2026" : "");
		if (draw) gfx_text(FONT_REGULAR, size, x, floorf(y + h + size), color, line);
	}
	return h;
}

/* The meanings, laid out from y; returns the height they take. */
static float senses(const Entry *e, float x, float y, float w, float limit, bool draw)
{
	float h = 0;
	char s[240];
	const char *part = "", *of = "";
	for (int i = 0; i < e->n; i++) {
		const Sense *m = &e->sense[i];
		float need = paragraph(x, 0, w - 14 * u, 13 * u, theme.text, m->def, 3, false) + 18 * u;
		if (i && h + need > limit) break;
		if (strcmp(m->part, part) || strcmp(m->of, of)) {
			part = m->part; of = m->of;
			if (strcmp(of, e->word)) SDL_snprintf(s, sizeof s, "%s \u00b7 %s", of, part);
			else SDL_strlcpy(s, part, sizeof s);
			if (draw) gfx_text(FONT_BOLD, 11 * u, x, floorf(y + h + 13 * u), theme.accent, s);
			h += 19 * u;
		}
		if (draw) gfx_text(FONT_REGULAR, 13 * u, x, floorf(y + h + 13 * u), theme.faint, "\u2022");
		h += paragraph(x + 14 * u, y + h, w - 14 * u, 13 * u, theme.text, m->def, 3, draw);
		if (*m->example) {
			SDL_snprintf(s, sizeof s, "\u201c%s\u201d", m->example);
			h += paragraph(x + 14 * u, y + h, w - 14 * u, 12 * u, theme.dim, s, 2, draw);
		}
		if (*m->syn) {
			SDL_snprintf(s, sizeof s, "Also: %s", m->syn);
			h += paragraph(x + 14 * u, y + h, w - 14 * u, 12 * u, theme.dim, s, 1, draw);
		}
		h += 5 * u;
	}
	return h;
}

static int webster_shown; /* what the panel last had from it */
static int webster_logo; /* and the size its logo was drawn at */
int ui_webster(void) { return webster_shown; }
int ui_webster_logo(void) { return webster_logo; }

/* Merriam-Webster's answer: how it is said, what it means, where it is from. */
static float webster_body(const Webster *m, float x, float y, float w, float limit, bool draw)
{
	float h = 0;
	char s[480];
	if (*m->say) {
		SDL_snprintf(s, sizeof s, "\\%s\\", m->say);
		h += paragraph(x, y + h, w, 12 * u, theme.dim, s, 1, draw) + 3 * u;
	}
	/* the origin is wanted even when the meanings are long: keep it room */
	float origin = *m->origin ? paragraph(x, 0, w, 12 * u, theme.dim, m->origin, 3, false) + 18 * u : 0;
	for (int i = 0; i < m->n; i++) {
		const WebsterUse *use = &m->use[i];
		if (i && h + 40 * u + origin > limit) break;
		if (draw) gfx_text(FONT_BOLD, 11 * u, x, floorf(y + h + 13 * u), theme.accent, use->part);
		h += 19 * u;
		for (int k = 0; k < use->n; k++) {
			float need = paragraph(x + 14 * u, 0, w - 14 * u, 13 * u, theme.text, use->def[k], 3, false);
			if ((i || k) && h + need + origin > limit) break;
			if (draw) gfx_text(FONT_REGULAR, 13 * u, x, floorf(y + h + 13 * u), theme.faint, "\u2022");
			h += paragraph(x + 14 * u, y + h, w - 14 * u, 13 * u, theme.text, use->def[k], 3, draw) + 3 * u;
		}
	}
	if (origin > 0 && h + origin <= limit + 20 * u) {
		if (draw) gfx_text(FONT_BOLD, 11 * u, x, floorf(y + h + 13 * u), theme.accent, "origin");
		h += 18 * u;
		h += paragraph(x, y + h, w, 12 * u, theme.dim, m->origin, 3, draw);
	}
	return h;
}

/* Merriam-Webster's terms forbid queries no person made: not those of a
 * recording, nor of words selected from outside. */
static bool may_ask(const Doc *d)
{
	bool outside = d->sel_driven && !memcmp(&d->sel_a, &d->driven_a, sizeof d->sel_a) && !memcmp(&d->sel_b, &d->driven_b, sizeof d->sel_b);
	return !outside && !script_replaying();
}

/* A panel by the selected word: its meanings, or that they are on their way. */
static void draw_definition(Doc *d, Rect word, float chips_y, double now, bool *busy)
{
	char w[64];
	if (!cfg.dictionary || !dict_built() || ptr_selecting() || !ui_selected_word(d, w, sizeof w)) return;
	TextPos lo, hi;
	sel_range(d, &lo, &hi);
	if (strcmp(w, defined.word) || lo.ch != defined.a.ch || hi.ch != defined.b.ch || lo.page != defined.a.page) {
		SDL_strlcpy(defined.word, w, sizeof defined.word);
		defined.a = lo; defined.b = hi;
		defined.closed = false;
		mw_retry(); /* a new selection is a new try */
	}
	webster_logo = 0;
	if (defined.closed) return;
	static Entry e;
	int state = dict_ask(w, &e);
	/* a few words that are nothing together are a passage, not a phrase */
	if (state == DICT_OFF || (strchr(w, ' ') && state != DICT_FOUND)) return;

	float pad = 14 * u, width = MIN(340 * u, vw - 2 * EDGE), inner = width - 2 * pad, head = 40 * u;
	/* the built-in answer shows at once; Merriam-Webster's takes its place */
	static Webster m;
	int web = hist_ui_webster != 0 && state != DICT_LOADING ? mw_ask(w, &m, may_ask(d)) : MW_OFF;
	bool wide = web == MW_FOUND;
	webster_shown = web;
	static const char *const trouble[] = {[MW_FAILED] = "Merriam-Webster cannot be reached", [MW_BADKEY] = "Merriam-Webster refused the key",
		[MW_LIMIT] = "Merriam-Webster: too many look-ups today", [MW_NOCURL] = "Merriam-Webster needs curl installed",
		[MW_NONE] = "Not in Merriam-Webster", [MW_LOADING] = "Asking Merriam-Webster\u2026"};
	const char *note = web > MW_OFF && web != MW_FOUND ? trouble[web] : NULL;

	float bar = reserved(), below = MAX(word.y1, chips_y + 30 * u) + 8 * u, above = MIN(word.y0, chips_y) - 8 * u;
	float room_below = vh - EDGE - bar - below, room_above = above - EDGE;
	bool under = room_below >= 220 * u || room_below >= room_above;
	/* their logo stands by their words, at one of the sizes they allow */
	int logo = u < 1.5f ? 50 : u < 2.25f ? 100 : 125;
	float foot = wide ? (float)logo + 16 * u : 36 * u, extra = note ? 20 * u : 0;
	float room = MIN(under ? room_below : room_above, (wide ? 420 : 340) * u) - head - foot - extra - 8 * u;
	if (room < 60 * u && wide) { /* no room for theirs with its logo: ours still fits */
		wide = false;
		note = "No room here for Merriam-Webster\u2019s answer";
		if (!extra) extra = 20 * u;
		foot = 36 * u;
		room = MIN(under ? room_below : room_above, 340 * u) - head - foot - extra - 8 * u;
	}
	if (room < 60 * u) return;
	float body = wide ? webster_body(&m, 0, 0, inner, room, false)
		: state == DICT_FOUND ? senses(&e, 0, 0, inner, room, false) : 26 * u;
	float h = head + body + extra + foot + 4 * u;
	float x = CLAMP((word.x0 + word.x1 - width) / 2, EDGE + (app.bar == BAR_LEFT ? a_tool * (BAR_H + 14 * u) : 0),
		MAX(EDGE, vw - width - EDGE - (app.bar == BAR_RIGHT ? a_tool * (BAR_H + 14 * u) : 0)));
	float y = floorf(under ? below : above - h);
	Rect b = {floorf(x), y, floorf(x) + width, floorf(y + h)};
	gfx_backdrop(20 * u, 3); /* it is read: what is under it is blurred as under a sheet */
	w_glass(b, 18 * u, 1, GLASS_SHEET);
	w_block(b);
	gfx_text_fit(FONT_BOLD, 16 * u, b.x0 + pad, floorf(y + 26 * u), inner - 130 * u, false, theme.text,
		wide ? m.word : state == DICT_FOUND ? e.word : w);
	Rect close = {b.x1 - 36 * u, y + 5 * u, b.x1 - 6 * u, y + 35 * u};
	w_button("define-close", close, ICON_CLOSE, NULL, false, 1, act_define_close, 0);
	w_button("define-online", (Rect){close.x0 - 90 * u, close.y0, close.x0 - 4 * u, close.y1}, -1, "Wiktionary", false, 1, act_wiktionary, 0);
	if (wide) webster_body(&m, b.x0 + pad, y + head, inner, room, true);
	else if (state == DICT_FOUND) senses(&e, b.x0 + pad, y + head, inner, room, true);
	else if (state == DICT_NONE) gfx_text(FONT_REGULAR, 13 * u, b.x0 + pad, floorf(y + head + 14 * u), theme.dim, "Not in the dictionary built in.");
	else gfx_text(FONT_REGULAR, 13 * u, b.x0 + pad, floorf(y + head + 10 * u), theme.dim, "Looking it up\u2026");
	if (note) gfx_text(FONT_REGULAR, 11 * u, b.x0 + pad, floorf(y + head + body + 13 * u), theme.dim, note);
	if (state == DICT_LOADING || web == MW_LOADING) {
		float lw = inner, t = (float)fmod(now, 1.2) / 1.2f, k = .5f - .5f * cosf(t * 6.2831853f);
		float ly = state == DICT_LOADING ? y + head + 20 * u : y + head + body + 17 * u;
		gfx_rect((Rect){b.x0 + pad, ly, b.x0 + pad + lw, ly + 2 * u}, u, with_alpha(theme.text, .1f));
		gfx_rect((Rect){b.x0 + pad + (lw - 60 * u) * k, ly, b.x0 + pad + (lw - 60 * u) * k + 60 * u, ly + 2 * u}, u, theme.accent);
		*busy = true;
	}
	/* whose words these are, and the way to the other dictionary or to a key */
	if (wide) {
		float ly = floorf(b.y1 - (float)logo - 8 * u), tx = b.x0 + pad + (float)logo + 8 * u;
		gfx_webster_logo(floorf(b.x0 + pad), ly, logo, app.dark > .5f);
		webster_logo = logo;
		gfx_text(FONT_REGULAR, 10 * u, tx, floorf(ly + (float)logo / 2 - 3 * u), theme.faint, "Merriam-Webster\u2019s");
		gfx_text(FONT_REGULAR, 10 * u, tx, floorf(ly + (float)logo / 2 + 11 * u), theme.faint, "Collegiate\u00ae");
	} else gfx_text(FONT_REGULAR, 10 * u, b.x0 + pad, floorf(b.y1 - 14 * u), theme.faint, "Open English WordNet");
	bool key = mw_has_key();
	const char *other = !key ? "Add Merriam-Webster key" : hist_ui_webster == 0 ? "Use Merriam-Webster" : "Use WordNet";
	if (key && web == MW_BADKEY) other = "Change key";
	float ow = gfx_text_width(FONT_BOLD, 13 * u, other) + 24 * u;
	Rect r = {b.x1 - ow - 8 * u, b.y1 - 32 * u, b.x1 - 8 * u, b.y1 - 6 * u};
	w_button(!key || web == MW_BADKEY ? "define-key" : "define-source", r, -1, other, false, 1,
		!key || web == MW_BADKEY ? act_webster_key : act_webster, 0);
}

static void draw_copy(Doc *d, double now, bool *busy)
{
	if (!d->has_sel) *defined.word = 0; /* selected again, a word is new: shown, and asked for */
	if (!d->has_sel || (app.mode != MODE_NORMAL && app.mode != MODE_VISUAL)) return;
	const PageText *t = d->pages[d->sel_b.page].text;
	static const struct { const char *name, *label; Action fn; } all[] = {
		{"highlight", "Highlight", act_highlight}, {"copy", "Copy", act_copy}, {"note", "Note", act_note}};
	/* only a PDF can be marked: other documents just get Copy, the middle one */
	int first = d->pdf ? 0 : 1, last = d->pdf ? 2 : 1;
	float cw[3], w = -8 * u, h = 30 * u;
	for (int i = first; i <= last; i++) w += (cw[i] = gfx_text_width(FONT_BOLD, 12 * u, all[i].label) + 24 * u) + 8 * u;
	float x = (vw - w) / 2, y = EDGE;
	Rect r = {x, y, x + w, y};
	if (t && d->sel_b.ch < t->n) {
		r = view_to_px(d, d->sel_b.page, char_rect(t, d->sel_b.ch));
		x = (r.x0 + r.x1 - w) / 2;
		y = r.y0 - h - 8 * u;
		if (y < EDGE) y = r.y1 + 8 * u;
	}
	/* scrolled out of sight, it waits at the nearest edge */
	float side = a_tool * (BAR_H + 14 * u);
	float lo = EDGE + (app.bar == BAR_LEFT ? side : 0), hi = vw - w - EDGE - (app.bar == BAR_RIGHT ? side : 0);
	x = CLAMP(x, lo, MAX(lo, hi));
	y = CLAMP(y, EDGE, MAX(EDGE, vh - h - EDGE - reserved()));
	float right = x + w;
	for (int i = last; i >= first; i--) right = chip(right, y, all[i].label, FONT_BOLD, GLASS_BAR, 1, all[i].name, all[i].fn);
	draw_definition(d, r, y, now, busy);
}

static void draw_status(Doc *d)
{
	float right = vw - EDGE - (app.bar == BAR_RIGHT ? a_tool * (BAR_H + 14 * u) : 0);
	/* these are by the bar, or where it would be */
	float top = app.bar == BAR_TOP ? EDGE + MAX(a_tool, a_search) * (BAR_H + 6 * u)
		: vh - EDGE - 30 * u - (app.bar == BAR_BOTTOM ? a_tool * (BAR_H + 6 * u) : 0);
	char s[128];
	/* While the toolbar is away, a capsule says where we are. */
	float a = a_pill * (1 - a_tool);
	if (a > .01f) {
		int page = view_page(d);
		if (d->spread && d->rows[d->pages[page].row + 1] - page == 2) SDL_snprintf(s, sizeof s, "%d\xe2\x80\x93%d / %d", page + 1, page + 2, d->npages);
		else SDL_snprintf(s, sizeof s, "%d / %d", page + 1, d->npages);
		right = chip(right, top, s, FONT_REGULAR, GLASS_BAR, a, NULL, NULL);
	}
	if ((d->hits_total || d->searching) && app.mode != MODE_SEARCH && a_pill > .01f) {
		hit_label(d, s, sizeof s);
		right = chip(right, top, s, FONT_REGULAR, GLASS_BAR, a_pill, NULL, NULL);
	}
	if (app.mode == MODE_VISUAL) right = chip(right, top, d->sel_lines ? "SELECT LINES  \xc3\x97" : "SELECT  \xc3\x97", FONT_BOLD, GLASS_ACCENT, 1, "end-mode", act_cancel);
	if (app.mode == MODE_HINTS) right = chip(right, top, "FOLLOW  \xc3\x97", FONT_BOLD, GLASS_ACCENT, 1, "end-mode", act_cancel);
	if (app.pending[0] || app.count) {
		if (app.count) SDL_snprintf(s, sizeof s, "%d%s", app.count, app.pending); else SDL_strlcpy(s, app.pending, sizeof s);
		chip(right, top, s, FONT_BOLD, GLASS_BAR, 1, NULL, NULL);
	}
}

static void draw_search(Doc *d)
{
	if (a_search < .01f) return;
	float a = a_search, w = MIN(520 * u, vw - 2 * EDGE), h = BAR_H, size = 14 * u;
	float x = floorf((vw - w) / 2), y = floorf(EDGE - (1 - a) * 12 * u), base = floorf(y + h / 2 + size * .36f);
	char s[64];
	Rect r = {x, y, x + w, y + h};
	w_glass(r, h / 2, a, GLASS_BAR);
	if (a > .5f) w_block(r);
	float live = app.mode == MODE_SEARCH ? a : 0, by = y + (h - BTN) / 2, bx = x + w - 4 * u - BTN;
	w_button("search-close", (Rect){bx, by, bx + BTN, by + BTN}, ICON_CLOSE, NULL, false, live, act_search_close, 0);
	bx -= BTN;
	w_button("search-next", (Rect){bx, by, bx + BTN, by + BTN}, ICON_DOWN, NULL, false, live, act_search_step, 1);
	bx -= BTN;
	w_button("search-previous", (Rect){bx, by, bx + BTN, by + BTN}, ICON_UP, NULL, false, live, act_search_step, -1);
	hit_label(d, s, sizeof s);
	float cw = search_field.len ? gfx_text_width(FONT_REGULAR, 12 * u, s) : 0;
	bool none = !d->hits_total && !d->searching && *app.query && search_field.len;
	if (search_field.len) gfx_text(FONT_REGULAR, 12 * u, bx - 8 * u - cw, base, with_alpha(none ? theme.accent : theme.dim, a), s);
	float fx = gfx_text(FONT_BOLD, size, x + 20 * u, base, with_alpha(theme.accent, a), app.search_back ? "?" : "/") + 7 * u;
	draw_field(&search_field, fx, base, bx - 16 * u - cw - fx, size, false, a, app.search_back ? "Search backwards" : "Search");
}

/* Glass buttons side by side under a message. */
static void offer(float y, const char *first, const char *first_cmd, Action first_fn, const char *second, const char *second_cmd)
{
	float w = 150 * u, gap = 12 * u, h = 40 * u, x = floorf(vw / 2.f - (second ? w + gap / 2 : w / 2));
	Rect a = {x, y, x + w, y + h};
	w_glass(a, h / 2, 1, GLASS_BAR);
	if (first_fn) w_button("primary", a, -1, first, false, 1, first_fn, 0);
	else command_button("primary", a, -1, first, false, 1, first_cmd);
	if (!second) return;
	Rect b = {x + w + gap, y, x + 2 * w + gap, y + h};
	w_glass(b, h / 2, 1, GLASS_BAR);
	command_button("secondary", b, -1, second, false, 1, second_cmd);
}

static void draw_message(const Doc *d, double now, bool *busy)
{
	static const Doc *who; static double since;
	float mid = floorf(vh * .45f);
	char s[600];
	if (!d) {
		if (app.mode == MODE_FINDER) return;
		/* something for the glass to bend */
		gfx_shadow((Rect){vw * .28f, mid - 40 * u, vw * .46f, mid + 90 * u}, 60 * u, 90 * u, with_alpha(theme.accent, .45f));
		gfx_shadow((Rect){vw * .54f, mid + 20 * u, vw * .72f, mid + 120 * u}, 50 * u, 90 * u, 0x4a7dff55);
		gfx_backdrop(14 * u, 3);
		gfx_logo(vw / 2.f, mid - 80 * u, 72 * u, 1);
		centered("pagemoth", FONT_BOLD, 30 * u, mid, theme.text);
		offer(mid + 34 * u, "Open a file", "open", NULL, "All keys", "help");
		Rect t = {floorf(vw / 2.f - 75 * u), mid + 84 * u, floorf(vw / 2.f + 75 * u), mid + 120 * u};
		w_glass(t, 18 * u, 1, GLASS_BAR);
		command_button("tour-start", t, -1, "Take the tour", false, 1, "tutorial");
		return;
	}
	if (d->state == DOC_OPENING) {
		if (who != d) { who = d; since = now; }
		if (now - since < .18) return; /* fast files should not flash a message */
		SDL_snprintf(s, sizeof s, "Opening %s", path_base(d->path));
		centered(s, FONT_REGULAR, 14 * u, mid, theme.dim);
		float w = 120 * u, x = (vw - w) / 2, t = (float)fmod(now - since, 1.2) / 1.2f, k = .5f - .5f * cosf(t * 6.2831853f);
		gfx_rect((Rect){x, mid + 18 * u, x + w, mid + 20 * u}, u, with_alpha(theme.text, .1f));
		gfx_rect((Rect){x + (w - 36 * u) * k, mid + 18 * u, x + (w - 36 * u) * k + 36 * u, mid + 20 * u}, u, theme.accent);
		*busy = true;
		return;
	}
	if (app.mode == MODE_FINDER) return;
	gfx_backdrop(14 * u, 3);
	if (d->state == DOC_FAILED) {
		SDL_snprintf(s, sizeof s, "Could not open %s", path_base(d->path));
		centered(s, FONT_BOLD, 16 * u, mid, theme.text);
		SDL_snprintf(s, sizeof s, "It may be damaged, or not a document at all (%s)", d->error);
		centered(s, FONT_REGULAR, 13 * u, mid + 26 * u, theme.dim);
		offer(mid + 48 * u, "Close tab", "close-tab", NULL, "Open another", "open");
	}
	if (d->state == DOC_LOCKED) {
		SDL_snprintf(s, sizeof s, "%s is protected by a password", path_base(d->path));
		centered(s, FONT_BOLD, 16 * u, mid, theme.text);
		offer(mid + 26 * u, "Enter password", NULL, act_password, "Close tab", "close-tab");
	}
}

static void draw_caret(Doc *d)
{
	if (app.mode != MODE_VISUAL || !d->has_sel) return;
	const PageText *t = d->pages[d->sel_b.page].text;
	if (!t || d->sel_b.ch >= t->n) return;
	Rect r = view_to_px(d, d->sel_b.page, char_rect(t, d->sel_b.ch));
	gfx_border(rect_grow(r, 1.5f * u), 2.5f * u, MAX(1.5f, 1.7f * u), theme.accent);
}

static bool toolbar_wanted(void)
{
	const Doc *d = cur_doc();
	if (app.mode == MODE_FINDER || app.mode == MODE_HELP) return false;
	if (pages_peeking() || app.mode == MODE_TOOLBAR) return true;
	if (app.mode == MODE_SEARCH && app.bar == BAR_TOP) return false; /* search takes its place */
	if (!d || !d->placed) return true; /* nothing to read: nothing to get in the way of */
	if (ui_menu_open()) return true;
	/* reaching for its edge of the window brings it back */
	float depth = (a_tool > .2f ? 68 : 48) * u;
	float from = app.bar == BAR_TOP ? app.mouse_y : app.bar == BAR_LEFT ? app.mouse_x
		: app.bar == BAR_RIGHT ? vw - app.mouse_x : vh - app.mouse_y;
	bool reaching = app.mouse_in && from < depth && !(app.bar == BAR_RIGHT && from < 14 * u);
	/* a finger has no F9: a tap still brings up a hidden toolbar */
	/* and with no title bar the window buttons stay within a mouse's reach */
	if (cfg.toolbar == TOOLBAR_NEVER) return (app.touch_input && app.now < app.bar_until) || (!cfg.titlebar && !app.fullscreen && reaching);
	return cfg.toolbar == TOOLBAR_ALWAYS || app.now < app.bar_until || reaching;
}

bool ui_step(double dt)
{
	double now = app.now;
	u = dpi;
	bool m = false;
	if (app.mode != MODE_NORMAL && app.mode != MODE_VISUAL && ui_menu_open()) ui_menu_close();
	if (app.mode != MODE_TOOLBAR) drag.on = false;
	bool zooming = (zoom.over && app.mouse_in) || now < app.zoom_until;
	m |= ease(&zoom.open, zooming && app.mode == MODE_NORMAL && a_tool > .5f ? 1 : 0, dt, 24, .02f);
	if (zoom.open > .9f) app_tour_saw("@zoom");
	if (ui_menu_open()) app_tour_saw("@menu");
	if (peek.arm && now >= peek.arm) {
		peek.arm = peek.leave = 0;
		if (app.mouse_in && rect_has(peek.chip, app.mouse_x, app.mouse_y)) app_peek_pages(true);
	}
	if (pages_peeking() && !app.mouse_in && !peek.leave) peek.leave = now + .3;
	if (!pages_peeking()) peek.leave = 0;
	else if (peek.leave && now >= peek.leave) { peek.leave = 0; app_peek_pages(false); m = true; }
	m |= peek.arm != 0 || peek.leave != 0;
	if (menu.until && (now >= menu.until || menu.pinned)) { if (!menu.pinned) menu.hover = false; menu.until = 0; m = true; }
	m |= menu.until != 0; /* the grace period is running */
	m |= ease(&a_tool, toolbar_wanted() ? 1 : 0, dt, 16, .01f);
	m |= ease(&a_menu, ui_menu_open() ? 1 : 0, dt, 22, .01f);
	if (a_tool < .5f) tab_hot = -1;
	for (int i = 0; i < MAX_TABS; i++) m |= ease(&tab_grow[i], i == tab_hot ? 1 : 0, dt, 22, .01f);
	m |= ease(&a_pill, now < app.pill_until ? 1 : 0, dt, 14, .01f);
	m |= ease(&a_bar, now < app.pill_until || app.drag_scrollbar ? 1 : 0, dt, 14, .01f);
	m |= ease(&a_toast, now < app.toast_until ? 1 : 0, dt, 16, .01f);
	m |= ease(&a_link, app.hover_uri[0] ? 1 : 0, dt, 18, .01f);
	m |= ease(&a_find, app.mode == MODE_FINDER ? 1 : 0, dt, 24, .01f);
	m |= ease(&a_help, app.mode == MODE_HELP ? 1 : 0, dt, 22, .01f);
	m |= ease(&a_pages, app.mode == MODE_PAGES ? 1 : 0, dt, 22, .01f);
	m |= pages_step(dt);
	m |= ease(&a_search, app.mode == MODE_SEARCH ? 1 : 0, dt, 24, .01f);
	m |= ease(&help_y, help_to, dt, 18, .5f);
	if (app.mode == MODE_FINDER) {
		if (fd.stale > 0 && now - fd.stale > .12) { remember_selection(); filter(true); }
		int n = rows_visible();
		float to = fd.sel * ROW, view = n * ROW, max = MAX(0, fd.nshown * ROW - view);
		if (sel_y < 0) { sel_y = to; scroll_y = scroll_to = CLAMP(to - view / 2, 0, max); m = true; }
		if (a_find < .3f && fabsf(scroll_to - scroll_y) > ROW) scroll_to = scroll_y;
		if (n) scroll_to = CLAMP(scroll_to, MAX(0, to - view + ROW), MAX(0, MIN(to, max))); /* the selection stays in view */
		else scroll_to = 0;
		m |= ease(&sel_y, to, dt, 32, .5f);
		m |= ease(&scroll_y, scroll_to, dt, 28, .5f);
	}
	return m;
}

static void act_tour(int to) { app_tour_step(to); }

/* The tour's card, at the top where it is read; returns how far down it ends. */
static float draw_tour(float top, const Doc *d)
{
	if (!app.tour || (app.mode != MODE_NORMAL && app.mode != MODE_VISUAL && app.mode != MODE_HINTS)) return top;
	int at = app.tour - 1;
	bool waiting = !d || !d->placed;
	const char *title = waiting ? "Open a document" : tour[at].title;
	const char *text = waiting ? "The tour needs something to read: press o and choose a file."
		: app_tour_there(at) ? tour[at].text : tour[at].without;
	float size = 13 * u, w = MIN(440 * u, vw - 2 * EDGE), x = floorf((vw - w) / 2), inner = w - 32 * u;
	/* as many letters to a line as fit, broken between words */
	size_t fit = (size_t)MAX(16.f, inner / (gfx_text_width(FONT_REGULAR, size, "abcdefghijklmnopqrstuvwxyz ") / 27));
	const char *lines[8], *p = text;
	size_t len[8], l;
	int n = 0;
	for (const char *s; n < COUNT(lines) && (s = next_line(&p, fit, &l)); n++) { lines[n] = s; len[n] = l; }
	float h = 40 * u + n * 18 * u + 44 * u, y = floorf(top);
	Rect b = {x, y, x + w, y + h};
	w_glass(b, 20 * u, 1, GLASS_SHEET);
	w_block(b);
	char s[160];
	gfx_text(FONT_BOLD, 15 * u, x + 16 * u, floorf(y + 27 * u), theme.text, title);
	SDL_snprintf(s, sizeof s, "%d of %d", app.tour, ntour);
	gfx_text(FONT_REGULAR, 11 * u, floorf(b.x1 - 16 * u - gfx_text_width(FONT_REGULAR, 11 * u, s)), floorf(y + 26 * u), theme.dim, s);
	for (int i = 0; i < n; i++) {
		SDL_snprintf(s, sizeof s, "%.*s", (int)len[i], lines[i]);
		gfx_text(FONT_REGULAR, size, x + 16 * u, floorf(y + 52 * u + i * 18 * u), theme.text, s);
	}
	float by = b.y1 - 38 * u, bw = 92 * u;
	w_button("tour-end", (Rect){x + 8 * u, by, x + 8 * u + bw, by + 30 * u}, -1, "End tour", false, 1, act_tour, 0);
	if (app.tour > 1) w_button("tour-back", (Rect){b.x1 - 8 * u - 2 * bw, by, b.x1 - 8 * u - bw, by + 30 * u}, -1, "Back", false, 1, act_tour, app.tour - 1);
	w_button("tour-next", (Rect){b.x1 - 8 * u - bw, by, b.x1 - 8 * u, by + 30 * u}, -1, app.tour == ntour ? "Done" : "Skip", false, 1, act_tour, app.tour + 1);
	return b.y1;
}

/* Presenting: the page, what was just said, and a way out while the mouse is
 * moving. */
static void draw_present(double now, bool *busy)
{
	(void)busy;
	gfx_backdrop(14 * u, 2);
	if (now < app.bar_until) {
		Rect r = {vw - EDGE - BTN, EDGE, vw - EDGE, EDGE + BTN};
		w_glass(r, BTN / 2, 1, GLASS_BAR);
		w_button("present-end", r, ICON_CLOSE, NULL, false, 1, act_end_present, 0);
	}
	if (a_toast > .01f) {
		float size = 13 * u, w = gfx_text_width(FONT_REGULAR, size, app.toast), h = 34 * u, x = floorf((vw - w) / 2), y = vh - h - EDGE;
		w_glass((Rect){x - 16 * u, y, x + w + 16 * u, y + h}, h / 2, a_toast, GLASS_BAR);
		gfx_text(FONT_REGULAR, size, x, floorf(y + h / 2 + size * .36f), with_alpha(theme.text, a_toast), app.toast);
	}
}

void ui_draw(double now, bool *busy)
{
	u = dpi;
	Doc *d = cur_doc();
	bool live = d && d->placed;
	w_begin();
	if (app.present && live) { draw_present(now, busy); return; }
	if (!live) draw_message(d, now, busy);
	if (live) draw_caret(d);
	/* What is under the glass, blurred once for all of the small pieces. */
	gfx_backdrop(14 * u, 2);
	/* What is read at the top moves down when the bar or the search is there. */
	float below = EDGE + MAX(app.bar == BAR_TOP ? a_tool * (BAR_H + 6 * u) : 0, a_search * (BAR_H + 6 * u));
	/* The tour's card is under the chips and buttons that come and go: they are
	 * what is being done, and must not be covered. */
	float tour_end = draw_tour(below, d) + (app.tour ? 4 * u : 0);
	if (live) {
		draw_hints(d);
		draw_scrollbar(d);
		draw_status(d);
		draw_copy(d, now, busy);
		draw_search(d);
		if (now < app.flash_until && d == app.flash_doc && app.flash_page < d->npages) {
			gfx_rect(rect_grow(view_to_px(d, app.flash_page, app.flash), 3 * u), 4 * u, with_alpha(theme.accent, .3f));
		}
	}
	dancing = 0;
	if (a_tool > .01f) draw_bar(d, a_tool); else ntab_rects = 0;
	below = tour_end; /* what else is read up there moves down */
	if (a_link > .01f && app.hover_uri[0]) {
		float size = 12 * u, w = MIN(gfx_text_width(FONT_REGULAR, size, app.hover_uri), vw * .6f), h = 30 * u;
		Rect r = {EDGE, floorf(below), EDGE + w + 26 * u, floorf(below) + h};
		w_glass(r, h / 2, a_link, GLASS_BAR);
		gfx_text_fit(FONT_REGULAR, size, r.x0 + 13 * u, floorf(r.y0 + h / 2 + size * .36f), w + u, false, with_alpha(theme.text, a_link), app.hover_uri);
	}
	if (a_toast > .01f) {
		float size = 13 * u, w = MIN(gfx_text_width(FONT_REGULAR, size, app.toast), vw - 60 * u), h = 34 * u;
		float x = floorf((vw - w) / 2), y = floorf(below + 8 * u - (1 - a_toast) * 8 * u);
		w_glass((Rect){x - 16 * u, y, x + w + 16 * u, y + h}, h / 2, a_toast, GLASS_BAR);
		gfx_text_fit(FONT_REGULAR, size, x, floorf(y + h / 2 + size * .36f), w + u, false, with_alpha(theme.text, a_toast), app.toast);
	}
	if (a_menu > .01f || app.mode == MODE_TOOLBAR) {
		gfx_backdrop(20 * u, 3);
		draw_menu(d);
	} else menu.panel = zoom.slot[1] = (Rect){0};
	if (app.mode == MODE_TOOLBAR) {
		gfx_backdrop(20 * u, 3);
		draw_edit(d);
	} else ncells = ntray = 0;
	danced = dancing;
	if (app.mode == MODE_TOOLBAR && drag.on && drag.moved) {
		Rect r = {app.mouse_x - BTN / 2, app.mouse_y - BTN / 2, app.mouse_x + BTN / 2, app.mouse_y + BTN / 2};
		w_glass(r, BTN / 2, 1, GLASS_BAR);
		tool_face(drag.tool, r, d, 1);
	}
	if (app.mode == MODE_PAGES && a_pages > .01f) {
		gfx_backdrop(20 * u, 3);
		if (!pages_peeking()) w_layer(); /* beside a peek the bar still works */
		pages_draw(a_pages, busy);
	}
	if (a_find > .01f || a_help > .01f) {
		gfx_backdrop(20 * u, 3); /* a sheet also blurs the glass under it */
		w_layer();
		draw_find();
		draw_help();
	}
	cheer_draw(now, busy); /* over everything, and nothing to press */
}

void ui_quit(void)
{
	items_clear(); free(fd.items); free(fd.shown);
	asked_clear();
	free(known);
	hints_clear(); free(hints);
	for (int i = 0; i < ndisk; i++) free(disk[i]);
	free(disk);
}
