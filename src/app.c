/* Commands, key bindings, mouse input and tabs. */
#include "pagemoth.h"
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

App app;
Field search_field;
Binding *binds; int nbinds;
static int cbinds;

/* ---- small helpers ---- */

static void show_bar(double seconds) { app.bar_until = MAX(app.bar_until, app.now + seconds); app.dirty = true; }
static void show_pill(void) { app.pill_until = app.now + 1.4; app.dirty = true; }
static void show_tabs(void) { if (app.ndocs > 1) app.tabs_until = app.now + 1.6; app.dirty = true; }

static Doc *ready(void)
{
	Doc *d = cur_doc();
	return d && d->state == DOC_READY && d->placed ? d : NULL;
}

void app_toast(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	SDL_vsnprintf(app.toast, sizeof app.toast, fmt, ap);
	va_end(ap);
	app.toast_until = app.now + 2.2;
	app.dirty = true;
}

static bool is_dark(void)
{
	int mode = app.theme % THEME_MODES;
	return mode == THEME_AUTO ? app.system_dark : mode == THEME_DARK;
}
bool app_theme_dark(void) { return is_dark(); }

void app_refresh_theme(void)
{
	SDL_SystemTheme t = SDL_GetSystemTheme();
	bool dark = false;
	if (t == SDL_SYSTEM_THEME_UNKNOWN) plat_guess_dark(&dark);
	else dark = t == SDL_SYSTEM_THEME_DARK;
	if (dark != app.system_dark) app.dirty = true;
	app.system_dark = dark;
}

static void take_request(void);
static void show_wanted(void);

static void set_mode(int mode)
{
	if (app.mode == mode) return;
	if (app.mode == MODE_PAGES) pages_forget();
	if (mode != MODE_NORMAL) app_end_present();
	app.mode = mode;
	app.pending[0] = 0; app.count = 0; app.hold.code = 0;
	if (mode == MODE_SEARCH || mode == MODE_FINDER) SDL_StartTextInput(app.win);
	else SDL_StopTextInput(app.win);
	app.dirty = true;
}

static void update_title(void)
{
	Doc *d = cur_doc();
	char t[512];
	if (d) SDL_snprintf(t, sizeof t, "%s - " APP_NAME, path_base(d->path));
	SDL_SetWindowTitle(app.win, d ? t : APP_NAME);
}

/* ---- search ---- */

static void clear_hits(Doc *d)
{
	for (int i = 0; i < d->npages && d->pages; i++) { free(d->pages[i].hits); d->pages[i].hits = NULL; d->pages[i].nhits = 0; }
	d->hits_total = 0; d->searching = false; d->cur_page = -1; d->cur_hit = 0;
	app.dirty = true;
}

static Rect hit_rect(const Page *p, int i)
{
	Rect r = {0};
	if (p->text && p->hits[i].b < p->text->n) sel_rects(p->text, p->hits[i].a, p->hits[i].b, &r, 1);
	return r;
}

static void go_to_hit(Doc *d, int page, int hit)
{
	d->cur_page = page; d->cur_hit = hit;
	doc_need_text(d, page); /* a very large search does not keep every page's */
	view_reveal(d, page, hit_rect(&d->pages[page], hit));
	if (app.mode != MODE_SEARCH) show_pill();
}

static float hit_y(const Doc *d, int page, int hit) /* fraction of the page as shown, like Pos */
{
	float w, h;
	page_size(d, page, &w, &h);
	return (view_to_px(d, page, hit_rect(&d->pages[page], hit)).y0 - view_page_rect(d, page).y0) / (float)d->s / h;
}

/* First hit on this page past the search origin, or any when wrapped. */
static bool jump_on_page(Doc *d, int page, bool any)
{
	const Page *p = &d->pages[page];
	for (int k = 0; k < p->nhits; k++) {
		int i = app.search_back ? p->nhits - 1 - k : k;
		if (!any && page == app.search_from.page) {
			float y = hit_y(d, page, i);
			if (app.search_back ? y >= app.search_from.yfrac : y < app.search_from.yfrac - .002f) continue;
		}
		go_to_hit(d, page, i);
		app.search_jump = false;
		return true;
	}
	return false;
}

/* Only one search runs: a new generation abandons any other tab's half-done one. */
static void next_search_gen(void)
{
	app.search_gen++;
	for (int i = 0; i < app.ndocs; i++) if (app.docs[i]->searching) clear_hits(app.docs[i]);
}

static void stop_search(Doc *d)
{
	next_search_gen();
	search_start(NULL, "", 0, 1, app.search_gen);
	clear_hits(d);
}

void app_search(const char *query)
{
	Doc *d = ready();
	if (!d) return;
	clear_hits(d);
	SDL_strlcpy(app.query, query, sizeof app.query);
	next_search_gen();
	app.search_jump = true;
	if (!*query) { search_start(NULL, "", 0, 1, app.search_gen); return; }
	d->searching = true;
	search_start(d, query, app.search_from.page, app.search_back ? -1 : 1, app.search_gen);
}

void app_search_done(bool keep)
{
	Doc *d = ready();
	set_mode(MODE_NORMAL);
	if (!d) return;
	if (!keep) {
		stop_search(d);
		view_goto(d, app.search_from, false);
	} else {
		show_pill();
		if (*app.query && !d->searching && !d->hits_total) app_toast("No matches for \xe2\x80\x9c%s\xe2\x80\x9d", app.query);
	}
}

static void next_hit(Doc *d, int dir)
{
	if (!d->hits_total) {
		if (*app.query && !d->searching) {
			app.search_from = view_pos(d);
			app_search(app.query); /* another tab, or cleared earlier */
		}
		return;
	}
	int page = d->cur_page, hit = d->cur_hit;
	bool visible = false;
	if (page >= 0) {
		Rect r = view_to_px(d, page, hit_rect(&d->pages[page], hit));
		double off = (d->y - d->ty) * d->s; /* judge by where the view is heading */
		visible = r.y1 + off > 0 && r.y0 + off < vh;
	}
	if (!visible) { /* scrolled away: continue from what is on screen */
		Pos at = view_pos(d);
		page = at.page;
		hit = dir > 0 ? -1 : d->pages[page].nhits;
		const Page *p = &d->pages[page];
		for (int i = 0; i < p->nhits; i++) {
			if (dir > 0 && hit_y(d, page, i) < at.yfrac) hit = i;
			if (dir < 0 && hit_y(d, page, i) >= at.yfrac) { hit = i; break; }
		}
	}
	hit += dir;
	for (int i = 0; i <= d->npages; i++) {
		if (hit >= 0 && hit < d->pages[page].nhits) {
			go_to_hit(d, page, hit);
			return;
		}
		page += dir;
		if (page < 0 || page >= d->npages) {
			page = (page + d->npages) % d->npages;
			if (!d->searching) app_toast(dir > 0 ? "Search continued from the top" : "Search continued from the bottom");
		}
		hit = dir > 0 ? 0 : d->pages[page].nhits - 1;
	}
}

void app_search_step(int dir)
{
	Doc *d = ready();
	if (d) next_hit(d, app.search_back ? -dir : dir);
}

void app_cancel_mode(void)
{
	Doc *d = ready();
	if (app.mode == MODE_VISUAL && d) d->has_sel = false;
	set_mode(MODE_NORMAL);
}

/* ---- tabs and files ---- */

static void stop_selecting(void); /* with the mouse or a finger */

static struct { char *path; } closed[16];
static int nclosed;

static void remember(Doc *d)
{
	if (d->state != DOC_READY || !d->placed) return;
	Pos at = view_pos(d);
	HistEntry *e = hist_touch(d->path);
	e->page = at.page; e->yfrac = at.yfrac; e->npages = d->npages;
	e->x = (float)d->tx; e->zoom = (float)((book_fit_untouched(d) ? d->plain_ts : d->ts) / view_zoom100());
	e->fit = book_fit_untouched(d) ? d->plain_fit : d->fit; e->rot = d->rot; e->spread = book_spread_untouched(d) ? d->plain_spread : d->spread;
	e->read = d->reading.read;
	if (d->title && strcmp(d->title, e->title)) { free(e->title); e->title = xstrdup(d->title); }
	for (int i = 0; i < 26; i++) { e->marks[i].page = d->marks[i].page; e->marks[i].yfrac = d->marks[i].yfrac; }
}

/* A window that never had a document has no say in what to open next time. */
static bool had_doc;

void app_note_positions(void)
{
	for (int i = 0; i < app.ndocs; i++) remember(app.docs[i]);
	if (!had_doc) return;
	const char *paths[64];
	int n = MIN(app.ndocs, COUNT(paths));
	for (int i = 0; i < n; i++) paths[i] = app.docs[i]->path;
	hist_note_session(paths, n, CLAMP(app.cur, 0, MAX(n - 1, 0)), app.quit);
}

void app_save_positions(void)
{
	app_note_positions();
	hist_save();
}

void app_focus(int i)
{
	stop_selecting();
	app_end_present();
	if (!app.ndocs) { app.cur = 0; app.hover_uri[0] = 0; update_title(); app.dirty = true; return; }
	if (app.mode == MODE_VISUAL || app.mode == MODE_HINTS) set_mode(MODE_NORMAL);
	if (ui_find_is(FIND_TOC) || ui_find_is(FIND_INPUT) || ui_find_is(FIND_CHOICE)) ui_find_close(); /* about the other one */
	app.cur = CLAMP(i, 0, app.ndocs - 1);
	Doc *d = cur_doc();
	if (d->placed) view_resize(d);
	app.hover_uri[0] = 0;
	update_title();
	show_tabs();
	show_pill();
	show_bar(2.5);
	if (d->state == DOC_LOCKED && app.mode != MODE_FINDER) { ui_find(FIND_PASSWORD); }
}

void app_open(const char *arg, bool focus)
{
	char expanded[PATH_CAP], path[PATH_CAP];
	path_expand(arg, expanded, sizeof expanded);
	bool dir = false;
	if (!plat_realpath(expanded, path) || !plat_stat(path, NULL, NULL, &dir)) { app_toast("No such file: %s", expanded); return; }
	if (dir) { app_toast("%s is a folder", path_base(path)); return; }
	if (!script_may_open()) return;
	rec_open(path);
	for (int i = 0; i < app.ndocs; i++)
		if (!strcmp(app.docs[i]->path, path)) { if (focus) app_focus(i); return; }
	Doc *d = doc_open(path, NULL, NULL);
	HistEntry *e = hist_find(path);
	if (e) {
		d->start = (Pos){e->page, e->yfrac};
		d->start_x = e->x; d->start_zoom = e->zoom;
		d->has_start = true;
		if (e->fit >= 0) d->fit = e->fit;
		d->rot = e->rot; d->spread = e->spread;
		d->reading.read = e->read;
		for (int i = 0; i < 26; i++) { d->marks[i].page = e->marks[i].page; d->marks[i].yfrac = e->marks[i].yfrac; }
	}
	VEC_PUSH(app.docs, app.ndocs, app.cdocs, d);
	had_doc = true;
	if (focus) app_focus(app.ndocs - 1);
}

void app_close_tab(int i)
{
	if (i < 0 || i >= app.ndocs) return;
	app_end_present();
	Doc *d = app.docs[i];
	if (d->state == DOC_READY) {
		remember(d);
		hist_save();
		hist_release(d->path);
		if (nclosed == COUNT(closed)) { free(closed[0].path); memmove(closed, closed + 1, sizeof closed - sizeof *closed); nclosed--; }
		closed[nclosed++].path = xstrdup(d->path);
	}
	memmove(app.docs + i, app.docs + i + 1, (size_t)(--app.ndocs - i) * sizeof *app.docs);
	doc_close(d);
	if (app.cur > i || app.cur == app.ndocs) app.cur = MAX(0, app.cur - 1);
	app_focus(app.cur);
	app_save_positions(); /* a tab that was closed does not come back */
	if (!app.ndocs) ui_find(FIND_FILES);
}

void app_check_files(void)
{
	take_request();
	show_wanted();
	if (!cfg.watch) return;
	for (int i = 0; i < app.ndocs; i++) {
		Doc *d = app.docs[i];
		int64_t mtime, size;
		if ((d->state != DOC_READY && d->state != DOC_FAILED) || !plat_stat(d->path, &mtime, &size, NULL)) continue;
		if (mtime == d->mtime && size == d->size) continue;
		bool settled = mtime == d->seen_mtime && size == d->seen_size && size > 0;
		d->seen_mtime = mtime; d->seen_size = size;
		if (!settled) continue; /* still being written */
		d->mtime = mtime; d->size = size;
		Doc *n = doc_open(d->path, d->password, d); /* swapped in once it has opened */
		doc_unref(n, main_ctx); /* the opener's messages keep it alive */
	}
}

static void swap_reloaded(Doc *n)
{
	stop_selecting();
	Doc *old = n->replaces;
	for (int i = 0; i < app.ndocs; i++) {
		if (app.docs[i] != old) continue;
		n->fit = old->fit; n->rot = old->rot; n->spread = old->spread;
		n->dressed = old->dressed; n->book_spread = old->book_spread;
		n->plain_fit = old->plain_fit; n->plain_spread = old->plain_spread; n->plain_ts = old->plain_ts;
		n->reading = old->reading;
		if (old->placed) {
			n->start = view_pos(old); n->has_start = true;
			n->start_x = (float)old->tx; n->start_zoom = (float)(old->ts / view_zoom100());
		} else { /* it never opened: keep the place it was going to */
			n->start = old->start; n->has_start = old->has_start;
			n->start_x = old->start_x; n->start_zoom = old->start_zoom;
		}
		memcpy(n->marks, old->marks, sizeof n->marks);
		n->jumps = old->jumps; n->njumps = old->njumps; n->cjumps = old->cjumps; n->ijump = old->ijump;
		old->jumps = NULL; old->njumps = old->cjumps = old->ijump = 0;
		bool searched = old->hits_total > 0;
		doc_ref(n); /* the tab's own reference */
		app.docs[i] = n;
		n->state = DOC_READY;
		view_place(n);
		if (i == app.cur) {
			if (app.mode == MODE_VISUAL || app.mode == MODE_HINTS) set_mode(MODE_NORMAL);
			app.hover_uri[0] = 0;
			pages_forget();
			if (ui_find_is(FIND_TOC) || ui_find_is(FIND_INPUT) || ui_find_is(FIND_CHOICE)) ui_find_close();
			if (searched) { app.search_from = view_pos(n); app_search(app.query); app.search_jump = false; }
			if (!old->saved) app_toast("Reloaded");
			else if (*old->saved) app_toast("%s", old->saved);
		}
		n->replaces = NULL;
		doc_close(old);
		doc_unref(old, main_ctx);
		return;
	}
	SDL_SetAtomicInt(&n->dead, 1); /* its tab was closed meanwhile */
}

static bool is_open(const Doc *d)
{
	for (int i = 0; i < app.ndocs; i++) if (app.docs[i] == d) return true;
	return false;
}

void app_message(Msg *m)
{
	Doc *d = m->doc;
	app.dirty = true;
	if (m->type == MSG_FILES) {
		ui_find_files(m->files, m->nfiles, m->ok);
		m->files = NULL; m->nfiles = 0;
		msg_free(m);
		return;
	}
	if (d->replaces && m->type == MSG_OPENED) { swap_reloaded(d); msg_free(m); return; }
	if (d->replaces && (m->type == MSG_OPEN_FAILED || m->type == MSG_LOCKED)) d->replaces->saved = NULL;
	if (d->replaces || !is_open(d)) { msg_free(m); return; } /* closed, or a reload that failed */
	switch (m->type) {
	case MSG_OPENED: {
		d->state = DOC_READY;
		view_place(d);
		show_bar(3);
		HistEntry *e = hist_touch(d->path);
		e->opened = (int64_t)time(NULL);
		remember(d);
		hist_save();
		if (d == cur_doc()) { if (ui_find_is(FIND_PASSWORD)) ui_find_close(); show_pill(); }
		break;
	}
	case MSG_OPEN_FAILED: d->state = DOC_FAILED; break;
	case MSG_LOCKED:
		d->state = DOC_LOCKED;
		if (d == cur_doc() && !ui_find_is(FIND_PASSWORD)) ui_find(FIND_PASSWORD);
		if (d->password) app_toast("Wrong password");
		break;
	case MSG_TOC: d->toc = m->toc; d->ntoc = m->ntoc; m->toc = NULL; m->ntoc = 0; break;
	case MSG_PAGE: {
		Page *p = &d->pages[m->page];
		if (p->state != ST_NONE) break;
		doc_take_page(m);
		if (m->px) {
			p->pw = m->w; p->ph = m->h;
			p->preview = gfx_tex_new(m->w, m->h);
			gfx_tex_upload(p->preview, m->w, m->h, m->px);
			p->shown = app.now;
		}
		if (d->fit == FIT_CONTENT && d->placed && m->page == view_page(d)) view_resize(d);
		break;
	}
	case MSG_TILE: view_tile(m, app.now); break;
	case MSG_TEXT: doc_take_text(m); break;
	case MSG_HITS:
		if (m->gen != app.search_gen) break;
		free(d->pages[m->page].hits);
		d->pages[m->page].hits = m->hits; d->pages[m->page].nhits = m->nhits;
		d->hits_total += m->nhits;
		m->hits = NULL;
		if (app.search_jump && d == cur_doc()) jump_on_page(d, m->page, false);
		break;
	case MSG_SEARCH_END:
		if (m->gen != app.search_gen) break;
		d->searching = false;
		if (app.search_jump && d == cur_doc()) {
			bool found = false;
			for (int k = 0; k < d->npages && !found; k++) found = jump_on_page(d, app.search_back ? d->npages - 1 - k : k, true);
			app.search_jump = false;
			if (!found && app.mode != MODE_SEARCH) app_toast("No matches for \xe2\x80\x9c%s\xe2\x80\x9d", app.query);
		}
		break;
	}
	msg_free(m);
}

/* ---- commands ---- */

#define N MAX(n, 1)
#define DOC Doc *d = ready(); if (!d) return; (void)n; (void)c
#define APP (void)n; (void)c
static float line_px(void) { return 70 * dpi / cfg.ui_scale * cfg.scroll_speed; }

static void c_down(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, N); show_pill(); return; } view_scroll(d, 0, (double)line_px() * N, false); show_pill(); }
static void c_up(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, -N); show_pill(); return; } view_scroll(d, 0, -(double)line_px() * N, false); show_pill(); }
static void c_left(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, -N); return; } view_scroll(d, -(double)line_px() * N, 0, false); }
static void c_right(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, N); return; } view_scroll(d, (double)line_px() * N, 0, false); }
static void c_half_down(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, N); show_pill(); return; } view_scroll(d, 0, vh * .5 * N, false); show_pill(); }
static void c_half_up(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, -N); show_pill(); return; } view_scroll(d, 0, -vh * .5 * N, false); show_pill(); }
static void c_full_down(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, N); show_pill(); return; } if (d->fit == FIT_PAGE) view_step_page(d, N); else view_scroll(d, 0, vh * .92 * N, false); show_pill(); }
static void c_full_up(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, -N); show_pill(); return; } if (d->fit == FIT_PAGE) view_step_page(d, -N); else view_scroll(d, 0, -vh * .92 * N, false); show_pill(); }
static void c_next_page(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, N); show_pill(); return; } view_step_page(d, N); show_pill(); }
static void c_prev_page(int n, char c) { DOC; if (book_turns(d)) { book_turn(d, -N); show_pill(); return; } view_step_page(d, -N); show_pill(); }
static void c_left_edge(int n, char c) { DOC; view_scroll(d, -1e7, 0, false); }
static void c_right_edge(int n, char c) { DOC; view_scroll(d, 1e7, 0, false); }

void app_goto_page_number(int n)
{
	Doc *d = ready();
	if (!d) return;
	int page = CLAMP(n - 1, 0, d->npages - 1);
	view_push_jump(d);
	int row = d->pages[page].row;
	if (d->fit == FIT_PAGE) view_goto_y(d, view_row_top(d, row));
	else view_goto(d, (Pos){page, 0}, false);
	show_pill();
}
static void c_first(int n, char c) { DOC; app_goto_page_number(N); }
static void c_last(int n, char c)
{
	DOC;
	if (n) { app_goto_page_number(n); return; }
	view_push_jump(d);
	view_goto_y(d, d->total_h);
	show_pill();
}
static void c_percent(int n, char c) { DOC; if (n) { view_push_jump(d); view_goto_y(d, d->total_h * CLAMP(n, 0, 100) / 100.); show_pill(); } }
static void c_back(int n, char c) { DOC; for (int i = 0; i < N; i++) view_jump(d, -1); show_pill(); }
static void c_forward(int n, char c) { DOC; for (int i = 0; i < N; i++) view_jump(d, 1); show_pill(); }

static double toc_y(const Doc *d, int i)
{
	const Page *p = &d->pages[d->toc[i].page];
	return view_anchor_y(d, d->toc[i].page, d->rot ? 0 : CLAMP(d->toc[i].y - p->oy, 0, p->h));
}
static void section(int dir)
{
	Doc *d = ready();
	if (!d) return;
	if (!d->ntoc) { app_toast("This document has no contents list"); return; }
	double best = 0; bool found = false;
	for (int i = 0; i < d->ntoc; i++) {
		double y = book_turns(d) ? toc_y(d, i) : MIN(toc_y(d, i), view_max_y(d));
		if (dir > 0 ? y > d->ty + 3 && (!found || y < best) : y < d->ty - 3 && (!found || y > best)) { best = y; found = true; }
	}
	if (found) { view_push_jump(d); view_goto_y(d, best); show_pill(); }
}
static void c_next_section(int n, char c) { APP; for (int i = 0; i < N; i++) section(1); }
static void c_prev_section(int n, char c) { APP; for (int i = 0; i < N; i++) section(-1); }

static void c_mark(int n, char c) { DOC; if (c >= 'a' && c <= 'z') { d->marks[c - 'a'] = view_pos(d); app_toast("Mark %c set", c); } }
static void c_to_mark(int n, char c)
{
	DOC;
	if (c == '\'' || c == '`') { view_jump(d, -1); return; }
	if (c < 'a' || c > 'z') return;
	Pos p = d->marks[c - 'a'];
	if (p.page < 0) app_toast("Mark %c is not set", c);
	else { view_goto(d, p, true); show_pill(); }
}

static void zoom_by(double f, float x, float y)
{
	Doc *d = ready();
	if (!d) return;
	view_zoom(d, d->ts * f, x, y);
}
static void zoom_note(void) { Doc *d = ready(); if (d) app_toast("%d%%", (int)(d->ts / view_zoom100() * 100 + .5)); }
static void c_zoom_in(int n, char c) { APP; zoom_by(pow(1.18, N), vw / 2.f, vh / 2.f); zoom_note(); }
static void c_zoom_out(int n, char c) { APP; zoom_by(pow(1 / 1.18, N), vw / 2.f, vh / 2.f); zoom_note(); }
static void c_zoom_100(int n, char c) { DOC; view_zoom(d, view_zoom100() * (n ? n / 100. : 1), vw / 2.f, vh / 2.f); zoom_note(); }
static void c_fit_width(int n, char c) { DOC; view_fit(d, FIT_WIDTH); app_toast("Fit width"); }
static void c_fit_page(int n, char c) { DOC; view_fit(d, FIT_PAGE); app_toast("Fit page"); }
static void c_fit_content(int n, char c) { DOC; view_fit(d, FIT_CONTENT); app_toast("Fit text, margins hidden"); }
static void c_rotate(int n, char c) { DOC; view_rotate(d, N); }
static void c_spread(int n, char c)
{
	DOC;
	static const char *const names[] = {"Single pages", "Two pages side by side", "Two pages, first one alone"};
	Pos at = view_pos(d);
	d->spread = (d->spread + 1) % 3;
	view_layout(d, false);
	if (d->fit != FIT_NONE) { d->ty = d->pages[at.page].ly; view_fit(d, d->fit); }
	view_goto(d, at, false);
	d->s = d->ts; d->x = d->tx; d->y = d->ty; d->vx = d->vy = 0;
	app_toast("%s", names[d->spread]);
}
static void set_theme(int t)
{
	app.theme = t;
	SDL_strlcpy(hist_ui_theme, theme_name(t), sizeof hist_ui_theme);
	app.dirty = true;
}
void app_set_theme(int t) { set_theme(t); }
void app_set_buttons(const Bar *b)
{
	app.buttons = *b;
	bar_format(b, hist_ui_toolbar, sizeof hist_ui_toolbar);
	app.dirty = true;
}
void app_set_menu(const Bar *b)
{
	app.menu_buttons = *b;
	bar_format(b, hist_ui_menu, sizeof hist_ui_menu);
	app.dirty = true;
}
void app_reset_buttons(void)
{
	bar_parse(&app.buttons, cfg.buttons ? cfg.buttons : BAR_DEFAULT);
	menu_parse(&app.menu_buttons, cfg.menu ? cfg.menu : MENU_DEFAULT);
	hist_ui_toolbar[0] = hist_ui_menu[0] = 0; /* nothing chosen: the config file has the say */
	app.dirty = true;
}
void app_tour_step(int to)
{
	app.tour = to >= 1 && to <= ntour ? to : 0;
	app.dirty = true;
}
bool app_tour_there(int step)
{
	const char *needs = step >= 0 && step < ntour ? tour[step].needs : NULL;
	/* a bar that is off, under a title bar, never comes to the pointer */
	if (!needs) return true;
	if (cfg.toolbar == TOOLBAR_NEVER && !app.touch_input && (cfg.titlebar || app.fullscreen)) return false;
	return !strcmp(needs, "menu") || (bar_index(&app.buttons, tool_find(needs)) >= 0 && !ui_bar_cut(needs));
}
void app_tour_saw(const char *what)
{
	if (app.tour && tour_done_by(app.tour - 1, what, 0, app_tour_there(app.tour - 1))) app_tour_step(app.tour + 1);
}
static void c_tour(int n, char c) { APP; app_tour_step(app.tour ? 0 : 1); ui_menu_close(); }
static void c_tour_next(int n, char c) { APP; if (app.tour) app_tour_step(app.tour + 1); }
static void c_tour_back(int n, char c) { APP; if (app.tour > 1) app_tour_step(app.tour - 1); }

static void c_edit_toolbar(int n, char c)
{
	APP;
	if (app.mode == MODE_TOOLBAR) { set_mode(MODE_NORMAL); return; }
	ui_menu_close();
	set_mode(MODE_TOOLBAR);
	ui_wiggle();
}
/* Light or dark, in the family chosen; or whatever the desktop says. */
static void set_side(int mode) { set_theme(app.theme / THEME_MODES * THEME_MODES + mode); }
static void set_family(int family)
{
	set_theme(family * THEME_MODES + app.theme % THEME_MODES);
	app_toast("Theme: %s", family ? looks[(family - 1) * 2].name : "default");
}
static void c_invert(int n, char c)
{
	APP;
	bool want = !is_dark();
	/* flipping back to what the desktop uses means following it again */
	set_side(want == app.system_dark ? THEME_AUTO : want ? THEME_DARK : THEME_LIGHT);
}
/* The one button for all three: following the desktop, then the other side,
 * then the desktop's own side held, then following it again. */
static void c_theme_cycle(int n, char c)
{
	APP;
	int mode = app.theme % THEME_MODES, other = app.system_dark ? THEME_LIGHT : THEME_DARK, own = app.system_dark ? THEME_DARK : THEME_LIGHT;
	int next = mode == THEME_AUTO ? other : mode == other ? own : THEME_AUTO;
	set_side(next);
	app_toast(next == THEME_AUTO ? "Following the desktop theme" : next == THEME_DARK ? "Dark" : "Light");
}
static void c_theme_auto(int n, char c) { APP; set_side(THEME_AUTO); app_toast("Following the desktop theme"); }
static void c_theme_light(int n, char c) { APP; set_side(THEME_LIGHT); }
static void c_theme_dark(int n, char c) { APP; set_side(THEME_DARK); }
#define FAMILY(fn, i) static void fn(int n, char c) { APP; set_family(i); }
static void c_solarized_light(int n, char c) { APP; set_theme(1 * THEME_MODES + THEME_LIGHT); }
static void c_solarized_dark(int n, char c) { APP; set_theme(1 * THEME_MODES + THEME_DARK); }
static void c_next_colours(int n, char c) { APP; set_family((app.theme / THEME_MODES + 1) % nfamilies); }
FAMILY(c_default, 0) FAMILY(c_solarized, 1) FAMILY(c_gruvbox, 2) FAMILY(c_kanagawa, 3) FAMILY(c_rose_pine, 4)
static void c_images(int n, char c)
{
	APP;
	cfg.keep_images = !cfg.keep_images;
	app_toast(cfg.keep_images ? "Photos keep their colours" : "Photos follow the page");
}
static void c_fullscreen(int n, char c) { APP; app.fullscreen = !app.fullscreen; SDL_SetWindowFullscreen(app.win, app.fullscreen); }

static void start_search(bool back)
{
	Doc *d = ready();
	if (!d) return;
	app.search_back = back;
	app.search_from = view_pos(d);
	field_set(&search_field, "");
	view_push_jump(d);
	set_mode(MODE_SEARCH);
}
static void c_search(int n, char c) { APP; start_search(false); }
static void c_search_back(int n, char c) { APP; start_search(true); }
static void c_next_hit(int n, char c) { DOC; for (int i = 0; i < N; i++) next_hit(d, app.search_back ? -1 : 1); }
static void c_prev_hit(int n, char c) { DOC; for (int i = 0; i < N; i++) next_hit(d, app.search_back ? 1 : -1); }
static void c_clear(int n, char c)
{
	if (app.mode == MODE_PAGES) { set_mode(MODE_NORMAL); return; }
	DOC;
	d->has_sel = false;
	if (d->hits_total || d->searching) stop_search(d);
	if (app.mode == MODE_VISUAL) set_mode(MODE_NORMAL);
	app.toast_until = app.now;
	app.dirty = true;
}

static bool enter_visual(Doc *d)
{
	if (d->has_sel) return true;
	if (d->cur_page >= 0 && d->pages[d->cur_page].text) {
		Range r = d->pages[d->cur_page].hits[d->cur_hit];
		d->sel_a = (TextPos){d->cur_page, r.a};
		d->sel_b = (TextPos){d->cur_page, r.b};
		d->sel_driven = false;
		return d->has_sel = true;
	}
	int last = d->npages;
	for (int i = view_pos(d).page; i < last; i++) {
		const PageText *t = d->pages[i].text;
		Rect pr = view_page_rect(d, i);
		if (pr.y0 >= vh) break;
		for (int k = 0; t && k < t->n; k++) {
			Rect r = view_to_px(d, i, char_rect(t, k));
			if (r.y0 < 0 || r.y1 > vh || t->ch[k].cp == ' ') continue;
			d->sel_a = d->sel_b = (TextPos){i, k};
			d->sel_driven = false;
			return d->has_sel = true;
		}
	}
	app_toast("No selectable text here");
	return false;
}
static void visual(bool line)
{
	Doc *d = ready();
	if (!d) return;
	if (app.mode == MODE_VISUAL && d->sel_lines == line) { d->has_sel = false; set_mode(MODE_NORMAL); return; }
	if (!enter_visual(d)) return;
	d->sel_lines = line;
	set_mode(MODE_VISUAL);
}
static void c_visual(int n, char c) { APP; visual(false); }
static void c_visual_line(int n, char c) { APP; visual(true); }
static void c_celebrate(int n, char c) { APP; cheer_start(); }
static void set_style(int style)
{
	app.style = style;
	SDL_strlcpy(hist_ui_style, style_names[style], sizeof hist_ui_style);
	for (int i = 0; i < app.ndocs; i++) {
		book_dress(app.docs[i], style == STYLE_BOOK);
		view_resize(app.docs[i]);
		if (app.docs[i]->placed && app.docs[i]->fit != FIT_NONE) view_fit(app.docs[i], app.docs[i]->fit);
	}
	app.dirty = true;
	app_toast("Style: %s", style_names[style]);
}
static void c_style_glass(int n, char c) { APP; set_style(STYLE_GLASS); }
static void c_style_ukiyoe(int n, char c) { APP; set_style(STYLE_UKIYOE); }
static void c_style_book(int n, char c) { APP; set_style(STYLE_BOOK); }
static void c_next_style(int n, char c) { APP; set_style((app.style + 1) % STYLES); }
static void c_mute(int n, char c)
{
	APP;
	cfg.sound = !cfg.sound;
	hist_ui_sound = cfg.sound;
	app_toast(cfg.sound ? "Pages can be heard turning" : "Muted");
}
static void c_dictionary(int n, char c)
{
	APP;
	cfg.dictionary = !cfg.dictionary;
	app_toast(!dict_built() ? "This build has no dictionary" : cfg.dictionary ? "Meanings of selected words are shown" : "Meanings are hidden");
}
/* A person asks for Merriam-Webster (--command may not): that lifts the bar on
 * words selected from outside. */
static void asked_in_person(void)
{
	Doc *d = cur_doc();
	if (d) d->sel_driven = false;
}

static void key_given(const char *text, int unused)
{
	(void)unused;
	bool had = mw_has_key();
	int kept = mw_set_key(text);
	if (kept == MW_KEY_BAD) { app_toast("That is not a Merriam-Webster key"); return; }
	if (mw_has_key()) {
		hist_ui_webster = 1;
		asked_in_person();
		app_toast(kept == MW_KEY_KEPT ? "Key saved: words you select are now asked of Merriam-Webster"
			: "The key could not be saved: it serves until you quit");
	}
	else if (had) app_toast("Key removed");
}
static void c_webster_key(int n, char c)
{
	APP;
	ui_ask_secret("Merriam-Webster key from dictionaryapi.com (empty removes it)", key_given);
}
static void c_webster(int n, char c)
{
	APP;
	if (!mw_has_key()) { c_webster_key(n, c); return; }
	hist_ui_webster = hist_ui_webster == 0;
	asked_in_person();
	mw_retry();
	app_toast(hist_ui_webster ? "Dictionary: Merriam-Webster" : "Dictionary: built in");
}
static void c_wiktionary(int n, char c)
{
	APP;
	char word[64], url[256] = "https://en.wiktionary.org/wiki/";
	if (!ui_selected_word(cur_doc(), word, sizeof word)) { app_toast("Select a word first"); return; }
	size_t at = strlen(url);
	for (const unsigned char *p = (const unsigned char *)word; *p && at + 4 < sizeof url; p++) {
		if ((*p >= 'a' && *p <= 'z') || *p == '-') url[at++] = (char)*p;
		else if (*p == ' ') url[at++] = '_';
		else at += (size_t)SDL_snprintf(url + at, sizeof url - at, "%%%02X", *p);
	}
	url[at] = 0;
	if (script_active()) app_toast("%s", url); /* a test opens no browser */
	else if (!script_open_url(url)) app_toast("Could not open the browser");
}
static void c_copy(int n, char c)
{
	DOC;
	if (!d->has_sel) { app_toast("Nothing selected"); return; }
	char *s = sel_copy(d);
	int chars = (int)SDL_utf8strlen(s);
	bool partial = false;
	TextPos lo, hi;
	sel_range(d, &lo, &hi);
	for (int p = lo.page; p <= hi.page; p++) partial |= !d->pages[p].text;
	if (SDL_SetClipboardText(s)) app_toast("Copied %d character%s%s", chars, chars == 1 ? "" : "s", partial ? " (some pages were not loaded)" : "");
	else app_toast("Copy failed: %s", SDL_GetError());
	free(s);
	d->has_sel = false;
	if (app.mode == MODE_VISUAL) set_mode(MODE_NORMAL);
}
static void c_search_selection(int n, char c)
{
	DOC;
	if (!d->has_sel) return;
	char *s = sel_copy(d);
	for (char *p = s; *p; p++) if (*p == '\n') *p = ' ';
	if (strlen(s) < sizeof app.query) {
		d->has_sel = false;
		if (app.mode == MODE_VISUAL) set_mode(MODE_NORMAL);
		app.search_back = false;
		app.search_from = view_pos(d);
		app_search(s);
	}
	free(s);
}

/* ---- changing the document ---- */

/* NULL, with the reason shown, when this document cannot be written to. */
static pdf_document *editable(Doc *d, fz_permission need)
{
	if (d->saved) return NULL; /* the last change is still being read back */
	SDL_LockMutex(d->lock);
	pdf_document *pdf = pdf_document_from_fz_document(main_ctx, d->fz);
	bool allowed = pdf && fz_has_permission(main_ctx, d->fz, need);
	SDL_UnlockMutex(d->lock);
	int64_t mtime, size;
	if (!pdf) app_toast("Only PDF files can be changed");
	else if (!allowed) app_toast("This document does not allow changes");
	else if (!plat_stat(d->path, &mtime, &size, NULL) || mtime != d->read_mtime || size != d->read_size) app_toast("The file changed on disk since it was opened");
	else if (!plat_writable(d->path)) app_toast("The file is read-only");
	else if (!plat_replaces_open_files() && d->read_size > IN_MEMORY_LIMIT) app_toast("Files this large cannot be changed on this system");
	else return pdf;
	return NULL;
}

/* Writes the change and reads the file back, which shows it. */
static bool rewrite; /* the next save writes the file anew */
static void save_edit(Doc *d, pdf_document *pdf, bool changed, const char *done)
{
	char error[256] = "it could not be changed";
	SDL_LockMutex(d->lock);
	bool ok = changed && edit_save(main_ctx, pdf, d->path, rewrite, error, sizeof error);
	SDL_UnlockMutex(d->lock);
	if (!ok) app_toast("Not saved: %s", error);
	d->saved = ok ? done : ""; /* "": the reason is on screen, say nothing more */
	plat_stat(d->path, &d->mtime, &d->size, NULL);
	d->has_sel = false;
	if (app.mode == MODE_VISUAL) set_mode(MODE_NORMAL);
	Doc *n = doc_open(d->path, d->password, d); /* even after a failure: drop the change */
	doc_unref(n, main_ctx);
}

/* The rects of the selection on one page, one per line. */
static int sel_on_page(const Doc *d, int page, TextPos lo, TextPos hi, Rect *out, int cap)
{
	const PageText *t = d->pages[page].text;
	if (!t) return 0;
	return sel_rects(t, page == lo.page ? lo.ch : 0, page == hi.page ? hi.ch : t->n - 1, out, cap);
}

#define MARK_LINES 256
static bool selection_marked(Doc *d, int kind)
{
	TextPos lo, hi;
	sel_range(d, &lo, &hi);
	bool found = false;
	SDL_LockMutex(d->lock);
	pdf_document *pdf = pdf_document_from_fz_document(main_ctx, d->fz);
	found = pdf != NULL;
	for (int p = lo.page; found && p <= hi.page; p++) {
		Rect r[MARK_LINES];
		int n = sel_on_page(d, p, lo, hi, r, MARK_LINES);
		found = !n || edit_marked(main_ctx, pdf, p, r, n, kind);
	}
	SDL_UnlockMutex(d->lock);
	return found;
}

/* Marks the selection, takes the mark away again, or puts a note on it. */
static void mark_selection(Doc *d, int kind, const char *note)
{
	if (!d->has_sel) { app_toast("Select some text first"); return; }
	pdf_document *pdf = editable(d, FZ_PERMISSION_ANNOTATE);
	if (!pdf) return;
	TextPos lo, hi;
	sel_range(d, &lo, &hi);
	/* pages the selection runs over without having been on screen */
	for (int p = lo.page; p <= hi.page; p++) {
		doc_need_text(d, p);
		if (!d->pages[p].text) { app_toast("Page %d has not been read yet: look at it first", p + 1); return; }
	}
	sel_range(d, &lo, &hi);
	bool remove = !note && selection_marked(d, kind), ok = true;
	SDL_LockMutex(d->lock);
	for (int p = lo.page; p <= hi.page; p++) {
		Rect r[MARK_LINES];
		int n = sel_on_page(d, p, lo, hi, r, MARK_LINES);
		ok &= edit_mark(main_ctx, pdf, p, r, n, kind, remove, note && p == lo.page ? note : NULL);
	}
	SDL_UnlockMutex(d->lock);
	save_edit(d, pdf, ok, note ? "Note saved" : remove ? "Mark removed" : "Marked and saved");
}

static void c_highlight(int n, char c) { DOC; mark_selection(d, MARK_HIGHLIGHT, NULL); }
static void c_underline(int n, char c) { DOC; mark_selection(d, MARK_UNDERLINE, NULL); }
static void c_strike(int n, char c) { DOC; mark_selection(d, MARK_STRIKE, NULL); }

/* What a question was asked about, while the reader types the answer. */
static struct { Doc *doc; int page; float x, y; TextPos a, b; bool lines, had_note; char **exports; int nexports; } asked_for;

static void note_typed(const char *text, int unused)
{
	(void)unused;
	Doc *d = ready();
	if (!d || d != asked_for.doc || (!*text && !asked_for.had_note)) return;
	d->sel_a = asked_for.a; d->sel_b = asked_for.b; d->sel_lines = asked_for.lines;
	d->has_sel = true;
	mark_selection(d, MARK_HIGHLIGHT, text);
}

static void c_note(int n, char c)
{
	DOC;
	if (!d->has_sel) { app_toast("Select some text first"); return; }
	if (!editable(d, FZ_PERMISSION_ANNOTATE)) return;
	TextPos lo, hi;
	sel_range(d, &lo, &hi);
	Rect r[MARK_LINES];
	int count = sel_on_page(d, lo.page, lo, hi, r, MARK_LINES);
	SDL_LockMutex(d->lock);
	char *old = edit_note(main_ctx, pdf_document_from_fz_document(main_ctx, d->fz), lo.page, r, count);
	SDL_UnlockMutex(d->lock);
	if (old && strlen(old) >= sizeof search_field.buf) { app_toast("This note is too long to change here"); free(old); return; }
	asked_for.doc = d; asked_for.a = d->sel_a; asked_for.b = d->sel_b; asked_for.lines = d->sel_lines;
	asked_for.had_note = old && *old;
	if (app.mode == MODE_VISUAL) set_mode(MODE_NORMAL);
	ui_ask("Note on the selection", old ? old : "", note_typed);
	free(old);
}

static void field_typed(const char *text, int choice)
{
	Doc *d = ready();
	if (!d || d != asked_for.doc) return;
	if (choice >= 0 && choice < asked_for.nexports) text = asked_for.exports[choice];
	pdf_document *pdf = editable(d, FZ_PERMISSION_FORM);
	if (!pdf) return;
	SDL_LockMutex(d->lock);
	bool ok = edit_field_set(main_ctx, pdf, asked_for.page, asked_for.x, asked_for.y, text);
	SDL_UnlockMutex(d->lock);
	save_edit(d, pdf, ok, "Filled in and saved");
}

/* A click on a form field: a box is ticked, the others ask for their value. */
static void fill_field(Doc *d, int page, Rect at)
{
	pdf_document *pdf = editable(d, FZ_PERMISSION_FORM);
	if (!pdf) return;
	float x = (at.x0 + at.x1) / 2, y = (at.y0 + at.y1) / 2;
	Field_info f;
	SDL_LockMutex(d->lock);
	bool found = edit_field(main_ctx, pdf, page, x, y, &f);
	SDL_UnlockMutex(d->lock);
	if (!found) return;
	asked_for.doc = d; asked_for.page = page; asked_for.x = x; asked_for.y = y;
	for (int i = 0; i < asked_for.nexports; i++) free(asked_for.exports[i]);
	free(asked_for.exports);
	asked_for.exports = NULL; asked_for.nexports = 0;
	if (f.kind == FIELD_TOGGLE) field_typed("", -1);
	else if (f.kind == FIELD_TEXT) {
		if (strlen(f.value) >= sizeof search_field.buf) app_toast("This text is too long to change here");
		else ui_ask("Fill in the field", f.value, field_typed);
	} else {
		ui_choose("Choose", f.options, f.noptions, field_typed);
		asked_for.exports = f.exports; asked_for.nexports = f.noptions;
		f.exports = xcalloc((size_t)MAX(f.noptions, 1), sizeof *f.exports); /* now ours */
	}
	edit_field_free(&f);
}

/* ---- printing and properties ---- */

static uint8_t *page_image(void *user, int page, int maxw, int maxh, int *w, int *h)
{
	Doc *d = user;
	fz_page *pg = NULL; fz_pixmap *pix = NULL;
	uint8_t *out = NULL;
	fz_var(pg); fz_var(pix); fz_var(out);
	SDL_LockMutex(d->lock);
	fz_try(main_ctx) {
		pg = fz_load_page(main_ctx, d->fz, page);
		fz_rect r = fz_bound_page(main_ctx, pg);
		float k = MIN(maxw / MAX(r.x1 - r.x0, 1.f), maxh / MAX(r.y1 - r.y0, 1.f));
		pix = fz_new_pixmap_from_page(main_ctx, pg, fz_scale(k, k), fz_device_bgr(main_ctx), 0);
		*w = fz_pixmap_width(main_ctx, pix); *h = fz_pixmap_height(main_ctx, pix);
		const uint8_t *s = fz_pixmap_samples(main_ctx, pix);
		int stride = fz_pixmap_stride(main_ctx, pix);
		out = xrealloc(NULL, (size_t)*w * (size_t)*h * 4);
		for (int y = 0; y < *h; y++)
			for (int x = 0; x < *w; x++) {
				uint8_t *to = out + ((size_t)y * (size_t)*w + (size_t)x) * 4;
				memcpy(to, s + (size_t)y * (size_t)stride + (size_t)x * 3, 3);
				to[3] = 0;
			}
	}
	fz_always(main_ctx) { fz_drop_pixmap(main_ctx, pix); fz_drop_page(main_ctx, pg); }
	fz_catch(main_ctx) { fz_ignore_error(main_ctx); free(out); out = NULL; }
	SDL_UnlockMutex(d->lock);
	return out;
}

static char printer[128]; /* where this print goes: "" leaves it to CUPS */

/* lp can be long about a large file or a far printer: it has a thread. */
static struct { SDL_Thread *thread; char path[PATH_CAP], printer[128], pages[1024], error[256]; bool ok, gone; } job; /* pages: as long as a field */

static int send_job(void *unused)
{
	(void)unused;
	job.ok = plat_print_file(job.path, job.printer, cfg.print_paper ? cfg.print_paper : "", job.pages, job.error, sizeof job.error);
	job.gone = false;
	if (!job.ok && *job.printer) { /* asked here: listing printers can be slow too */
		char names[PRINTERS][128], fallback[128];
		int found = plat_printers(names, fallback, sizeof fallback, 10);
		job.gone = found >= 0;
		for (int i = 0; i < found; i++) if (!strcmp(names[i], job.printer)) job.gone = false;
	}
	return 0;
}

static void print_step(void)
{
	if (!job.thread || SDL_GetThreadState(job.thread) != SDL_THREAD_COMPLETE) return;
	SDL_WaitThread(job.thread, NULL);
	job.thread = NULL;
	if (job.ok) {
		if (*job.printer) app_toast("Sent to %s", job.printer);
		else app_toast("Sent to the printer");
		return;
	}
	app_toast("Not printed: %s", job.error);
	app.toast_until += 4;
	/* one that is gone is asked for again; a mistyped page range is not its fault */
	if (job.gone && !strcmp(job.printer, hist_ui_printer)) *hist_ui_printer = 0;
}

/* Leaving: lp is not waited for, but its thread is, while SDL is still there. */
void app_print_quit(void)
{
	if (!job.thread) return;
	plat_print_stop();
	SDL_WaitThread(job.thread, NULL);
	job.thread = NULL;
}

static void pages_typed(const char *pages, int unused)
{
	(void)unused;
	Doc *d = ready();
	if (!d || d != asked_for.doc) return;
	while (*pages == ' ') pages++;
	if (strspn(pages, "0123456789-, ") != strlen(pages)) { app_toast("Pages are written like 1-3,5"); return; }
	if (job.thread) { app_toast("Still sending the last one"); return; }
	SDL_strlcpy(job.path, d->path, sizeof job.path);
	SDL_strlcpy(job.printer, printer, sizeof job.printer);
	SDL_strlcpy(job.pages, pages, sizeof job.pages);
	job.thread = SDL_CreateThread(send_job, "print", NULL);
	if (job.thread) app_toast("Sending to the printer\u2026");
	else app_toast("Not printed: no thread for it");
}

static void ask_pages(void)
{
	char hint[200];
	SDL_snprintf(hint, sizeof hint, "Pages%s%s, such as 1-3,5 (empty prints all)", *printer ? " for " : " to print", printer);
	ui_ask(hint, "", pages_typed);
}

static bool print_after; /* a printer was asked for on the way to printing */

static void printer_chosen(const char *name, int i)
{
	(void)i;
	SDL_strlcpy(hist_ui_printer, name, sizeof hist_ui_printer);
	SDL_strlcpy(printer, name, sizeof printer);
	if (print_after) ask_pages();
	else app_toast("Printing goes to %s", name);
}

static void choose_printer(char names[PRINTERS][128], int n, bool then_print)
{
	char *options[PRINTERS];
	for (int i = 0; i < n; i++) options[i] = names[i];
	print_after = then_print;
	ui_choose("Print to", options, n, printer_chosen);
}

static void c_printer(int n, char c)
{
	APP;
	if (plat_has_print_dialog()) { app_toast("The printer is chosen in the print dialog"); return; }
	char names[PRINTERS][128], fallback[128];
	int found = plat_printers(names, fallback, sizeof fallback, 4); /* the window waits for this */
	if (found <= 0) { app_toast(found == -2 ? "CUPS is not installed (no lpstat)" : found ? "The print server did not answer" : "No printers are set up (lpstat -e lists none)"); return; }
	asked_for.doc = cur_doc();
	choose_printer(names, found, false);
}

static void c_print(int n, char c)
{
	DOC;
	SDL_LockMutex(d->lock);
	bool allowed = fz_has_permission(main_ctx, d->fz, FZ_PERMISSION_PRINT);
	SDL_UnlockMutex(d->lock);
	if (!allowed) { app_toast("This document does not allow printing"); return; }
	asked_for.doc = d;
	if (plat_has_print_dialog()) {
		char error[256];
		if (script_active()) return; /* a test cannot answer the system's dialog */
		if (plat_print_dialog(app.win, path_base(d->path), d->npages, page_image, d, error, sizeof error) < 0) app_toast("Not printed: %s", error);
		return;
	}
	if (!d->pdf) { app_toast("Only PDF files can be printed here"); return; }
	if (d->password) { app_toast("A password-protected PDF cannot be printed here"); return; } /* lp cannot open it */
	/* the one chosen before, else the system's default, else the only one */
	char names[PRINTERS][128], fallback[128];
	int found = plat_printers(names, fallback, sizeof fallback, 4); /* the window waits for this */
	*printer = 0;
	for (int i = 0; i < found; i++) if (!strcmp(names[i], hist_ui_printer)) SDL_strlcpy(printer, hist_ui_printer, sizeof printer);
	if (!*printer && found < 0) SDL_strlcpy(printer, hist_ui_printer, sizeof printer); /* no list to check it against */
	if (!*printer && *fallback) SDL_strlcpy(printer, fallback, sizeof printer);
	if (!*printer && found == 1) SDL_strlcpy(printer, names[0], sizeof printer);
	if (!*printer && found > 1) choose_printer(names, found, true);
	else ask_pages();
}

static void nothing_chosen(const char *text, int i) { (void)text; (void)i; }

/* A note can be long: it opens at the top, broken into lines. */
static void show_note(const char *text)
{
	char *rows[64];
	int n = 0;
	size_t len;
	for (const char *p; n < COUNT(rows) && (p = next_line(&text, 72, &len));) rows[n++] = xstrndup(p, len);
	if (n) ui_choose("Note", rows, n, nothing_chosen);
	for (int i = 0; i < n; i++) free(rows[i]);
}

static void c_properties(int n, char c)
{
	DOC;
	static const struct { const char *key, *label; } meta[] = {
		{FZ_META_INFO_TITLE, "Title"}, {FZ_META_INFO_AUTHOR, "Author"}, {"info:Subject", "Subject"}, {"info:Keywords", "Keywords"},
		{"info:Creator", "Made with"}, {"info:Producer", "PDF made by"}, {"info:CreationDate", "Created"}, {"info:ModDate", "Changed"},
		{FZ_META_FORMAT, "Format"}, {FZ_META_ENCRYPTION, "Encryption"}};
	char *rows[COUNT(meta) + 4];
	int count = 0;
	char line[PATH_CAP + 64], value[512];
	SDL_LockMutex(d->lock);
	for (int i = 0; i < COUNT(meta); i++) {
		value[0] = 0;
		fz_try(main_ctx) fz_lookup_metadata(main_ctx, d->fz, meta[i].key, value, sizeof value);
		fz_catch(main_ctx) { fz_ignore_error(main_ctx); value[0] = 0; }
		if (!*value || !strcmp(value, "None")) continue;
		/* D:YYYYMMDD... reads better as a date */
		if (!strncmp(value, "D:", 2) && strlen(value) >= 10)
			SDL_snprintf(value, sizeof value, "%.4s-%.2s-%.2s", value + 2, value + 6, value + 8);
		SDL_snprintf(line, sizeof line, "%s: %s", meta[i].label, value);
		rows[count++] = xstrdup(line);
	}
	SDL_UnlockMutex(d->lock);
	SDL_snprintf(line, sizeof line, "Pages: %d", d->npages);
	rows[count++] = xstrdup(line);
	const Page *p = &d->pages[view_page(d)];
	SDL_snprintf(line, sizeof line, "Page size: %.0f \xc3\x97 %.0f mm", p->w * 25.4f / 72, p->h * 25.4f / 72);
	rows[count++] = xstrdup(line);
	SDL_snprintf(line, sizeof line, d->size < 1 << 20 ? "File size: %.0f KB" : "File size: %.1f MB", d->size < 1 << 20 ? d->size / 1024.0 : d->size / 1048576.0);
	rows[count++] = xstrdup(line);
	char tilde[PATH_CAP];
	path_tilde(d->path, tilde, sizeof tilde);
	SDL_snprintf(line, sizeof line, "File: %s", tilde);
	rows[count++] = xstrdup(line);
	ui_choose("Document properties", rows, count, nothing_chosen);
	for (int i = 0; i < count; i++) free(rows[i]);
}

/* ---- whole pages ---- */

static int chosen_page(const Doc *d) { return app.mode == MODE_PAGES ? pages_selected() : view_page(d); }

enum { OP_TURN, OP_DELETE, OP_EARLIER, OP_LATER };
static void page_op(int op)
{
	Doc *d = ready();
	if (!d) return;
	int page = chosen_page(d);
	if (op == OP_DELETE && d->npages < 2) { app_toast("The only page cannot be removed"); return; }
	if ((op == OP_EARLIER && page == 0) || (op == OP_LATER && page == d->npages - 1)) return;
	/* there is no undo: ask by having it pressed twice */
	static const Doc *armed_doc; static int armed_page; static double armed_until;
	if (op == OP_DELETE && (armed_doc != d || armed_page != page || app.now > armed_until)) {
		armed_doc = d; armed_page = page; armed_until = app.now + 4;
		app_toast("Delete page %d? Press Delete again", page + 1);
		app.toast_until = armed_until;
		return;
	}
	pdf_document *pdf = editable(d, FZ_PERMISSION_EDIT);
	if (!pdf) return;
	int to = op == OP_EARLIER ? page - 1 : op == OP_LATER ? page + 1 : page;
	SDL_LockMutex(d->lock);
	bool ok = op == OP_TURN ? edit_page_turn(main_ctx, pdf, page, 90) : op == OP_DELETE ? edit_page_delete(main_ctx, pdf, page) : edit_page_move(main_ctx, pdf, page, to);
	SDL_UnlockMutex(d->lock);
	armed_doc = NULL;
	rewrite = op == OP_DELETE;
	static const char *const done[] = {"Page turned", "Page deleted", "Page moved", "Page moved"};
	save_edit(d, pdf, ok, done[op]);
	rewrite = false;
	pages_select(op == OP_DELETE ? MIN(page, d->npages - 2) : to);
}
static void c_turn_page(int n, char c) { APP; page_op(OP_TURN); }
static void c_delete_page(int n, char c) { APP; page_op(OP_DELETE); }
static void c_page_earlier(int n, char c) { APP; page_op(OP_EARLIER); }
static void c_page_later(int n, char c) { APP; page_op(OP_LATER); }

/* ---- adding the pages of another PDF ---- */

static struct { char **paths; int n; bool from_sheet; } others;

static bool is_pdf_name(const char *path)
{
	size_t n = strlen(path);
	return n > 4 && !SDL_strcasecmp(path + n - 4, ".pdf");
}

static void add_other(const char *path)
{
	if (others.n >= 200 || !is_pdf_name(path) || !plat_stat(path, NULL, NULL, NULL)) return;
	for (int i = 0; i < others.n; i++) if (!strcmp(others.paths[i], path)) return;
	others.paths = xrealloc(others.paths, (size_t)(others.n + 1) * sizeof *others.paths);
	others.paths[others.n++] = xstrdup(path);
}

static void other_chosen(const char *text, int choice)
{
	(void)text;
	Doc *d = ready();
	if (!d || d != asked_for.doc || choice < 0 || choice >= others.n) return;
	pdf_document *pdf = editable(d, FZ_PERMISSION_EDIT);
	if (!pdf) return;
	char error[256] = "";
	SDL_LockMutex(d->lock);
	int added = edit_insert(main_ctx, pdf, asked_for.page + 1, others.paths[choice], error, sizeof error);
	SDL_UnlockMutex(d->lock);
	save_edit(d, pdf, added > 0, "Pages added");
	if (added < 0) app_toast("Not added: %s", error);
	if (others.from_sheet) { pages_open(false); pages_select(asked_for.page + 1); set_mode(MODE_PAGES); }
}

static void c_add_pdf(int n, char c)
{
	DOC;
	if (!d->pdf) { app_toast("Only PDF files can be changed"); return; }
	for (int i = 0; i < others.n; i++) free(others.paths[i]);
	others.n = 0;
	for (int i = 0; i < app.ndocs; i++) if (app.docs[i] != d) add_other(app.docs[i]->path);
	for (int i = 0; i < nhist; i++) if (strcmp(hist[i].path, d->path)) add_other(hist[i].path);
	if (!others.n) { app_toast("Open the other PDF first, then add it here"); return; }
	asked_for.doc = d; asked_for.page = chosen_page(d);
	others.from_sheet = app.mode == MODE_PAGES;
	char **names = xcalloc((size_t)others.n, sizeof *names), line[PATH_CAP], hint[64];
	for (int i = 0; i < others.n; i++) { path_tilde(others.paths[i], line, sizeof line); names[i] = xstrdup(line); }
	SDL_snprintf(hint, sizeof hint, "Add which PDF after page %d?", asked_for.page + 1);
	ui_choose(hint, names, others.n, other_chosen);
	for (int i = 0; i < others.n; i++) free(names[i]);
	free(names);
}

/* ---- a page as a picture ---- */

static void c_export_image(int n, char c)
{
	DOC;
	SDL_LockMutex(d->lock);
	bool allowed = fz_has_permission(main_ctx, d->fz, FZ_PERMISSION_COPY);
	SDL_UnlockMutex(d->lock);
	if (!allowed) { app_toast("This document does not allow copying"); return; }
	int page = chosen_page(d);
	const char *dot = strrchr(path_base(d->path), '.');
	int stem = dot ? (int)(dot - d->path) : (int)strlen(d->path);
	char out[PATH_CAP + 48];
	SDL_snprintf(out, sizeof out, "%.*s-page-%d.png", stem, d->path, page + 1);
	for (int i = 2; plat_stat(out, NULL, NULL, NULL) && i < 1000; i++) SDL_snprintf(out, sizeof out, "%.*s-page-%d-%d.png", stem, d->path, page + 1, i);
	fz_page *pg = NULL; fz_pixmap *pix = NULL;
	bool ok = false;
	fz_var(pg); fz_var(pix); fz_var(ok);
	SDL_LockMutex(d->lock);
	fz_try(main_ctx) {
		pg = fz_load_page(main_ctx, d->fz, page);
		fz_rect r = fz_bound_page(main_ctx, pg);
		/* 200 dots an inch, within reason */
		float k = MIN(200.f / 72, 6000 / MAX(MAX(r.x1 - r.x0, r.y1 - r.y0), 1.f));
		pix = fz_new_pixmap_from_page(main_ctx, pg, fz_scale(k, k), fz_device_rgb(main_ctx), 0);
		if (!plat_stat(out, NULL, NULL, NULL)) { fz_save_pixmap_as_png(main_ctx, pix, out); ok = true; }
	}
	fz_always(main_ctx) { fz_drop_pixmap(main_ctx, pix); fz_drop_page(main_ctx, pg); }
	fz_catch(main_ctx) { fz_ignore_error(main_ctx); ok = false; }
	SDL_UnlockMutex(d->lock);
	if (ok) app_toast("Saved %s", path_base(out)); else app_toast("The picture could not be saved");
}

/* ---- the sheet of pages, presenting, reading pictures ---- */

static void c_thumbnails(int n, char c)
{
	DOC;
	if (pages_peeking()) { pages_pin(); return; }
	if (app.mode == MODE_PAGES) { set_mode(MODE_NORMAL); return; }
	if (app.present) return;
	d->has_sel = false;
	pages_open(false);
	set_mode(MODE_PAGES);
}

void app_peek_pages(bool on)
{
	if (!on) { if (pages_peeking()) set_mode(MODE_NORMAL); return; }
	if (app.mode != MODE_NORMAL || app.present || !ready()) return;
	pages_open(true);
	set_mode(MODE_PAGES);
	app_tour_saw("@page");
}

static struct { int fit, spread, page; double scale, x; Pos at; } unpresented;
void app_end_present(void)
{
	Doc *d = ready();
	if (!app.present) return;
	app.present = false;
	app.dirty = true;
	SDL_SetWindowFullscreen(app.win, app.fullscreen);
	if (!d) return;
	if (unpresented.spread) { d->spread = unpresented.spread; view_layout(d, false); }
	bool stayed = app.present_page == unpresented.page;
	view_restore(d, unpresented.fit, unpresented.scale, unpresented.x, stayed ? unpresented.at : (Pos){app.present_page, 0});
}

static void c_present(int n, char c)
{
	DOC;
	if (app.present) { app_end_present(); return; }
	int page = chosen_page(d);
	set_mode(MODE_NORMAL);
	unpresented.fit = d->fit; unpresented.spread = d->spread; unpresented.page = page;
	unpresented.scale = d->ts; unpresented.x = d->tx; unpresented.at = view_pos(d);
	if (d->spread) { d->spread = 0; view_layout(d, false); }
	d->has_sel = false; app.hover_uri[0] = 0; app.bar_until = 0;
	app.present = true; app.present_page = page;
	SDL_SetWindowFullscreen(app.win, true);
	view_present(d, page);
}

static void present_step(Doc *d, int by) { view_present(d, app.present_page + by); app.dirty = true; }

/* False for keys presenting has no use for. */
static bool present_key(Doc *d, const SDL_KeyboardEvent *k)
{
	if (k->mod & (MOD_PRIMARY | SDL_KMOD_ALT)) return false;
	switch (k->key) {
	case SDLK_SPACE: present_step(d, k->mod & SDL_KMOD_SHIFT ? -1 : 1); return true;
	case SDLK_RIGHT: case SDLK_DOWN: case SDLK_PAGEDOWN: case SDLK_RETURN: case SDLK_J: case SDLK_L: case SDLK_N: present_step(d, 1); return true;
	case SDLK_LEFT: case SDLK_UP: case SDLK_PAGEUP: case SDLK_BACKSPACE: case SDLK_K: case SDLK_H: present_step(d, -1); return true;
	case SDLK_HOME: present_step(d, -d->npages); return true;
	case SDLK_END: present_step(d, d->npages); return true;
	case SDLK_ESCAPE: case SDLK_Q: case SDLK_P: case SDLK_F11: c_present(0, 0); return true;
	default: return true; /* nothing else moves while presenting */
	}
}

static void c_recognise(int n, char c)
{
	APP;
	bool on = !doc_recognising();
	if (!doc_recognise(on)) { app_toast("This build cannot recognise text"); return; }
	/* read again: the pages so far have no text, or too much */
	for (int i = 0; i < app.ndocs; i++) {
		Doc *d = app.docs[i];
		if (d->state != DOC_READY || d->saved) continue;
		d->saved = on ? "Reading the text in scanned pages" : "Scanned pages are pictures again";
		doc_unref(doc_open(d->path, d->password, d), main_ctx);
	}
	app_toast(on ? "Reading the text in scanned pages" : "Scanned pages are pictures again");
}

/* ---- TeX: from the page to the source, and back ---- */

/* The name comes out of a file that came with the PDF: it must name a real
 * file, and only an ordinary one is handed on. */
static void open_source(const Doc *d, const char *file, int line)
{
	char path[PATH_CAP + 8];
	if (!plat_is_absolute(file)) SDL_snprintf(path, sizeof path, "%.*s%s", (int)(path_base(d->path) - d->path), d->path, file);
	else SDL_strlcpy(path, file, sizeof path);
	if (!plat_is_file(path)) { app_toast("No such source file: %s", path_base(path)); return; }
#ifdef _WIN32
	if (cfg.editor && !script_safe(path)) { app_toast("This file's path cannot be passed to the editor"); return; }
#endif
	if (!cfg.editor) {
		char where[PATH_CAP + 32];
		SDL_snprintf(where, sizeof where, "%s:%d", path, line);
		SDL_SetClipboardText(where);
		app_toast("%s line %d, copied", path_base(path), line);
		return;
	}
	/* no shell: the file's name is one argument, whatever is in it */
	char *words = xstrdup(cfg.editor), *args[34], *save = NULL;
	int n = 0;
	for (char *w = SDL_strtok_r(words, " ", &save); w && n < 32; w = SDL_strtok_r(NULL, " ", &save)) {
		char out[PATH_CAP + 64];
		size_t len = 0;
		for (const char *p = w; *p && len + 1 < sizeof out;) {
			if (p[0] == '%' && p[1] == 'f') { len += SDL_strlcpy(out + len, path, sizeof out - len); p += 2; }
			else if (p[0] == '%' && p[1] == 'l') { len += (size_t)SDL_snprintf(out + len, sizeof out - len, "%d", line); p += 2; }
			else out[len++] = *p++;
			len = MIN(len, sizeof out - 1);
		}
		out[len] = 0;
		args[n++] = xstrdup(out);
	}
	args[n] = NULL;
	SDL_PropertiesID props = SDL_CreateProperties();
	SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
	SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
	SDL_Process *p = n ? SDL_CreateProcessWithProperties(props) : NULL;
	if (!p) app_toast("Could not start the editor");
	else app_toast("%s line %d", path_base(path), line);
	SDL_DestroyProcess(p);
	SDL_DestroyProperties(props);
	for (int i = 0; i < n; i++) free(args[i]);
	free(words);
}

static void source_at(Doc *d, float x, float y)
{
	int page, line; float px, py;
	char file[PATH_CAP];
	if (!view_hit(d, x, y, &page, &px, &py)) return;
	if (synctex_inverse(main_ctx, d->path, page, px, py, file, sizeof file, &line)) open_source(d, file, line);
	else app_toast("No SyncTeX information for this spot");
}
static void c_edit_source(int n, char c)
{
	DOC;
	float x = vw / 2.f, y = vh / 3.f;
	TextPos lo, hi;
	if (d->has_sel) sel_range(d, &lo, &hi);
	if (d->has_sel && d->pages[lo.page].text && lo.ch < d->pages[lo.page].text->n) { /* where the selection starts */
		Rect r = view_on_screen(d, lo.page, char_rect(d->pages[lo.page].text, lo.ch));
		x = (r.x0 + r.x1) / 2; y = (r.y0 + r.y1) / 2;
	}
	source_at(d, x, y);
}

/* A request to show a line, waiting for its document to open. */
static struct { char pdf[PATH_CAP], file[PATH_CAP]; int line; } wanted;

void app_forward(const char *pdf, const char *file, int line)
{
	SDL_strlcpy(wanted.pdf, pdf, sizeof wanted.pdf);
	SDL_strlcpy(wanted.file, file, sizeof wanted.file);
	wanted.line = line;
}

static void request_path(char *out, size_t cap)
{
	char dir[PATH_CAP];
	plat_dir("XDG_STATE_HOME", ".local/state", dir, sizeof dir);
	plat_mkdirs(dir);
	SDL_snprintf(out, cap, "%s/forward", dir);
}

/* The request is a file that whichever window has the PDF takes away. */
bool app_forward_send(const char *pdf, const char *file, int line)
{
	char path[PATH_CAP + 16], tmp[PATH_CAP], text[2 * PATH_CAP + 32];
	request_path(path, sizeof path);
	int n = SDL_snprintf(text, sizeof text, "%s\n%d\n%s\n", pdf, line, file);
	if (!plat_temp_beside(path, tmp, sizeof tmp)) return false;
	if (!SDL_SaveFile(tmp, text, (size_t)n) || !plat_replace(tmp, path)) { SDL_RemovePath(tmp); return false; }
	for (int i = 0; i < 25; i++) {
		SDL_Delay(100);
		if (!plat_stat(path, NULL, NULL, NULL)) return true;
	}
	SDL_RemovePath(path);
	return false;
}

static void take_request(void)
{
	static char path[PATH_CAP + 16];
	if (!*path) request_path(path, sizeof path);
	if (!plat_stat(path, NULL, NULL, NULL)) return;
	size_t n = 0;
	char *text = SDL_LoadFile(path, &n), *save = NULL;
	char *pdf = text ? SDL_strtok_r(text, "\n", &save) : NULL, *line = pdf ? SDL_strtok_r(NULL, "\n", &save) : NULL, *file = line ? SDL_strtok_r(NULL, "\n", &save) : NULL;
	for (int i = 0; file && i < app.ndocs; i++) {
		if (strcmp(app.docs[i]->path, pdf)) continue;
		SDL_RemovePath(path);
		app_forward(pdf, file, atoi(line));
		app_focus(i);
		SDL_RaiseWindow(app.win);
		break;
	}
	SDL_free(text);
}

static void show_wanted(void)
{
	Doc *d = ready();
	if (!wanted.line || !d || strcmp(d->path, wanted.pdf)) return;
	int page; Rect r;
	if (synctex_forward(main_ctx, d->path, wanted.file, wanted.line, &page, &r) && page >= 0 && page < d->npages) {
		set_mode(MODE_NORMAL);
		view_push_jump(d);
		if (app.present) view_present(d, page); else view_reveal(d, page, r);
		app.flash_doc = d; app.flash_page = page; app.flash = r; app.flash_until = app.now + 2;
		app_toast("Line %d of %s", wanted.line, path_base(wanted.file));
	} else app_toast("No SyncTeX information for that line");
	wanted.line = 0;
}

static void c_hints(int n, char c)
{
	DOC;
	ui_hints_build(d);
	if (!ui_hint_count()) { app_toast("No links on screen"); return; }
	app.hint[0] = 0;
	set_mode(MODE_HINTS);
}

static void c_files(int n, char c) { APP; ui_find(FIND_FILES); }
static void c_tabs(int n, char c) { APP; ui_find(FIND_TABS); }
static void c_toc(int n, char c) { DOC; if (d->ntoc) ui_find(FIND_TOC); else app_toast("This document has no contents list"); }
static void c_commands(int n, char c) { APP; ui_find(FIND_COMMANDS); }
static void c_next_tab(int n, char c) { APP; if (app.ndocs) app_focus(n ? n - 1 : (app.cur + 1) % app.ndocs); }
static void c_prev_tab(int n, char c) { APP; if (app.ndocs) app_focus((app.cur - N % app.ndocs + app.ndocs) % app.ndocs); }
static void c_close_tab(int n, char c) { APP; app_close_tab(app.cur); }
static void c_reopen(int n, char c)
{
	APP;
	if (!nclosed) { app_toast("No closed tab to bring back"); return; }
	char *p = closed[--nclosed].path;
	app_open(p, true);
	free(p);
}
static void c_reload(int n, char c)
{
	DOC;
	plat_stat(d->path, &d->mtime, &d->size, NULL);
	doc_unref(doc_open(d->path, d->password, d), main_ctx);
}
static void c_toolbar(int n, char c)
{
	APP;
	static const char *const names[] = {"Toolbar: when needed", "Toolbar: always", "Toolbar: hidden"};
	cfg.toolbar = (cfg.toolbar + 1) % 3;
	Doc *d = ready();
	if (d) view_resize(d);
	show_bar(2.5);
	app_toast("%s", names[cfg.toolbar]);
}
static void c_help(int n, char c) { APP; ui_help_reset(); set_mode(MODE_HELP); }
static void c_about(int n, char c) { APP; ui_help_reset(); ui_about(true); set_mode(MODE_HELP); }
void app_set_bar(int bar)
{
	app.bar = hist_ui_bar = bar;
	Doc *d = ready();
	if (d) view_resize(d);
	show_bar(2.5);
	app.dirty = true;
}
static void c_move_bar(int n, char c) { APP; app_set_bar((app.bar + 1) % 4); }
static void c_bar_bottom(int n, char c) { APP; app_set_bar(BAR_BOTTOM); }
static void c_bar_top(int n, char c) { APP; app_set_bar(BAR_TOP); }
static void c_bar_left(int n, char c) { APP; app_set_bar(BAR_LEFT); }
static void c_bar_right(int n, char c) { APP; app_set_bar(BAR_RIGHT); }
static void c_minimize(int n, char c) { APP; SDL_MinimizeWindow(app.win); }
static void c_maximize(int n, char c)
{
	APP;
	if (SDL_GetWindowFlags(app.win) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(app.win); else SDL_MaximizeWindow(app.win);
}
static void c_quit(int n, char c) { APP; app.quit = true; }

const char *const group_names[] = {"Move", "Jump", "Search and select", "View", "Files"};
const int ngroups = COUNT(group_names);
enum { G_MOVE, G_JUMP, G_FIND, G_VIEW, G_FILE };

const Command commands[] = {
	{"scroll-down", "Scroll down", c_down, G_MOVE, false},
	{"scroll-up", "Scroll up", c_up, G_MOVE, false},
	{"scroll-left", "Scroll left", c_left, G_MOVE, false},
	{"scroll-right", "Scroll right", c_right, G_MOVE, false},
	{"half-down", "Half a screen down", c_half_down, G_MOVE, false},
	{"half-up", "Half a screen up", c_half_up, G_MOVE, false},
	{"screen-down", "One screen down", c_full_down, G_MOVE, false},
	{"screen-up", "One screen up", c_full_up, G_MOVE, false},
	{"next-page", "Next page", c_next_page, G_MOVE, false},
	{"previous-page", "Previous page", c_prev_page, G_MOVE, false},
	{"left-edge", "Left edge", c_left_edge, G_MOVE, false},
	{"right-edge", "Right edge", c_right_edge, G_MOVE, false},
	{"first-page", "First page, or page {n}", c_first, G_JUMP, true},
	{"last-page", "End, or page {n}", c_last, G_JUMP, true},
	{"percent", "Go to {n} percent", c_percent, G_JUMP, false},
	{"next-section", "Next section", c_next_section, G_JUMP, true},
	{"previous-section", "Previous section", c_prev_section, G_JUMP, true},
	{"contents", "Find in contents", c_toc, G_JUMP, true},
	{"back", "Back to where you were", c_back, G_JUMP, true},
	{"forward", "Forward again", c_forward, G_JUMP, true},
	{"mark", "Set a mark", c_mark, G_JUMP, false},
	{"go-to-mark", "Go to a mark", c_to_mark, G_JUMP, false},
	{"follow-link", "Follow a link, field or note by letters", c_hints, G_JUMP, true},
	{"search", "Search", c_search, G_FIND, true},
	{"search-back", "Search backwards", c_search_back, G_FIND, true},
	{"next-match", "Next match", c_next_hit, G_FIND, false},
	{"previous-match", "Previous match", c_prev_hit, G_FIND, false},
	{"clear", "Clear search and selection", c_clear, G_FIND, true},
	{"select", "Select text with Vim motions", c_visual, G_FIND, true},
	{"select-lines", "Select whole lines", c_visual_line, G_FIND, true},
	{"copy", "Copy the selection", c_copy, G_FIND, true},
	{"highlight", "Highlight the selection, or take it away", c_highlight, G_FIND, true},
	{"underline", "Underline the selection", c_underline, G_FIND, true},
	{"strike-out", "Strike out the selection", c_strike, G_FIND, true},
	{"note", "Write a note on the selection", c_note, G_FIND, true},
	{"search-selection", "Search for the selection", c_search_selection, G_FIND, false},
	{"zoom-in", "Zoom in", c_zoom_in, G_VIEW, true},
	{"zoom-out", "Zoom out", c_zoom_out, G_VIEW, true},
	{"zoom-reset", "Zoom to 100%, or {n}%", c_zoom_100, G_VIEW, true},
	{"fit-width", "Fit width", c_fit_width, G_VIEW, true},
	{"fit-page", "Fit page", c_fit_page, G_VIEW, true},
	{"fit-text", "Fit text, hiding margins", c_fit_content, G_VIEW, true},
	{"invert", "Switch dark and light pages", c_invert, G_VIEW, true},
	{"photos", "Photos keep their colours", c_images, G_VIEW, true},
	{"two-pages", "One or two pages across", c_spread, G_VIEW, true},
	{"rotate", "Rotate", c_rotate, G_VIEW, true},
	{"fullscreen", "Fullscreen", c_fullscreen, G_VIEW, true},
	{"theme-cycle", "Theme: automatic, light or dark, in turn", c_theme_cycle, G_VIEW, true},
	{"next-colours", "Theme: the next colours", c_next_colours, G_VIEW, true},
	{"move-bar", "Move the bar to the next edge", c_move_bar, G_VIEW, true},
	{"next-style", "Style: the next one", c_next_style, G_VIEW, true},
	{"theme-auto", "Theme: follow the desktop", c_theme_auto, G_VIEW, true},
	{"theme-light", "Theme: light", c_theme_light, G_VIEW, true},
	{"theme-dark", "Theme: dark", c_theme_dark, G_VIEW, true},
	{"toolbar", "Toolbar: when needed, always or never", c_toolbar, G_VIEW, true},
	{"theme-solarized-light", "Theme: Solarized light", c_solarized_light, G_VIEW, false},
	{"theme-solarized-dark", "Theme: Solarized dark", c_solarized_dark, G_VIEW, false},
	{"theme-default", "Theme: the default colours", c_default, G_VIEW, true},
	{"theme-solarized", "Theme: Solarized", c_solarized, G_VIEW, true},
	{"theme-gruvbox", "Theme: Gruvbox", c_gruvbox, G_VIEW, true},
	{"theme-kanagawa", "Theme: Kanagawa", c_kanagawa, G_VIEW, true},
	{"theme-rose-pine", "Theme: Rosé Pine", c_rose_pine, G_VIEW, true},
	{"edit-toolbar", "Components: what the bar and the menu hold", c_edit_toolbar, G_VIEW, true},
	{"style-glass", "Style: liquid glass", c_style_glass, G_VIEW, true},
	{"style-ukiyo-e", "Style: ukiyo-e, a woodblock print", c_style_ukiyoe, G_VIEW, true},
	{"style-book", "Style: a book on a desk", c_style_book, G_VIEW, true},
	{"mute", "Sound of turning pages, on or off", c_mute, G_VIEW, true},
	{"celebrate", "Celebrate, as finishing a book does", c_celebrate, G_VIEW, true},
	{"dictionary", "Show or hide the meanings of selected words", c_dictionary, G_VIEW, true},
	{"wiktionary", "Look the selected word up on Wiktionary", c_wiktionary, G_FIND, true},
	{"webster", "Dictionary: Merriam-Webster or the built-in one", c_webster, G_FIND, true},
	{"webster-key", "Add, change or remove your Merriam-Webster key", c_webster_key, G_FIND, true},
	{"tutorial", "Take the tour, or leave it", c_tour, G_VIEW, true},
	{"tutorial-next", "Tour: the next step", c_tour_next, G_VIEW, true},
	{"tutorial-back", "Tour: the step before", c_tour_back, G_VIEW, true},
	{"bar-bottom", "Put the bar at the bottom", c_bar_bottom, G_VIEW, true},
	{"bar-top", "Put the bar at the top", c_bar_top, G_VIEW, true},
	{"bar-left", "Put the bar on the left", c_bar_left, G_VIEW, true},
	{"bar-right", "Put the bar on the right", c_bar_right, G_VIEW, true},
	{"open", "Find and open a file", c_files, G_FILE, true},
	{"tabs", "Find an open tab", c_tabs, G_FILE, true},
	{"commands", "Run a command, or go to a page", c_commands, G_FILE, false},
	{"next-tab", "Next tab, or tab {n}", c_next_tab, G_FILE, false},
	{"previous-tab", "Previous tab", c_prev_tab, G_FILE, false},
	{"close-tab", "Close tab", c_close_tab, G_FILE, true},
	{"reopen-tab", "Reopen the closed tab", c_reopen, G_FILE, true},
	{"reload", "Reload from disk", c_reload, G_FILE, true},
	{"print", "Print", c_print, G_FILE, true},
	{"printer", "Choose the printer", c_printer, G_FILE, true},
	{"thumbnails", "Pictures of the pages", c_thumbnails, G_JUMP, true},
	{"present", "Present: one page, full screen", c_present, G_VIEW, true},
	{"recognize-text", "Read the text in scanned pages", c_recognise, G_FIND, true},
	{"edit-source", "Open the TeX source here (SyncTeX)", c_edit_source, G_JUMP, true},
	{"turn-page", "Turn the page round, and save", c_turn_page, G_FILE, true},
	{"delete-page", "Delete the page", c_delete_page, G_FILE, true},
	{"move-page-earlier", "Move the page earlier", c_page_earlier, G_FILE, true},
	{"move-page-later", "Move the page later", c_page_later, G_FILE, true},
	{"add-pdf", "Add the pages of another PDF", c_add_pdf, G_FILE, true},
	{"export-image", "Save the page as a picture", c_export_image, G_FILE, true},
	{"properties", "Document properties", c_properties, G_FILE, true},
	{"help", "Show all keys", c_help, G_FILE, true},
	{"about", "About pagemoth", c_about, G_FILE, true},
	{"minimize", "Minimize the window", c_minimize, G_FILE, true},
	{"maximize", "Maximize or restore the window", c_maximize, G_FILE, true},
	{"quit", "Quit", c_quit, G_FILE, true},
};
const int ncommands = COUNT(commands);

const Command *cmd_find(const char *name)
{
	/* commands of before, for configs that still bind them */
	static const char *const was[][2] = {{"theme-sepia", "theme-light"}, {"theme-mint", "theme-light"},
		{"theme-nord", "theme-dark"}, {"theme-black", "theme-dark"}, {"theme-rose", "theme-rose-pine"}};
	for (int i = 0; i < COUNT(was); i++) if (!strcmp(name, was[i][0])) name = was[i][1];
	for (int i = 0; i < ncommands; i++) if (!strcmp(commands[i].name, name)) return &commands[i];
	return NULL;
}

void cmd_run(const Command *c, int count, char arg)
{
	int step = app.tour;
	bool there = app_tour_there(step - 1); /* before the command changes the bar */
	c->fn(count, arg);
	app.dirty = true;
	/* doing what the card says moves the tour on */
	if (step && app.tour == step && tour_done_by(step - 1, c->name, count, there)) app_tour_step(step + 1);
}

/* ---- bindings ---- */

static const char *const defaults[][2] = {
	{"j", "scroll-down"}, {"<Down>", "scroll-down"}, {"<C-e>", "scroll-down"},
	{"k", "scroll-up"}, {"<Up>", "scroll-up"}, {"<C-y>", "scroll-up"},
	{"h", "scroll-left"}, {"<Left>", "scroll-left"}, {"l", "scroll-right"}, {"<Right>", "scroll-right"},
	{"d", "half-down"}, {"<C-d>", "half-down"}, {"u", "half-up"}, {"<C-u>", "half-up"},
	{"<Space>", "screen-down"}, {"<C-f>", "screen-down"}, {"<PageDown>", "screen-down"},
	{"<S-Space>", "screen-up"}, {"<C-b>", "screen-up"}, {"<PageUp>", "screen-up"},
	{"J", "next-page"}, {"K", "previous-page"}, {"0", "left-edge"}, {"^", "left-edge"}, {"$", "right-edge"},
	{"gg", "first-page"}, {"<Home>", "first-page"}, {"G", "last-page"}, {"<End>", "last-page"}, {"%", "percent"},
	{"]]", "next-section"}, {"[[", "previous-section"}, {"t", "contents"},
	{"<C-o>", "back"}, {"<A-Left>", "back"}, {"<BS>", "back"}, {"<C-i>", "forward"}, {"<Tab>", "forward"}, {"<A-Right>", "forward"},
	{"m{a-z}", "mark"}, {"'{a-z}", "go-to-mark"}, {"`{a-z}", "go-to-mark"}, {"f", "follow-link"},
	{"/", "search"}, {"?", "search-back"}, {"n", "next-match"}, {"N", "previous-match"}, {"<Esc>", "clear"},
	{"v", "select"}, {"V", "select-lines"}, {"y", "copy"}, {"<C-c>", "copy"}, {"H", "highlight"}, {"U", "underline"}, {"S", "strike-out"}, {"M", "note"}, {"*", "search-selection"},
	{"+", "zoom-in"}, {"=", "zoom-in"}, {"<C-=>", "zoom-in"}, {"<C-+>", "zoom-in"}, {"zi", "zoom-in"},
	{"-", "zoom-out"}, {"<C-->", "zoom-out"}, {"zo", "zoom-out"}, {"zz", "zoom-reset"}, {"<C-0>", "zoom-reset"},
	{"s", "fit-width"}, {"zw", "fit-width"}, {"a", "fit-page"}, {"zp", "fit-page"}, {"c", "fit-text"}, {"zc", "fit-text"},
	{"i", "invert"}, {"I", "photos"}, {"D", "two-pages"}, {"r", "rotate"}, {"<F11>", "fullscreen"}, {"<F9>", "toolbar"},
	{"o", "open"}, {"<C-p>", "open"}, {"b", "tabs"}, {":", "commands"},
	{"gt", "next-tab"}, {"<C-Tab>", "next-tab"}, {"gT", "previous-tab"}, {"<C-S-Tab>", "previous-tab"},
	{"x", "close-tab"}, {"<C-w>", "close-tab"}, {"X", "reopen-tab"}, {"R", "reload"}, {"<F5>", "reload"}, {"p", "print"}, {"gi", "properties"},
	{"gb", "edit-toolbar"}, {"gh", "tutorial"}, {"gw", "wiktionary"}, {"g.", "tutorial-next"}, {"g,", "tutorial-back"}, {"T", "thumbnails"}, {"P", "present"}, {"go", "recognize-text"}, {"gs", "edit-source"},
	{"gr", "turn-page"}, {"gd", "delete-page"}, {"g<", "move-page-earlier"}, {"g>", "move-page-later"}, {"ga", "add-pdf"}, {"ge", "export-image"},
	{"g?", "help"}, {"<F1>", "help"}, {"q", "quit"}, {"ZZ", "quit"}, {"<C-q>", "quit"},
};

bool bind_remove(const char *keys)
{
	for (int i = 0; i < nbinds; i++) if (!strcmp(binds[i].keys, keys)) {
		free(binds[i].keys);
		memmove(binds + i, binds + i + 1, (size_t)(--nbinds - i) * sizeof *binds);
		return true;
	}
	return false;
}

/* The length of the key that starts s: <C-d> is one key, a lone < is too. */
static size_t key_len(const char *s)
{
	const char *end = *s == '<' && s[1] ? strchr(s + 2, '>') : NULL;
	return end ? (size_t)(end - s) + 1 : 1;
}

static bool keys_overlap(const char *a, const char *b) /* one starts with the other, key by key */
{
	while (*a && *b) {
		size_t n = key_len(a);
		if (n != key_len(b) || strncmp(a, b, n)) return false;
		a += n; b += n;
	}
	return true;
}

const char *bind_error(const char *keys, const char *command)
{
	const Command *c = cmd_find(command);
	if (!*keys || strlen(keys) >= sizeof app.pending) return "bad key";
	if (!c) return "unknown command";
	bind_remove(keys);
	/* A mapping that starts another one would make it unreachable: newest wins. */
	for (int i = 0; i < nbinds; i++) {
		if (keys_overlap(keys, binds[i].keys)) { bind_remove(binds[i].keys); i--; }
	}
	Binding b = {xstrdup(keys), c};
	VEC_PUSH(binds, nbinds, cbinds, b);
	return NULL;
}

void binds_default(void)
{
	for (int i = 0; i < COUNT(defaults); i++) {
		Binding b = {xstrdup(defaults[i][0]), cmd_find(defaults[i][1])};
		SDL_assert(b.cmd);
		VEC_PUSH(binds, nbinds, cbinds, b);
	}
}

const char *binds_for(const Command *c, char *out, size_t cap)
{
	int n = 0;
	*out = 0;
	for (int i = 0; i < nbinds && n < 3; i++) if (binds[i].cmd == c) {
		if (n++) SDL_strlcat(out, "  ", cap);
		SDL_strlcat(out, binds[i].keys, cap);
	}
	return out;
}

/* Turns a key press into Vim notation: j, G, <C-d>, <S-Space>, <PageDown>. */
static bool key_token(const SDL_KeyboardEvent *k, char out[24], bool *plain)
{
	static const struct { SDL_Keycode key; const char *name; } special[] = {
		{SDLK_UP, "Up"}, {SDLK_DOWN, "Down"}, {SDLK_LEFT, "Left"}, {SDLK_RIGHT, "Right"}, {SDLK_PAGEUP, "PageUp"},
		{SDLK_PAGEDOWN, "PageDown"}, {SDLK_HOME, "Home"}, {SDLK_END, "End"}, {SDLK_SPACE, "Space"}, {SDLK_TAB, "Tab"},
		{SDLK_RETURN, "CR"}, {SDLK_KP_ENTER, "CR"}, {SDLK_ESCAPE, "Esc"}, {SDLK_BACKSPACE, "BS"}, {SDLK_DELETE, "Del"},
		{SDLK_INSERT, "Insert"}, {SDLK_F1, "F1"}, {SDLK_F2, "F2"}, {SDLK_F3, "F3"}, {SDLK_F4, "F4"}, {SDLK_F5, "F5"}, {SDLK_F6, "F6"},
		{SDLK_F7, "F7"}, {SDLK_F8, "F8"}, {SDLK_F9, "F9"}, {SDLK_F10, "F10"}, {SDLK_F11, "F11"}, {SDLK_F12, "F12"}};
	bool ctrl = k->mod & MOD_PRIMARY, alt = k->mod & SDL_KMOD_LALT, shift = k->mod & SDL_KMOD_SHIFT;
	const char *name = NULL;
	*plain = false;
	for (int i = 0; i < COUNT(special) && !name; i++) if (k->key == special[i].key) name = special[i].name;
	if (k->key == SDLK_LEFTBRACKET && ctrl) { name = "Esc"; ctrl = false; }
	if (name) {
		if (!ctrl && !alt && !shift) SDL_snprintf(out, 24, "<%s>", name);
		else SDL_snprintf(out, 24, "<%s%s%s%s>", ctrl ? "C-" : "", alt ? "A-" : "", shift ? "S-" : "", name);
		return true;
	}
	SDL_Keycode c = SDL_GetKeyFromScancode(k->scancode, k->mod & (SDL_KMOD_SHIFT | SDL_KMOD_CAPS | SDL_KMOD_MODE), false);
	if (c >= 0x80 || c <= 32) { /* a layout without Latin letters: use the key's position */
		static const char low[] = "abcdefghijklmnopqrstuvwxyz1234567890", up[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()";
		static const struct { SDL_Scancode s; char lo, hi; } rest[] = {{SDL_SCANCODE_MINUS, '-', '_'}, {SDL_SCANCODE_EQUALS, '=', '+'},
			{SDL_SCANCODE_LEFTBRACKET, '[', '{'}, {SDL_SCANCODE_RIGHTBRACKET, ']', '}'}, {SDL_SCANCODE_SEMICOLON, ';', ':'},
			{SDL_SCANCODE_APOSTROPHE, '\'', '"'}, {SDL_SCANCODE_GRAVE, '`', '~'}, {SDL_SCANCODE_COMMA, ',', '<'},
			{SDL_SCANCODE_PERIOD, '.', '>'}, {SDL_SCANCODE_SLASH, '/', '?'}};
		c = 0;
		if (k->scancode >= SDL_SCANCODE_A && k->scancode <= SDL_SCANCODE_0) c = (SDL_Keycode)(shift ? up : low)[k->scancode - SDL_SCANCODE_A];
		for (int i = 0; i < COUNT(rest); i++) if (rest[i].s == k->scancode) c = (SDL_Keycode)(shift ? rest[i].hi : rest[i].lo);
		if (!c) return false;
	}
	bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
	if (ctrl || alt) {
		if (letter) c |= 32;
		SDL_snprintf(out, 24, "<%s%s%s%c>", ctrl ? "C-" : "", alt ? "A-" : "", letter && shift ? "S-" : "", (char)c);
	} else {
		out[0] = (char)c; out[1] = 0;
		*plain = true;
	}
	return true;
}

static bool visual_key(Doc *d, const char *tok, bool plain)
{
	if (!plain || strlen(tok) != 1 || app.pending[0]) {
		static const char *const arrows[][2] = {{"<Left>", "h"}, {"<Right>", "l"}, {"<Up>", "k"}, {"<Down>", "j"}};
		for (int i = 0; i < 4; i++) if (!strcmp(tok, arrows[i][0])) return visual_key(d, arrows[i][1], true);
		if (strcmp(app.pending, "g") || strcmp(tok, "g")) return false;
	}
	char m = tok[0];
	if (m == 'o') { TextPos t = d->sel_a; d->sel_a = d->sel_b; d->sel_b = t; }
	else if (!strchr("hjklwbe0^$gG{}", m)) return false;
	if (m == 'g' && !app.pending[0]) { SDL_strlcpy(app.pending, "g", sizeof app.pending); return true; }
	if (m == '0' && app.count) return false;
	int n = MAX(1, app.count);
	app.count = 0; app.pending[0] = 0;
	if (m != 'o' && !sel_motion(d, &d->sel_b, m, n)) {
		/* the next page's text is still loading: bring that page closer */
		int p = CLAMP(d->sel_b.page + (strchr("jlwe}", m) ? 1 : -1), 0, d->npages - 1);
		view_goto(d, (Pos){p, strchr("jlwe}", m) ? -.3f : .6f}, false);
		return true;
	}
	const PageText *t = d->pages[d->sel_b.page].text;
	if (t && d->sel_b.ch < t->n) view_reveal(d, d->sel_b.page, char_rect(t, d->sel_b.ch));
	app.dirty = true;
	return true;
}

static void follow(Doc *d, const Link *l, int on)
{
	if (l->page == LINK_MARK) { if (l->uri) show_note(l->uri); return; }
	if (l->page == LINK_FIELD) { fill_field(d, on, l->r); return; }
	if (l->page >= 0) {
		const Page *p = &d->pages[l->page];
		view_push_jump(d);
		view_goto_y(d, view_anchor_y(d, l->page, d->rot ? 0 : CLAMP(l->y - p->oy, 0, p->h)));
		show_pill();
		return;
	}
	if (!l->uri) return;
	/* A PDF must not be able to launch anything but a browser or mail program. */
	if (!SDL_strncasecmp(l->uri, "https://", 8) || !SDL_strncasecmp(l->uri, "http://", 7) || !SDL_strncasecmp(l->uri, "mailto:", 7)) {
		if (!script_open_url(l->uri)) app_toast("Could not open the link");
	} else {
		app_toast("Blocked link: %s", l->uri);
	}
}

static void hint_key(Doc *d, const SDL_KeyboardEvent *k)
{
	size_t n = strlen(app.hint);
	bool partial = false;
	if (k->key == SDLK_BACKSPACE && n) { app.hint[n - 1] = 0; app.dirty = true; return; }
	if (k->key < 'a' || k->key > 'z' || n + 1 >= sizeof app.hint) { if (k->key < SDLK_CAPSLOCK) set_mode(MODE_NORMAL); return; }
	app.hint[n] = (char)k->key; app.hint[n + 1] = 0;
	app.dirty = true;
	const Link *l = ui_hint_match(app.hint, &partial);
	if (l) { int on = ui_hint_page(l); Link go = *l; char *uri = go.uri ? xstrdup(go.uri) : NULL; go.uri = uri; set_mode(MODE_NORMAL); follow(d, &go, on); free(uri); }
	else if (!partial) set_mode(MODE_NORMAL);
}

static void normal_key(const SDL_KeyboardEvent *k)
{
	char tok[24], cand[64];
	bool plain;
	if (!key_token(k, tok, &plain)) return;
	Doc *d = ready();
	if (cur_doc() && cur_doc()->state == DOC_LOCKED && !strcmp(tok, "<CR>")) { ui_find(FIND_PASSWORD); return; }
	if (app.mode == MODE_VISUAL && d && !k->repeat && !strcmp(tok, "<Esc>")) { c_clear(0, 0); return; }
	if (app.mode == MODE_VISUAL && d && visual_key(d, tok, plain)) return;
	if (plain && !app.pending[0] && tok[0] >= '0' && tok[0] <= '9' && (tok[0] != '0' || app.count)) {
		app.count = MIN(app.count * 10 + tok[0] - '0', 9999999);
		app.dirty = true;
		return;
	}
	SDL_snprintf(cand, sizeof cand, "%s%s", app.pending, tok);
	const Command *run = NULL;
	char arg = 0;
	bool prefix = false;
	size_t len = strlen(cand);
	for (int i = 0; i < nbinds; i++) {
		const char *b = binds[i].keys, *any = strstr(b, "{a-z}");
		if (!strcmp(b, cand) && !any) { run = binds[i].cmd; arg = 0; break; } /* exact beats {a-z} */
		if (run) continue;
		if (any && any != b) {
			size_t base = (size_t)(any - b);
			if (plain && len == base + 1 && !strncmp(b, cand, base)) { run = binds[i].cmd; arg = cand[base]; }
			prefix |= len <= base && !strncmp(b, cand, len);
		} else {
			prefix |= !strncmp(b, cand, len);
		}
	}
	if (run) {
		int count = app.count;
		app.pending[0] = 0; app.count = 0;
		static const struct { const char *name; float dx, dy; } held[] = {
			{"scroll-down", 0, 1}, {"scroll-up", 0, -1}, {"scroll-left", -1, 0}, {"scroll-right", 1, 0}};
		if (k->repeat) { /* key repeat is jerky: glide at constant speed instead */
			for (int i = 0; i < COUNT(held); i++) if (!strcmp(run->name, held[i].name)) {
				app.hold.code = k->scancode; app.hold.dx = held[i].dx; app.hold.dy = held[i].dy;
				app.dirty = true;
				return;
			}
			if (run->group != G_MOVE && strcmp(run->name, "zoom-in") && strcmp(run->name, "zoom-out") &&
				strcmp(run->name, "next-match") && strcmp(run->name, "previous-match")) return;
		}
		cmd_run(run, count, arg);
	} else if (prefix && len < sizeof app.pending) {
		SDL_strlcpy(app.pending, cand, sizeof app.pending);
	} else {
		app.pending[0] = 0; app.count = 0;
	}
	app.dirty = true;
}

/* ---- mouse ---- */

static struct {
	bool sel, pan, moved, fling, pan_was;
	bool touch, held, sheet; /* the pointer is a finger; a button is down on the finder or help */
	float x, y, last_y, from_x; double vel, last, flick_until, since; int clicks; Range word;
} ptr;
static struct { bool on; float dist; } pinch;

static void stop_selecting(void) { ptr.sel = false; }

static const Link *link_at(Doc *d, float x, float y)
{
	int page; float px, py;
	if (!view_hit(d, x, y, &page, &px, &py)) return NULL;
	const Page *p = &d->pages[page];
	for (int i = 0; i < p->nlinks; i++) if (rect_has(p->links[i].r, px, py)) return &p->links[i];
	return NULL;
}

static bool text_at(Doc *d, float x, float y, float slack, TextPos *out)
{
	int page; float px, py, dist;
	view_hit(d, x, y, &page, &px, &py);
	const PageText *t = d->pages[page].text;
	if (!t || !t->n) return false;
	*out = (TextPos){page, text_nearest(t, px, py, &dist)};
	return slack < 0 || dist * d->s <= slack;
}

static void set_cursor(SDL_SystemCursor kind)
{
	static SDL_Cursor *cache[SDL_SYSTEM_CURSOR_COUNT];
	static int now = -1;
	if ((int)kind == now) return;
	if (!cache[kind]) cache[kind] = SDL_CreateSystemCursor(kind);
	SDL_SetCursor(cache[kind]);
	now = (int)kind;
}

/* Dragging past the edge still reports. Not under a script, whose pointer is
 * not the real one: capturing lets the real one in. */
static void capture(bool on) { if (!script_active()) SDL_CaptureMouse(on); }

static void select_word(Doc *d, TextPos at, int clicks)
{
	const PageText *t = d->pages[at.page].text;
	if (clicks == 2) sel_word(t, at.ch, &ptr.word.a, &ptr.word.b);
	else sel_line(t, at.ch, &ptr.word.a, &ptr.word.b);
	d->sel_a = d->sel_b = at;
	d->sel_a.ch = ptr.word.a; d->sel_b.ch = ptr.word.b;
	d->has_sel = true;
}

/* Still being dragged out: not yet a word that was chosen. */
bool ptr_selecting(void) { return ptr.held && ptr.sel; }

/* A finger dragging the page: follow it, and remember how fast it goes. */
static void drag_page(Doc *d, float x, float y)
{
	double dt = CLAMP(app.now - ptr.last, .004, .1), v = (ptr.y - y) / dt;
	ptr.vel = app.now - ptr.last > .1 ? v * .5 : ptr.vel * .6 + v * .4;
	ptr.last = app.now;
	if (!book_turns(d)) view_scroll(d, ptr.x - x, ptr.y - y, true); /* a book's leaves are turned, below */
	ptr.x = x; ptr.y = y;
	show_pill();
}

static void mouse_move(float x, float y, bool finger)
{
	app.touch_input = finger;
	static int hovered = -1;
	app.mouse_x = x; app.mouse_y = y; app.mouse_in = true;
	if (!finger && !ptr.held) ui_pointer(x, y);
	SDL_ShowCursor();
	int over = w_hover(x, y);
	if (over != hovered) { hovered = over; app.dirty = true; }
	if (app.present) { app.bar_until = app.now + 2; app.dirty = true; return; }
	if (ptr.held && ptr.sheet) { /* drag the list in the finder or the help */
		if (!ptr.moved && fabsf(y - ptr.y) < 8 * dpi) return;
		ptr.moved = true;
		if (app.mode == MODE_FINDER) ui_find_drag(y - ptr.last_y);
		else if (app.mode == MODE_HELP) ui_help_scroll(ptr.last_y - y);
		else if (app.mode == MODE_PAGES) pages_scroll(ptr.last_y - y);
		ptr.last_y = y;
		return;
	}
	if (app.mode == MODE_FINDER) { ui_find_mouse(x, y, false, 0); set_cursor(over > 0 ? SDL_SYSTEM_CURSOR_POINTER : SDL_SYSTEM_CURSOR_DEFAULT); return; }
	if (app.mode == MODE_TOOLBAR) { ui_wiggle(); ui_edit_move(x, y); set_cursor(SDL_SYSTEM_CURSOR_DEFAULT); return; }
	Doc *d = ready();
	if (!d || app.mode == MODE_HELP || app.mode == MODE_PAGES) { set_cursor(over > 0 ? SDL_SYSTEM_CURSOR_POINTER : SDL_SYSTEM_CURSOR_DEFAULT); return; }
	bool dragging = ptr.sel || ptr.pan || app.drag_scrollbar;
	if (!dragging && !finger) show_bar(2);
	if (x > vw - 14 * dpi && !ptr.sel && !ptr.pan) show_pill();
	if (app.drag_scrollbar) {
		Rect bar = ui_scrollbar(d);
		float h = bar.y1 - bar.y0;
		double f = CLAMP((y - ptr.y) / MAX(vh - h, 1.f), 0, 1);
		view_goto_y(d, view_min_y(d) + f * (view_max_y(d) - view_min_y(d)));
		d->y = d->ty; d->vy = 0;
		show_pill();
		return;
	}
	if (ptr.pan) {
		/* stay under the finger, or the page jumps when the pinch ends */
		if (pinch.on) { ptr.x = x; ptr.y = y; ptr.last_y = y; ptr.last = app.now; return; }
		if (!ptr.moved && hypotf(x - ptr.x, y - ptr.y) < (ptr.touch ? 8 : 3) * dpi) return;
		ptr.moved = true;
		drag_page(d, x, y);
		return;
	}
	if (ptr.sel) {
		TextPos at;
		if (!ptr.moved && hypotf(x - ptr.x, y - ptr.y) < 3 * dpi) return;
		ptr.moved = true;
		if (!text_at(d, x, y, -1, &at)) return;
		d->has_sel = true;
		d->sel_b = at;
		if (ptr.clicks > 1) { /* extend by words or lines */
			const PageText *t = d->pages[at.page].text;
			int a, b;
			if (ptr.clicks == 2) sel_word(t, at.ch, &a, &b); else sel_line(t, at.ch, &a, &b);
			bool before = at.page < d->sel_a.page || (at.page == d->sel_a.page && at.ch < ptr.word.a);
			d->sel_a.ch = before ? ptr.word.b : ptr.word.a;
			d->sel_b.ch = before ? a : b;
		}
		app.dirty = true;
		return;
	}
	const Link *l = over < 0 ? link_at(d, x, y) : NULL;
	const char *uri = l && (l->page == LINK_WEB || l->page == LINK_MARK) ? l->uri : "";
	if (strncmp(uri, app.hover_uri, sizeof app.hover_uri - 1)) { SDL_strlcpy(app.hover_uri, uri, sizeof app.hover_uri); app.dirty = true; }
	TextPos t;
	if (l || over > 0) set_cursor(SDL_SYSTEM_CURSOR_POINTER);
	else if (over < 0 && x < vw - 10 * dpi && text_at(d, x, y, 6 * dpi, &t)) set_cursor(SDL_SYSTEM_CURSOR_TEXT);
	else set_cursor(SDL_SYSTEM_CURSOR_DEFAULT);
}

/* Some X servers report one press through two devices, which would turn every
 * click into a double click. Nobody presses twice within a few milliseconds. */
static bool echo;
static int count_clicks(const SDL_MouseButtonEvent *b, float x, float y)
{
	static double at; static float px, py; static int button, n;
	double t = (double)b->timestamp / 1e9, gap = t - at;
	bool same = b->button == button && hypotf(x - px, y - py) < 5 * dpi;
	echo = same && gap < .012;
	if (echo) return n;
	n = same && gap < .4 ? n % 3 + 1 : 1;
	at = t; px = x; py = y; button = b->button;
	return n;
}

static void mouse_down(const SDL_MouseButtonEvent *b, float x, float y)
{
	int clicks = count_clicks(b, x, y);
	if (echo) return;
	cheer_stop();
	ptr.fling = false; ptr.vel = 0;
	ptr.touch = app.touch_input = b->which == SDL_TOUCH_MOUSEID;
	ptr.from_x = x;
	ptr.x = x; ptr.y = ptr.last_y = y; ptr.moved = false; ptr.clicks = clicks;
	ptr.since = ptr.last = app.now;
	app.mouse_x = x; app.mouse_y = y; app.mouse_in = true;
	if (app.present) {
		Doc *d = ready();
		if (w_press(x, y) || !d) return;
		/* the right button, or a tap near the left edge, goes back */
		if (b->button == SDL_BUTTON_LEFT) present_step(d, ptr.touch && x < vw / 3.f ? -1 : 1);
		else if (b->button == SDL_BUTTON_RIGHT) present_step(d, -1);
		if (ptr.touch) app.bar_until = app.now + 3;
		return;
	}
	if (app.mode == MODE_TOOLBAR) {
		if (b->button != SDL_BUTTON_LEFT) return;
		if (ui_edit_press(x, y)) ptr.held = true;
		else if (!w_press(x, y)) set_mode(MODE_NORMAL); /* a press beside it all ends it */
		return;
	}
	if (app.mode == MODE_PAGES) {
		if (b->button != SDL_BUTTON_LEFT) return;
		if (!w_press(x, y) && pages_peeking()) { set_mode(MODE_NORMAL); return; } /* a press beside a peek ends it */
		ptr.held = ptr.sheet = true; /* a finger may yet drag the list */
		return;
	}
	/* a press beside an open menu only closes it */
	if (ui_menu_open() && !ui_menu_has(x, y) && w_hover(x, y) < 0) { ui_menu_close(); return; }
	if (b->button == SDL_BUTTON_LEFT && w_press(x, y)) return; /* a button or a panel */
	if (app.mode == MODE_FINDER) {
		if (b->button != SDL_BUTTON_LEFT) return;
		ptr.held = ptr.sheet = true;
		return;
	}
	if (app.mode == MODE_HELP) { ptr.held = ptr.sheet = true; return; }
	if (app.mode == MODE_HINTS) { set_mode(MODE_NORMAL); return; }
	if (app.mode == MODE_SEARCH) app_search_done(true);
	int tab = ui_tab_at(x, y);
	if (tab >= 0) { if (b->button == SDL_BUTTON_MIDDLE) app_close_tab(tab); return; }
	Doc *d = ready();
	if (!d) return;
	if (b->button == SDL_BUTTON_X1) { cmd_run(cmd_find("back"), 0, 0); return; }
	if (b->button == SDL_BUTTON_X2) { cmd_run(cmd_find("forward"), 0, 0); return; }
	view_stop(d);
	if (b->button == SDL_BUTTON_MIDDLE) { ptr.pan = ptr.held = true; set_cursor(SDL_SYSTEM_CURSOR_MOVE); return; }
	if (b->button != SDL_BUTTON_LEFT) return;
	if (x > vw - 12 * dpi) {
		Rect bar = ui_scrollbar(d);
		if (y < bar.y0 || y > bar.y1) {
			double f = CLAMP((y - (bar.y1 - bar.y0) / 2) / MAX(vh - (bar.y1 - bar.y0), 1.f), 0, 1);
			view_push_jump(d);
			view_goto_y(d, view_min_y(d) + f * (view_max_y(d) - view_min_y(d)));
			ptr.y = (bar.y1 - bar.y0) / 2;
		} else ptr.y = y - bar.y0;
		app.drag_scrollbar = ptr.held = true;
		capture(true);
		return;
	}
	ptr.held = true;
	d->has_sel = d->sel_lines = d->sel_driven = false;
	if (app.mode == MODE_VISUAL) set_mode(MODE_NORMAL);
	TextPos at;
	/* A finger moves the page; holding it still selects (see app_step). */
	if (ptr.touch || !text_at(d, x, y, 24 * dpi, &at)) {
		ptr.pan = true;
		if (!ptr.touch) set_cursor(SDL_SYSTEM_CURSOR_MOVE);
	} else {
		ptr.sel = true;
		d->sel_a = d->sel_b = at;
		if (clicks >= 2) select_word(d, at, clicks);
	}
	capture(true);
	app.dirty = true;
}

static void mouse_up(const SDL_MouseButtonEvent *b, float x, float y)
{
	Doc *d = ready();
	bool still = !ptr.moved && hypotf(x - ptr.x, y - ptr.y) < (ptr.touch ? 8 : 3) * dpi;
	bool click = (ptr.sel || ptr.pan) && still && ptr.clicks == 1 && b->button == SDL_BUTTON_LEFT;
	bool selected = ptr.sel && d && d->has_sel;
	if (selected && b->button == SDL_BUTTON_LEFT) app_tour_saw("@select");
	ptr.pan_was = (ptr.pan || ptr.sel) && b->button == SDL_BUTTON_LEFT && (ptr.pan || !ptr.moved);
	bool sheet = ptr.held && ptr.sheet, fling = ptr.pan && ptr.touch && ptr.moved && app.now - ptr.last < .1;
	if (!fling) ptr.vel = 0;
	ptr.held = ptr.sheet = false;
	ptr.sel = ptr.pan = app.drag_scrollbar = false;
	capture(false);
	if (ptr.touch) app.mouse_in = false; /* a finger does not hover */
	/* a list that was dragged has not had anything picked from it */
	if (sheet && !still && app.mode == MODE_PAGES) x = y = -1;
	if (b->button == SDL_BUTTON_LEFT && app.mode == MODE_TOOLBAR && ui_edit_release(x, y)) return;
	if (b->button == SDL_BUTTON_LEFT && w_release(x, y)) return;
	if (sheet) {
		if (still && app.mode == MODE_FINDER) ui_find_mouse(x, y, true, 0);
		else if (still && app.mode == MODE_HELP) set_mode(MODE_NORMAL);
		return;
	}
	if (!d) return;
	if (ptr.pan_was && book_turns(d)) {
		/* a swipe turns the leaf; so does a click on the desk, or a tap near an
		 * edge (a mouse there is for the words) */
		float by = x - ptr.from_x;
		int page; float px, py, side = x > vw / 2.f ? 1 : -1;
		bool turn = fabsf(by) > 50 * dpi;
		if (turn) side = by < 0 ? 1 : -1;
		else if (click && !link_at(d, x, y))
			turn = !view_hit(d, x, y, &page, &px, &py) || (ptr.touch && (x > vw * .84f || x < vw * .16f));
		if (turn) { book_turn(d, (int)side); app.dirty = true; return; } /* the click is spent */
	}
	if (selected) { char *s = sel_copy(d); SDL_SetPrimarySelectionText(s); free(s); }
	if (click) {
		int page; float px, py;
		const Link *l = link_at(d, x, y);
		if (SDL_GetModState() & MOD_PRIMARY) source_at(d, x, y);
		else if (l && view_hit(d, x, y, &page, &px, &py)) follow(d, l, page);
		else if (ptr.touch) app.bar_until = app.now < app.bar_until ? 0 : app.now + 5; /* a tap shows or hides the toolbar */
	}
	ptr.fling = fling && !book_turns(d) && cfg.kinetic && cfg.animations && fabs(ptr.vel) > 100 * dpi;
	if (!ptr.fling) ptr.vel = 0;
	app.dirty = true;
	if (!ptr.touch) mouse_move(x, y, false);
}

/* Two fingers on a touch screen zoom about the point between them. */
static void finger(const SDL_TouchFingerEvent *e)
{
	if (SDL_GetTouchDeviceType(e->touchID) != SDL_TOUCH_DEVICE_DIRECT) return;
	int n = 0;
	SDL_Finger **f = SDL_GetTouchFingers(e->touchID, &n);
	if (f && n >= 2) {
		float x0 = f[0]->x * vw, y0 = f[0]->y * vh, x1 = f[1]->x * vw, y1 = f[1]->y * vh, dist = hypotf(x1 - x0, y1 - y0);
		if (pinch.on && pinch.dist > 1 && dist > 1 && app.mode != MODE_FINDER) zoom_by(dist / pinch.dist, (x0 + x1) / 2, (y0 + y1) / 2);
		pinch.on = true; pinch.dist = dist;
		ptr.moved = true; ptr.vel = 0; ptr.sel = false;
	} else {
		pinch.on = false;
	}
	SDL_free(f);
}

static void wheel(const SDL_MouseWheelEvent *w)
{
	float dx = w->x, dy = w->y;
	if (app.mode == MODE_FINDER) { ui_find_mouse(app.mouse_x, app.mouse_y, false, dy); return; }
	if (app.mode == MODE_HELP) { ui_help_scroll(-dy * 60 * dpi); return; }
	if (app.mode == MODE_PAGES) { pages_scroll(-dy * 80 * dpi); return; }
	if (app.present) { Doc *p = ready(); if (p && dy != 0) present_step(p, dy < 0 ? 1 : -1); return; }
	Doc *d = ready();
	if (!d) return;
	SDL_Keymod mod = SDL_GetModState();
	if (mod & MOD_PRIMARY) { zoom_by(pow(1.15, dy), app.mouse_x, app.mouse_y); return; }
	if (mod & SDL_KMOD_SHIFT && dx == 0) { dx = -dy; dy = 0; }
	if (book_turns(d)) { /* a notch, or a swipe's worth, turns one leaf */
		static float turned; static double rested;
		if (app.now < rested) return;
		turned += fabsf(dx) > fabsf(dy) ? dx : -dy;
		if (fabsf(turned) < 1) return;
		book_turn(d, turned > 0 ? 1 : -1);
		turned = 0;
		if (dy != floorf(dy) || dx != floorf(dx)) rested = app.now + .45; /* a touchpad's momentum is one turn */
		return;
	}
	/* Fractions mean a touchpad; keep treating it as one through whole numbers. */
	if (dy != floorf(dy) || dx != floorf(dx)) ptr.flick_until = app.now + .5;
	if (app.now < ptr.flick_until) {
		double k = 14 * app.density * cfg.scroll_speed, dt = CLAMP(app.now - ptr.last, .004, .1);
		if (fabsf(dy) > 2 * fabsf(dx)) dx = 0; /* do not drift sideways */
		view_scroll(d, dx * k, -dy * k, true);
		double v = -dy * k / dt;
		ptr.vel = app.now - ptr.last > .1 ? v * .5 : ptr.vel * .6 + v * .4;
		ptr.last = app.now;
		ptr.fling = false;
	} else {
		view_scroll(d, dx * line_px() * 1.4, -dy * line_px() * 1.4, false);
		ptr.fling = false; ptr.vel = 0;
	}
	show_pill();
}

/* ---- events ---- */

/* A request from outside is waiting on a connection: it is answered here, by
 * the thread that owns what it asks about. */
typedef struct { intptr_t conn; char line[]; } Request;
static Uint32 request_event;

static void got_request(intptr_t conn, const char *line)
{
	size_t n = strlen(line) + 1;
	Request *r = xrealloc(NULL, sizeof *r + n);
	r->conn = conn;
	memcpy(r->line, line, n);
	SDL_Event e = {.user = {.type = request_event, .data1 = r}};
	if (!SDL_PushEvent(&e)) { plat_reply(conn, NULL); free(r); }
}

void app_listen(void)
{
	/* the first id there is to be had is SDL_EVENT_USER, which wakes us for other things */
	request_event = SDL_RegisterEvents(2) + 1;
	if (!plat_serve(got_request)) app_toast("Remote control: another window has it, or it cannot start");
}

void app_event(const SDL_Event *e)
{
	if (request_event && e->type == request_event) {
		Request *r = e->user.data1;
		char *reply = remote_answer(main_ctx, r->line);
		plat_reply(r->conn, reply);
		free(reply);
		free(r);
		return;
	}
	rec_event(e);
	float k = (float)app.density;
	switch (e->type) {
	case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: app.quit = true; break;
	case SDL_EVENT_SYSTEM_THEME_CHANGED: app_refresh_theme(); break;
	case SDL_EVENT_WINDOW_FOCUS_GAINED: if (SDL_GetSystemTheme() == SDL_SYSTEM_THEME_UNKNOWN) app_refresh_theme(); break;
	case SDL_EVENT_WINDOW_FOCUS_LOST: app.hold.code = 0; break;
	case SDL_EVENT_WINDOW_EXPOSED: app.dirty = true; break;
	case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_MOTION: case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_CANCELED:
		finger(&e->tfinger); break;
	case SDL_EVENT_WINDOW_MOUSE_LEAVE:
		app.mouse_in = false; app.hover_uri[0] = 0; app.dirty = true;
		ui_pointer(-1e6f, -1e6f); /* nothing is hovered any more: a menu starts closing */
		break;
	case SDL_EVENT_DROP_FILE:
		if (!e->drop.data) break;
		/* macOS delivers the file a launch was for this way, over the finder */
		if (app.mode == MODE_FINDER) app_cancel_mode();
		app_open(e->drop.data, true);
		break;
	case SDL_EVENT_KEY_UP: if ((int)e->key.scancode == app.hold.code) app.hold.code = 0; break;
	case SDL_EVENT_KEY_DOWN: {
		ptr.fling = false;
		cheer_stop(); /* anything the reader does ends it, and still counts */
		if (e->key.scancode != (SDL_Scancode)app.hold.code) app.hold.code = 0;
		if (app.mode == MODE_FINDER) { ui_find_key(&e->key); break; }
		if (app.mode == MODE_HELP) { if (!ui_help_key(&e->key)) set_mode(MODE_NORMAL); break; }
		if (app.mode == MODE_SEARCH) {
			SDL_Keycode c = e->key.key;
			bool ctrl = e->key.mod & MOD_PRIMARY;
			if (c == SDLK_RETURN || c == SDLK_KP_ENTER) app_search_done(true);
			else if (c == SDLK_ESCAPE || (ctrl && (c == SDLK_C || c == SDLK_LEFTBRACKET)) || (c == SDLK_BACKSPACE && !search_field.len)) app_search_done(false);
			else if (ctrl && (c == SDLK_G || c == SDLK_N)) { Doc *d = ready(); if (d) next_hit(d, 1); }
			else if (ctrl && (c == SDLK_T || c == SDLK_P)) { Doc *d = ready(); if (d) next_hit(d, -1); }
			else if (field_key(&search_field, &e->key)) app_search(search_field.buf);
			app.dirty = true;
			break;
		}
		if (app.mode == MODE_HINTS) { Doc *d = ready(); if (d) hint_key(d, &e->key); break; }
		if (app.mode == MODE_PAGES && pages_key(&e->key)) break;
		if (app.mode == MODE_TOOLBAR) {
			if (e->key.key >= SDLK_LCTRL && e->key.key <= SDLK_RGUI) break;
			ui_wiggle();
			/* a shortcut (close, quit) leaves the mode and does its own work */
			if (!(e->key.mod & (MOD_PRIMARY | SDL_KMOD_ALT)) && e->key.key != SDLK_F1) {
				if (!ui_edit_key(&e->key)) set_mode(MODE_NORMAL);
				break;
			}
			set_mode(MODE_NORMAL);
		}
		if (app.present) { Doc *d = ready(); if (d && present_key(d, &e->key)) break; }
		if (ui_menu_open() && e->key.key == SDLK_ESCAPE) { ui_menu_close(); break; }
		if (!(e->key.mod & (MOD_PRIMARY | SDL_KMOD_ALT)) && e->key.key < SDLK_CAPSLOCK) SDL_HideCursor();
		normal_key(&e->key);
		break;
	}
	case SDL_EVENT_TEXT_INPUT:
		if (app.mode == MODE_FINDER) ui_find_text(e->text.text);
		else if (app.mode == MODE_SEARCH && field_text(&search_field, e->text.text)) app_search(search_field.buf);
		app.dirty = true;
		break;
	case SDL_EVENT_MOUSE_MOTION: mouse_move(e->motion.x * k, e->motion.y * k, e->motion.which == SDL_TOUCH_MOUSEID); break;
	case SDL_EVENT_MOUSE_BUTTON_DOWN: mouse_down(&e->button, e->button.x * k, e->button.y * k); break;
	case SDL_EVENT_MOUSE_BUTTON_UP: mouse_up(&e->button, e->button.x * k, e->button.y * k); break;
	case SDL_EVENT_MOUSE_WHEEL: wheel(&e->wheel); break;
#if SDL_VERSION_ATLEAST(3, 4, 0)
	case SDL_EVENT_PINCH_UPDATE: {
		Doc *d = ready();
		if (d && e->pinch.scale > 0 && !pinch.on) { zoom_by(e->pinch.scale, app.mouse_x, app.mouse_y); }
		break;
	}
#endif
	}
}

/* Where the reader is, as far as finishing the book goes. */
static void reading(Doc *d)
{
	if (!d->placed || !d->npages) return;
	int page = view_page(d), last = d->npages - 1;
	Rect end = view_page_rect(d, last);
	bool at_end = page == last || (end.y1 <= vh + 1 && end.y1 > 0);
	int shown = d->rows[d->pages[page].row + 1] - 1; /* two pages may lie side by side */
	if (cheer_page(&d->reading, page, shown, d->npages, at_end, app.now) && cfg.celebrations) {
		cheer_start();
		app_toast("The end \u2014 you read it all");
		app.toast_until += 2;
	}
}

bool app_step(double dt)
{
	mw_step();
	print_step();
	sound_step(); /* first: an audio device is let go whatever is on screen */
	Doc *d = ready();
	bool moving = false;
	float want = is_dark() ? 1 : 0;
	if (app.dark != want) {
		float step = (float)dt / .18f;
		if (!cfg.animations || fabsf(app.dark - want) <= step) app.dark = want;
		else app.dark += app.dark < want ? step : -step;
		moving = true;
	}
	if (!d) return moving;
	if (app.present) { view_present(d, app.present_page); return moving; }
	if (app.hold.code && app.mode != MODE_VISUAL) {
		double v = MAX(vh * 1.15, 700 * dpi) * cfg.scroll_speed * dt;
		view_scroll(d, app.hold.dx * v, app.hold.dy * v, false);
		show_pill();
		moving = true;
	}
	/* Let go of a touchpad mid-swipe and the page keeps gliding. macOS sends
	 * its own momentum events. */
#ifndef __APPLE__
	if (cfg.kinetic && cfg.animations && !ptr.held && !ptr.fling && fabs(ptr.vel) > 250 * dpi && app.now - ptr.last > .032) {
		if (app.now - ptr.last < .12) ptr.fling = true; else ptr.vel = 0;
	}
	if (!ptr.held && !(cfg.kinetic && cfg.animations)) ptr.vel = 0; /* nothing will use it */
	if (!ptr.fling && fabs(ptr.vel) > 250 * dpi) moving = true; /* waiting for the fingers to lift */
#endif
	if (ptr.fling) { /* also a finger's, on every system */
		view_scroll(d, 0, ptr.vel * dt, true);
		ptr.vel *= exp(-3.6 * dt);
		show_pill();
		if (fabs(ptr.vel) < 25 * dpi) { ptr.fling = false; ptr.vel = 0; }
		moving = true;
	}
	if (ptr.touch && ptr.held && ptr.pan && !ptr.moved && !pinch.on) { /* press and hold selects a word */
		TextPos at;
		if (app.now - ptr.since < .5) moving = true;
		else if (text_at(d, ptr.x, ptr.y, 16 * dpi, &at)) { select_word(d, at, 2); ptr.pan = false; ptr.sel = true; ptr.clicks = 2; ptr.moved = true; app.dirty = true; } /* dragging on extends it */
		else ptr.moved = true;
	}
	if (ptr.sel && ptr.moved && !ptr.touch) { /* dragging past the edge scrolls */
		float edge = app.mouse_y < 0 ? app.mouse_y : app.mouse_y > vh ? app.mouse_y - vh : 0;
		if (edge != 0) { view_scroll(d, 0, edge * 12 * dt, false); mouse_move(app.mouse_x, app.mouse_y, false); moving = true; }
	}
	moving |= view_step(d, dt);
	reading(d);
	return moving;
}

double app_deadline(void)
{
	/* SDL only notices a desktop theme change when it is asked for events, so
	 * look a few times a second while the window can be seen. */
	bool hidden = SDL_GetWindowFlags(app.win) & (SDL_WINDOW_OCCLUDED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN);
	double t = app.now + (hidden ? 1 : .2);
	const double list[] = {app.pill_until, app.tabs_until, app.toast_until, app.bar_until, app.zoom_until, app.flash_until, sound_until(), mw_pending() ? app.now + .05 : 0, job.thread ? app.now + .05 : 0};
	for (int i = 0; i < COUNT(list); i++) if (list[i] > app.now) t = MIN(t, list[i] + .001);
	Doc *d = cur_doc();
	if (d && d->state == DOC_OPENING) t = MIN(t, app.now + .1);
	return t;
}

bool app_idle(void)
{
	const Doc *d = cur_doc();
	for (int i = 0; i < app.ndocs; i++) if (app.docs[i]->state == DOC_OPENING || app.docs[i]->searching) return false;
	return !app.hold.code && !ptr.fling && !job.thread && !(d && d->state == DOC_READY && !d->placed);
}

/* ---- text field ---- */

void field_set(Field *f, const char *s) { f->len = f->cur = (int)SDL_strlcpy(f->buf, s, sizeof f->buf); f->len = f->cur = MIN(f->len, (int)sizeof f->buf - 1); }

bool field_text(Field *f, const char *s)
{
	int n = (int)strcspn(s, "\r\n");
	if (!n || f->len + n >= (int)sizeof f->buf) return false;
	memmove(f->buf + f->cur + n, f->buf + f->cur, (size_t)(f->len - f->cur) + 1);
	memcpy(f->buf + f->cur, s, (size_t)n);
	f->len += n; f->cur += n;
	return true;
}

static int prev_char(const Field *f, int i) { do i--; while (i > 0 && ((uint8_t)f->buf[i] & 0xc0) == 0x80); return MAX(i, 0); }
static bool cut(Field *f, int from)
{
	if (from >= f->cur) return false;
	memmove(f->buf + from, f->buf + f->cur, (size_t)(f->len - f->cur) + 1);
	f->len -= f->cur - from;
	f->cur = from;
	return true;
}

bool field_key(Field *f, const SDL_KeyboardEvent *k)
{
	bool ctrl = k->mod & MOD_PRIMARY;
	uint32_t cp;
	switch (k->key) {
	case SDLK_BACKSPACE: if (!ctrl) return f->cur && cut(f, prev_char(f, f->cur)); SDL_FALLTHROUGH;
	case SDLK_W: {
		if (!ctrl) return false;
		int i = f->cur;
		while (i && strchr(" /", f->buf[i - 1])) i--;
		while (i && !strchr(" /", f->buf[i - 1])) i--;
		return cut(f, i);
	}
	case SDLK_H: return ctrl && f->cur && cut(f, prev_char(f, f->cur));
	case SDLK_U: return ctrl && cut(f, 0);
	case SDLK_DELETE: {
		if (f->cur >= f->len) return false;
		int at = f->cur;
		f->cur += utf8_decode(f->buf + f->cur, &cp);
		return cut(f, at);
	}
	case SDLK_V: if (ctrl) { char *s = SDL_GetClipboardText(); bool r = s && field_text(f, s); SDL_free(s); return r; } return false;
	case SDLK_LEFT: if (f->cur) f->cur = prev_char(f, f->cur); return false;
	case SDLK_RIGHT: f->cur += utf8_decode(f->buf + f->cur, &cp); return false;
	case SDLK_HOME: f->cur = 0; return false;
	case SDLK_END: f->cur = f->len; return false;
	case SDLK_A: if (ctrl) f->cur = 0; return false;
	case SDLK_E: if (ctrl) f->cur = f->len; return false;
	default: return false;
	}
}
