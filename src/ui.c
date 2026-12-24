/* Everything drawn over the page, all of it anchored to the top and made of the
 * same glass. Nothing here is permanent: each element fades in when it has
 * something to say and gets out of the way again. */
#include "pagemoth.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

Theme theme;
static float u; /* one interface unit in pixels */

static Color mix_color(Color a, Color b, float t)
{
	Color r = 0;
	for (int s = 0; s < 32; s += 8) r |= (Color)(lerpf((float)(a >> s & 255), (float)(b >> s & 255), t) + .5f) << s;
	return r;
}

void ui_theme(float t)
{
	static const Theme light = {0xd9d9ddff, 0xfcfcfdff, 0x0000001c, 0x1c1c20ff, 0x6a6a73ff, 0xa3a3abff, 0, 0xffd3c8ff};
	static const Theme dark = {0x0f1012ff, 0x25262aff, 0xffffff1a, 0xebe9e4ff, 0xa0a0a6ff, 0x6c6d74ff, 0, 0x7a3524ff};
	const Color *a = (const Color *)&light, *b = (const Color *)&dark;
	Color *o = (Color *)&theme;
	for (size_t i = 0; i < sizeof theme / sizeof(Color); i++) o[i] = mix_color(a[i], b[i], t);
	theme.accent = cfg.accent;
}

/* ---- eased values ---- */

static float a_pill, a_tabs, a_toast, a_find, a_help, a_search, a_link, a_bar, a_tool, sel_y, scroll_y, scroll_to, help_y, help_to;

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
static void act_search_step(int dir) { app_search_step(dir); }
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
#define TABS_H (34 * u)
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

void ui_find(int kind)
{
	fd.kind = kind;
	fd.in_dir = false;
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
		return true;
	}
	if (field_key(&fd.in, k)) changed();
	return true;
}

void ui_find_text(const char *s) { if (field_text(&fd.in, s)) changed(); }

static Rect find_box(void)
{
	float w = MIN(700 * u, vw - 24 * u), h = HEAD + (fd.kind == FIND_PASSWORD ? 0 : rows_visible() * ROW + (rows_visible() ? 8 * u : 0));
	float x = floorf((vw - w) / 2), y = floorf(EDGE);
	return (Rect){x, y, x + w, y + h};
}

bool ui_find_mouse(float x, float y, bool click, float wheel)
{
	static float lx = -1, ly = -1;
	Rect b = find_box();
	if (wheel != 0) { fd.sel = CLAMP(fd.sel - (int)(wheel > 0 ? ceilf(wheel) : floorf(wheel)), 0, MAX(0, fd.nshown - 1)); app.dirty = true; return true; }
	bool moved = x != lx || y != ly;
	lx = x; ly = y;
	if (!rect_has(b, x, y)) { if (click) ui_find_close(); return false; }
	int row = (int)floorf((y - b.y0 - HEAD + scroll_y) / ROW);
	if (y < b.y0 + HEAD || row < 0 || row >= fd.nshown) return true;
	if (moved || click) { fd.sel = row; app.dirty = true; }
	if (click) accept();
	return true;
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
	char count[64] = "";
	if (fd.kind != FIND_PASSWORD) SDL_snprintf(count, sizeof count, "%d%s", fd.nfound, fd.kind == FIND_FILES && !disk_done && !fd.in_dir ? " \xe2\x80\xa6" : "");
	float cw = gfx_text_width(FONT_REGULAR, 12 * u, count);
	gfx_text(FONT_REGULAR, 12 * u, right - cw, base, with_alpha(theme.faint, a), count);
	draw_field(&fd.in, b.x0 + 20 * u, base, right - cw - 12 * u - b.x0 - 20 * u, size, fd.kind == FIND_PASSWORD, a, hints[fd.kind]);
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
	if (fd.nshown > n) { /* how far down the list we are */
		float track = n * ROW, h = MAX(track * n / fd.nshown, 16 * u), y = top + (track - h) * scroll_y / ((fd.nshown - n) * ROW);
		gfx_rect((Rect){b.x1 - 6 * u, y, b.x1 - 3.5f * u, y + h}, 2 * u, with_alpha(theme.faint, .6f * a));
	}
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
		if (!p->nlinks) continue;
		for (int j = 0; j < p->nlinks && nhints < k * k; j++) {
			Rect r = view_to_px(d, i, p->links[j].r);
			r.y0 += off; r.y1 += off;
			if (r.y1 < 4 * u || r.y0 > vh - 4 * u || r.x1 < 0 || r.x0 > vw) continue;
			bool dup = false; /* one link broken over lines is still one link */
			for (int q = MAX(0, nhints - 2); q < nhints; q++) {
				const Link *o = &hints[q].link, *l = &p->links[j];
				dup |= o->page == l->page && fabsf(o->y - l->y) < 1 && fabsf(hints[q].r.y0 - r.y0) < 30 * u && (o->page >= 0 ? o->x == l->x : !strcmp(o->uri, l->uri));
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
void ui_help_reset(void) { help_y = help_to = 0; }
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

static void draw_help(void)
{
	if (a_help < .01f) return;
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

/* ---- the toolbar ---- */

float ui_inset(void)
{
	return cfg.toolbar == TOOLBAR_NEVER || app.fullscreen ? 0 : 62 * dpi;
}

enum { B_OPEN, B_CONTENTS, B_BACK, B_PREV, B_PAGE, B_NEXT, B_ZOOM_OUT, B_ZOOM, B_ZOOM_IN, B_FIT, B_SEARCH, B_THEME, B_FULLSCREEN, B_MORE, B_COUNT };

static void draw_toolbar(Doc *d, float y, float a)
{
	/* Higher ranks are dropped first when the window is narrow. */
	static const struct { int icon; const char *name, *command; int rank, group; } items[B_COUNT] = {
		{ICON_OPEN, "open", "open", 1, 0}, {ICON_CONTENTS, "contents", "contents", 4, 0}, {ICON_BACK, "back", "back", 5, 0},
		{ICON_PREV, "previous-page", "previous-page", 2, 1}, {-1, "page", "commands", 1, 1}, {ICON_NEXT, "next-page", "next-page", 2, 1},
		{ICON_MINUS, "zoom-out", "zoom-out", 3, 2}, {-1, "zoom", "zoom-reset", 6, 2}, {ICON_PLUS, "zoom-in", "zoom-in", 3, 2},
		{ICON_FIT, "fit", "fit-width", 5, 2},
		{ICON_SEARCH, "search", "search", 1, 3}, {ICON_THEME, "theme", "invert", 6, 3}, {ICON_FULLSCREEN, "fullscreen", "fullscreen", 6, 3},
		{ICON_MORE, "more", "commands", 1, 3}};
	char page[48], zoom[16];
	int at = view_page(d);
	SDL_snprintf(page, sizeof page, "%d / %d", at + 1, d->npages);
	SDL_snprintf(zoom, sizeof zoom, "%d%%", (int)(d->ts / view_zoom100() * 100 + .5));
	float width[B_COUNT];
	bool show[B_COUNT];
	for (int i = 0; i < B_COUNT; i++) { width[i] = BTN; show[i] = true; }
	width[B_PAGE] = gfx_text_width(FONT_BOLD, 13 * u, page) + 22 * u;
	width[B_ZOOM] = 56 * u;
	show[B_CONTENTS] = d->ntoc > 0;
	show[B_BACK] = d->ijump > 0;
	float gap = 8 * u, pad = 4 * u, total;
	for (int rank = 6;; rank--) {
		int group = -1;
		total = 0;
		for (int i = 0; i < B_COUNT; i++) if (show[i]) {
			if (items[i].group != group) { total += pad * 2 + (group >= 0 ? gap : 0); group = items[i].group; }
			total += width[i];
		}
		if (total <= vw - 2 * EDGE || rank < 2) break;
		for (int i = 0; i < B_COUNT; i++) if (items[i].rank == rank) show[i] = false;
	}
	float x = floorf((vw - total) / 2);
	/* One capsule of glass for each group, then the buttons in it. */
	float gx = x;
	for (int group = 0; group < 4; group++) {
		float w = 0;
		for (int i = 0; i < B_COUNT; i++) if (show[i] && items[i].group == group) w += width[i];
		if (w == 0) continue;
		Rect r = {floorf(gx), y, floorf(gx + w + pad * 2), y + BAR_H};
		w_glass(r, BAR_H / 2, a, GLASS_BAR);
		if (a > .5f) w_block(r);
		gx += w + pad * 2 + gap;
	}
	int group = -1;
	for (int i = 0; i < B_COUNT; i++) {
		if (!show[i]) continue;
		if (items[i].group != group) { x += group >= 0 ? pad * 2 + gap : pad; group = items[i].group; }
		Rect r = {floorf(x), y + (BAR_H - BTN) / 2, floorf(x + width[i]), y + (BAR_H + BTN) / 2};
		if (i == B_PAGE) command_button(items[i].name, r, -1, page, false, a, items[i].command);
		else if (i == B_ZOOM) command_button(items[i].name, r, -1, zoom, false, a, items[i].command);
		else if (i == B_FIT) w_button(items[i].name, r, items[i].icon, NULL, false, a, act_fit, 0);
		else command_button(items[i].name, r, items[i].icon, NULL, i == B_FULLSCREEN && app.fullscreen, a, items[i].command);
		x += width[i];
	}
}

/* ---- tabs ---- */

static Rect tab_rects[64]; static int ntab_rects;

int ui_tab_at(float x, float y)
{
	if (a_tabs < .5f) return -1;
	for (int i = 0; i < ntab_rects; i++) if (rect_has(tab_rects[i], x, y)) return i;
	return -1;
}

static void draw_tabs(float y)
{
	ntab_rects = 0;
	if (a_tabs < .01f || app.ndocs < 2) return;
	float size = 12 * u, h = TABS_H - 6 * u, a = a_tabs, total = 6 * u, room = MIN(vw - 2 * EDGE, 1100 * u);
	int n = MIN(app.ndocs, COUNT(tab_rects));
	float each = CLAMP(room / n, 64 * u, 220 * u), w[64];
	for (int i = 0; i < n; i++) { w[i] = MIN(gfx_text_width(FONT_BOLD, size, path_base(app.docs[i]->path)) + 44 * u, each); total += w[i]; }
	float x = floorf((vw - total) / 2);
	if (total > vw - 2 * EDGE) { /* more tabs than fit: keep the current one in view */
		float cur = 0;
		for (int i = 0; i < app.cur && i < n; i++) cur += w[i];
		x = floorf(CLAMP(vw / 2.f - cur, vw - total - EDGE, EDGE));
	}
	Rect back = {x, y, x + total, y + TABS_H};
	w_glass(back, TABS_H / 2, a, GLASS_BAR);
	if (a > .5f) w_block(back);
	x += 3 * u; y += 3 * u;
	for (int i = 0; i < n; i++) {
		Rect r = {x, y, x + w[i], y + h};
		bool cur = i == app.cur, hot = app.mouse_in && rect_has(r, app.mouse_x, app.mouse_y);
		char name[24];
		SDL_snprintf(name, sizeof name, "tab-%d", i + 1);
		w_button(name, r, -1, NULL, cur, a, act_tab, i);
		gfx_text_fit(cur ? FONT_BOLD : FONT_REGULAR, size, x + 12 * u, floorf(y + h / 2 + size * .36f), w[i] - 40 * u, false,
			with_alpha(cur ? theme.text : theme.dim, a), path_base(app.docs[i]->path));
		if (cur || hot) {
			SDL_snprintf(name, sizeof name, "close-tab-%d", i + 1);
			Rect c = {r.x1 - h, r.y0, r.x1, r.y1};
			w_button(name, rect_grow(c, -4 * u), -1, NULL, false, a, act_close_tab, i);
			w_icon(ICON_CLOSE, (c.x0 + c.x1) / 2, (c.y0 + c.y1) / 2, 13 * u, with_alpha(theme.dim, a));
		}
		tab_rects[ntab_rects++] = r;
		x += w[i];
	}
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

static void draw_status(Doc *d, float top)
{
	float right = vw - EDGE;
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
	if (d->has_sel && (app.mode == MODE_NORMAL || app.mode == MODE_VISUAL))
		right = chip(right, top, "Copy", FONT_BOLD, GLASS_BAR, 1, "copy", act_copy);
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

static void centered(const char *s, int font, float size, float y, Color c)
{
	float w = gfx_text_width(font, size, s);
	if (w > vw - 24 * u) gfx_text_fit(font, size, 12 * u, y, vw - 24 * u, false, c, s);
	else gfx_text(font, size, floorf((vw - w) / 2), y, c, s);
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
		centered("pagemoth", FONT_BOLD, 30 * u, mid, theme.text);
		offer(mid + 34 * u, "Open a file", "open", NULL, "All keys", "help");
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
	if (!d || !d->placed) return false;
	if (app.mode == MODE_SEARCH || app.mode == MODE_FINDER || app.mode == MODE_HELP) return false;
	/* reaching for the top of the window brings it back */
	bool reaching = app.mouse_in && app.mouse_y < (a_tool > .2f ? (app.ndocs > 1 ? 104 : 64) : 48) * u;
	/* a finger has no F9: a tap still brings up a hidden toolbar */
	if (cfg.toolbar == TOOLBAR_NEVER) return app.touch_input && app.now < app.bar_until;
	return cfg.toolbar == TOOLBAR_ALWAYS || app.now < app.bar_until || reaching;
}

bool ui_step(double dt)
{
	double now = app.now;
	u = dpi;
	bool m = false;
	bool tool = toolbar_wanted();
	m |= ease(&a_tool, tool ? 1 : 0, dt, 16, .01f);
	m |= ease(&a_pill, now < app.pill_until ? 1 : 0, dt, 14, .01f);
	m |= ease(&a_bar, now < app.pill_until || app.drag_scrollbar ? 1 : 0, dt, 14, .01f);
	m |= ease(&a_tabs, app.ndocs > 1 && app.mode != MODE_SEARCH && (now < app.tabs_until || tool || (cur_doc() && !cur_doc()->placed)) ? 1 : 0, dt, 16, .01f);
	m |= ease(&a_toast, now < app.toast_until ? 1 : 0, dt, 16, .01f);
	m |= ease(&a_link, app.hover_uri[0] ? 1 : 0, dt, 18, .01f);
	m |= ease(&a_find, app.mode == MODE_FINDER ? 1 : 0, dt, 24, .01f);
	m |= ease(&a_help, app.mode == MODE_HELP ? 1 : 0, dt, 22, .01f);
	m |= ease(&a_search, app.mode == MODE_SEARCH ? 1 : 0, dt, 24, .01f);
	m |= ease(&help_y, help_to, dt, 18, .5f);
	if (app.mode == MODE_FINDER) {
		if (fd.stale > 0 && now - fd.stale > .12) { remember_selection(); filter(true); }
		int n = rows_visible();
		float to = fd.sel * ROW, view = n * ROW, max = MAX(0, fd.nshown * ROW - view);
		if (sel_y < 0) { sel_y = to; scroll_y = scroll_to = CLAMP(to - view / 2, 0, max); m = true; }
		scroll_to = CLAMP(scroll_to, to - view + ROW, to);
		scroll_to = CLAMP(scroll_to, 0, max);
		if (a_find < .3f && fabsf(scroll_to - scroll_y) > ROW) scroll_to = scroll_y;
		scroll_to = CLAMP(scroll_to, MAX(0, to - view + ROW), MAX(0, MIN(to, max)));
		m |= ease(&sel_y, to, dt, 32, .5f);
		m |= ease(&scroll_y, scroll_to, dt, 28, .5f);
	}
	return m;
}

void ui_draw(double now, bool *busy)
{
	u = dpi;
	Doc *d = cur_doc();
	bool live = d && d->placed;
	w_begin();
	if (!live) draw_message(d, now, busy);
	if (live) draw_caret(d);
	/* What is under the glass, blurred once for all of the small pieces. */
	gfx_backdrop(14 * u, 2);
	/* Each row below the edge of the window moves down as the one above arrives. */
	float tabs_y = EDGE + a_tool * (BAR_H + 6 * u);
	float below = EDGE + MAX(a_tool * (BAR_H + 6 * u), a_search * (BAR_H + 6 * u)) + a_tabs * (TABS_H + 6 * u);
	if (live) {
		draw_hints(d);
		draw_scrollbar(d);
		draw_status(d, below);
		if (a_tool > .01f) draw_toolbar(d, floorf(EDGE - (1 - a_tool) * 12 * u), a_tool);
		draw_search(d);
	}
	draw_tabs(floorf(tabs_y));
	if (a_link > .01f && app.hover_uri[0]) {
		float size = 12 * u, w = MIN(gfx_text_width(FONT_REGULAR, size, app.hover_uri), vw * .6f), h = 30 * u;
		Rect r = {EDGE, floorf(below), EDGE + w + 26 * u, floorf(below) + h};
		w_glass(r, h / 2, a_link, GLASS_BAR);
		gfx_text_fit(FONT_REGULAR, size, r.x0 + 13 * u, floorf(r.y0 + h / 2 + size * .36f), w + u, false, with_alpha(theme.text, a_link), app.hover_uri);
	}
	if (a_toast > .01f) {
		float size = 13 * u, w = MIN(gfx_text_width(FONT_REGULAR, size, app.toast), vw - 60 * u), h = 34 * u;
		float x = floorf((vw - w) / 2), y = floorf(below + 38 * u - (1 - a_toast) * 8 * u);
		w_glass((Rect){x - 16 * u, y, x + w + 16 * u, y + h}, h / 2, a_toast, GLASS_BAR);
		gfx_text_fit(FONT_REGULAR, size, x, floorf(y + h / 2 + size * .36f), w + u, false, with_alpha(theme.text, a_toast), app.toast);
	}
	if (a_find > .01f || a_help > .01f) {
		gfx_backdrop(20 * u, 3); /* a sheet also blurs the glass under it */
		w_layer();
		draw_find();
		draw_help();
	}
}

void ui_quit(void)
{
	items_clear(); free(fd.items); free(fd.shown);
	free(known);
	hints_clear(); free(hints);
	for (int i = 0; i < ndisk; i++) free(disk[i]);
	free(disk);
}
