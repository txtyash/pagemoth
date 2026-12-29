/* Layout, camera and page drawing.
 *
 * Positions are kept in document points, so scrolling and zooming never
 * drift. Every movement sets a target; a critically damped spring carries the
 * view there, which keeps velocity continuous when targets change mid-way. */
#include "pagemoth.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GAP 8.0f
/* A page no bigger than this on screen, in pixels, is drawn from its preview
 * alone. Hundreds can show at once, and a tile for each would never all fit. */
#define TINY_PAGE 64

#define FADE .09

typedef struct { Doc *doc; int page, rot, tx, ty, w, h; float scale; unsigned tex; double born; uint64_t used; } Tile;
static Tile *tiles; static int ntiles, ctiles;
static uint64_t frame;
int vw = 1, vh = 1;
float dpi = 1;

double view_zoom100(void) { return 96.0 / 72.0 * dpi / cfg.ui_scale; }

void page_size(const Doc *d, int page, float *w, float *h)
{
	const Page *p = &d->pages[page];
	*w = d->rot & 1 ? p->h : p->w;
	*h = d->rot & 1 ? p->w : p->h;
}

static Rect rotate_rect(const Doc *d, int page, Rect r)
{
	const Page *p = &d->pages[page];
	if (d->rot == 1) return (Rect){p->h - r.y1, r.x0, p->h - r.y0, r.x1};
	if (d->rot == 2) return (Rect){p->w - r.x1, p->h - r.y1, p->w - r.x0, p->h - r.y0};
	if (d->rot == 3) return (Rect){r.y0, p->w - r.x1, r.y1, p->w - r.x0};
	return r;
}

/* ---- layout ---- */

static int row_at(const Doc *d, double y) /* first row whose bottom is below y */
{
	int lo = 0, hi = d->nrows - 1;
	while (lo < hi) {
		int mid = (lo + hi) / 2, next = d->rows[mid + 1];
		double bottom = 0;
		for (int i = d->rows[mid]; i < next; i++) { float w, h; page_size(d, i, &w, &h); bottom = MAX(bottom, d->pages[i].ly + h); }
		if (bottom > y) hi = mid; else lo = mid + 1;
	}
	return lo;
}

static float row_width(const Doc *d, int row)
{
	float widest = 0, w, h;
	for (int i = d->rows[row]; i < d->rows[row + 1]; i++) { page_size(d, i, &w, &h); widest = MAX(widest, w); }
	return d->spread ? widest * 2 + GAP : widest;
}

static float row_height(const Doc *d, int row)
{
	float tallest = 0, w, h;
	for (int i = d->rows[row]; i < d->rows[row + 1]; i++) { page_size(d, i, &w, &h); tallest = MAX(tallest, h); }
	return tallest;
}

/* The toolbar floats over the top of the window. Pages scroll under it, but the
 * camera treats what is below it as the view: that is where a page starts. */
static double inset(const Doc *d) { return ui_inset_top() / d->ts; }
static double below(const Doc *d) { return ui_inset_bottom() / d->ts; }
static float room_w(void) { return MAX(vw - 2 * ui_inset_side(), vw / 2.f); }

/* Where the view goes to show a row: its top, or centred when fitting pages. */
double view_row_top(const Doc *d, int row)
{
	float h = row_height(d, row), w, ph;
	page_size(d, d->rows[row], &w, &ph);
	double top = d->pages[d->rows[row]].ly - (h - ph) / 2 - inset(d);
	return d->fit == FIT_PAGE ? top - (vh / d->ts - inset(d) - below(d) - h) / 2 : top;
}

/* The row whose place on screen covers the middle of the view. */
static int middle_row(const Doc *d) { return row_at(d, d->ty + inset(d) + (vh / d->ts - inset(d) - below(d)) / 2); }

double view_min_y(const Doc *d) { return -inset(d); }
double view_max_y(const Doc *d) { return MAX(view_min_y(d), d->total_h - vh / d->ts + below(d)); }
double view_anchor_y(const Doc *d, int page, float below)
{
	if (book_turns(d)) return view_row_top(d, d->pages[page].row); /* the whole leaf or none of it */
	return d->pages[page].ly + below - inset(d);
}

bool view_off_leaf(const Doc *d, int page) { return book_turns(d) && d->pages[page].row != d->at_row; }

static void clamp_target(Doc *d)
{
	if (app.present) return; /* a page is centred wherever it is */
	if (book_turns(d)) {
		d->at_row = middle_row(d);
		d->ty = view_row_top(d, d->at_row);
		d->tx = 0;
		return;
	}
	double view_height = vh / d->ts;
	if (d->total_h <= view_height - inset(d) - below(d)) d->ty = (d->total_h - view_height - inset(d) + below(d)) / 2;
	else d->ty = CLAMP(d->ty, view_min_y(d), view_max_y(d));
	d->at_row = middle_row(d); /* kept in every style: a book opens at it */
	double w = row_width(d, row_at(d, d->ty + view_height * .4)), room = (w - vw / d->ts) / 2;
	if (room <= .5 / d->ts) d->tx = 0;
	else d->tx = CLAMP(d->tx, -room, room);
}

static void settle(Doc *d) { d->s = d->ts; d->x = d->tx; d->y = d->ty; d->vx = d->vy = 0; }

Pos view_pos(const Doc *d)
{
	if (book_turns(d)) return (Pos){view_page(d), 0};
	int page = d->fit == FIT_PAGE ? view_page(d) : d->rows[row_at(d, d->ty + inset(d) + .5)];
	float w, h;
	page_size(d, page, &w, &h);
	return (Pos){page, (float)((d->ty + inset(d) - d->pages[page].ly) / h)};
}

int view_page(const Doc *d)
{
	if (book_turns(d)) return d->rows[CLAMP(d->at_row, 0, d->nrows - 1)];
	if (d->ty >= view_max_y(d) - .5 && d->ty > view_min_y(d) + .5) return d->rows[d->nrows - 1];
	return d->rows[row_at(d, d->ty + vh / d->ts * .4)];
}

static double pos_y(const Doc *d, Pos p)
{
	p.page = CLAMP(p.page, 0, d->npages - 1);
	float w, h;
	page_size(d, p.page, &w, &h);
	return view_anchor_y(d, p.page, p.yfrac * h);
}

void view_layout(Doc *d, bool keep)
{
	Pos at = keep && d->nrows ? view_pos(d) : (Pos){0, 0};
	free(d->rows);
	d->rows = xcalloc((size_t)d->npages + 1, sizeof *d->rows);
	d->nrows = 0;
	double y = 0;
	d->max_w = 0;
	for (int i = 0; i < d->npages;) {
		int n = d->spread && !(d->spread == 2 && i == 0) && i + 1 < d->npages ? 2 : 1;
		float hmax = 0, w, h;
		for (int k = 0; k < n; k++) { page_size(d, i + k, &w, &h); hmax = MAX(hmax, h); }
		for (int k = 0; k < n; k++) {
			Page *p = &d->pages[i + k];
			page_size(d, i + k, &w, &h);
			bool right = k == 1 || (d->spread == 2 && i == 0);
			p->lx = !d->spread ? -w / 2 : right ? GAP / 2 : -GAP / 2 - w;
			p->ly = (float)y + (hmax - h) / 2;
			p->row = d->nrows;
		}
		d->rows[d->nrows++] = i;
		i += n;
		y += hmax + (i < d->npages ? GAP : 0);
		d->rows[d->nrows] = i;
		d->max_w = MAX(d->max_w, row_width(d, d->nrows - 1));
	}
	d->total_h = (float)y;
	if (keep) { d->ty = pos_y(d, at); clamp_target(d); settle(d); }
}

static double fit_scale(const Doc *d, int fit, int row, double *cx)
{
	double w = row_width(d, row), h = MAX(row_height(d, row), 1), scale;
	*cx = 0;
	scale = room_w() / w;
	if (fit == FIT_PAGE) return MIN(scale, MAX(vh - ui_inset_top() - ui_inset_bottom(), vh / 2.f) / h);
	if (fit == FIT_CONTENT) {
		double x0 = 1e9, x1 = -1e9;
		for (int i = d->rows[row]; i < d->rows[row + 1]; i++) {
			const Page *p = &d->pages[i];
			if (p->state != ST_READY) continue;
			Rect c = rotate_rect(d, i, p->content);
			x0 = MIN(x0, p->lx + c.x0);
			x1 = MAX(x1, p->lx + c.x1);
		}
		if (x1 > x0) { *cx = (x0 + x1) / 2; return MIN(room_w() / (x1 - x0 + 12), scale * 3); }
	}
	return scale;
}

static double limit_scale(double s) { double z = view_zoom100(); return CLAMP(s, z * .1, z * 32); }

void view_fit(Doc *d, int fit)
{
	double cx;
	int row = d->pages[view_page(d)].row; /* before the fit changes what that means */
	d->fit = fit;
	if (fit == FIT_NONE) return;
	d->at_row = row;
	d->ts = limit_scale(fit_scale(d, fit, row, &cx));
	d->tx = cx;
	d->anchor_x = vw / 2.f;
	d->anchor_y = 0;
	if (fit == FIT_PAGE) d->ty = view_row_top(d, row);
	clamp_target(d);
	app.dirty = true;
}

void view_place(Doc *d)
{
	view_layout(d, false);
	double cx;
	Pos at = d->has_start ? d->start : (Pos){0, 0};
	int row = d->pages[CLAMP(at.page, 0, d->npages - 1)].row;
	if (d->fit == FIT_NONE) { d->ts = limit_scale(d->start_zoom * view_zoom100()); d->tx = d->start_x; }
	else { d->ts = limit_scale(fit_scale(d, d->fit, row, &cx)); d->tx = cx; }
	d->ty = pos_y(d, at);
	d->inset = ui_inset_top();
	clamp_target(d);
	d->at_row = row;
	d->placed = true;
	if (book_turns(d)) d->ty = view_row_top(d, row);
	settle(d);
}

void view_present(Doc *d, int page)
{
	double cx;
	app.present_page = page = CLAMP(page, 0, d->npages - 1);
	int row = d->pages[page].row;
	d->ts = limit_scale(fit_scale(d, FIT_PAGE, row, &cx));
	float w, h;
	page_size(d, page, &w, &h);
	d->tx = d->pages[page].lx + w / 2;
	d->ty = d->pages[page].ly + h / 2 - vh / d->ts / 2;
	d->fit = FIT_PAGE;
	d->inset = 0;
	settle(d);
}

void view_restore(Doc *d, int fit, double scale, double x, Pos at)
{
	d->fit = fit;
	d->ts = scale;
	d->inset = ui_inset_top();
	d->tx = x;
	d->ty = pos_y(d, at);
	clamp_target(d);
	settle(d);
}

void view_resize(Doc *d)
{
	if (!d->placed) return;
	Pos at = view_pos(d);
	/* view_pos() assumes today's toolbar: the camera was placed with the old one */
	float w, h;
	page_size(d, at.page, &w, &h);
	at.yfrac += (float)((d->inset - ui_inset_top()) / d->ts / h);
	d->inset = ui_inset_top();
	book_refit(d);
	double cx, x = d->tx;
	if (d->fit != FIT_NONE) { d->ts = limit_scale(fit_scale(d, d->fit, d->pages[at.page].row, &cx)); x = cx; }
	d->ty = pos_y(d, at);
	d->tx = x;
	clamp_target(d);
	settle(d);
}

/* ---- camera ---- */

static bool spring(double *x, double *v, double target, double px_per_unit, double dt)
{
	const double w = 21;
	double d = *x - target, c = *v + w * d, e = exp(-w * dt);
	if (fabs(d) * px_per_unit < .3 && fabs(*v) * px_per_unit < 8) { *x = target; *v = 0; return false; }
	*x = target + (d + c * dt) * e;
	*v = (*v - w * c * dt) * e;
	return true;
}

bool view_step(Doc *d, double dt)
{
	if (!d->placed) return false;
	if (!cfg.animations) {
		if (d->s != d->ts) { double s = d->s; d->ty += d->anchor_y * (1 / s - 1 / d->ts); d->tx += (d->anchor_x - vw / 2.) * (1 / s - 1 / d->ts); d->s = d->ts; clamp_target(d); }
		bool moved = d->x != d->tx || d->y != d->ty;
		settle(d);
		return moved;
	}
	bool moving = false;
	if (d->s != d->ts) {
		double left = log(d->ts / d->s), s = d->s * exp(left * (1 - exp(-17 * dt)));
		if (fabs(left) < .0015) s = d->ts;
		double dy = d->anchor_y * (1 / d->s - 1 / s), dx = (d->anchor_x - vw / 2.) * (1 / d->s - 1 / s);
		d->y += dy; d->ty += dy;
		d->x += dx; d->tx += dx;
		d->s = s;
		if (s == d->ts) clamp_target(d);
		moving = true;
	}
	moving |= spring(&d->y, &d->vy, d->ty, d->s, dt);
	moving |= spring(&d->x, &d->vx, d->tx, d->s, dt);
	return moving;
}

void view_stop(Doc *d) { d->tx = d->x; d->ty = d->y; d->vx = d->vy = 0; }

void view_scroll(Doc *d, double dx, double dy, bool direct)
{
	if (book_turns(d)) return; /* its leaves are turned, never slid */
	double ox = d->tx, oy = d->ty;
	d->tx += dx / d->ts;
	d->ty += dy / d->ts;
	clamp_target(d);
	if (direct) { /* touchpads: stick to the fingers */
		d->x += d->tx - ox;
		d->y += d->ty - oy;
	}
	app.dirty = true;
}

void view_goto_y(Doc *d, double y)
{
	d->ty = y;
	clamp_target(d);
	/* Long trips start near the end: motion shows the direction without
	 * dragging the reader past hundreds of blurry pages. */
	double limit = 1.3 * vh / d->ts, dist = d->ty - d->y;
	if (fabs(dist) > 2.5 * vh / d->ts) { d->y = d->ty - (dist > 0 ? limit : -limit); d->vy = 0; }
	app.dirty = true;
}

void view_zoom(Doc *d, double scale, float ax, float ay)
{
	d->fit = FIT_NONE;
	d->ts = limit_scale(scale);
	d->anchor_x = ax;
	d->anchor_y = ay;
	app.dirty = true;
}

void view_push_jump(Doc *d)
{
	Pos at = view_pos(d);
	d->njumps = d->ijump;
	if (d->njumps && d->jumps[d->njumps - 1].page == at.page && fabsf(d->jumps[d->njumps - 1].yfrac - at.yfrac) < .02f) return;
	if (d->njumps == 100) memmove(d->jumps, d->jumps + 1, (size_t)--d->njumps * sizeof *d->jumps);
	VEC_PUSH(d->jumps, d->njumps, d->cjumps, at);
	d->ijump = d->njumps;
}

void view_jump(Doc *d, int dir)
{
	int i = d->ijump + dir;
	if (i < 0 || i >= d->njumps) return;
	if (d->ijump == d->njumps) { /* remember where we came from, so forward returns here */
		view_push_jump(d);
		d->ijump = d->njumps - 1;
		i = MIN(i, d->ijump + dir);
		if (i < 0) return;
	}
	d->ijump = i;
	view_goto_y(d, pos_y(d, d->jumps[i]));
}

void view_goto(Doc *d, Pos p, bool record)
{
	if (record) view_push_jump(d);
	view_goto_y(d, pos_y(d, p));
}

void view_step_page(Doc *d, int n)
{
	int row = d->fit == FIT_PAGE ? d->pages[view_page(d)].row : row_at(d, d->ty + inset(d) + .5);
	if (n < 0 && d->fit != FIT_PAGE && d->ty > view_anchor_y(d, d->rows[row], 2)) n++; /* first the top of this page */
	int to = CLAMP(row + n, 0, d->nrows - 1);
	view_goto_y(d, view_row_top(d, to));
}

void view_reveal(Doc *d, int page, Rect r)
{
	if (book_turns(d)) { view_goto_y(d, view_row_top(d, d->pages[page].row)); return; }
	r = rotate_rect(d, page, r);
	const Page *p = &d->pages[page];
	double y0 = p->ly + r.y0, y1 = p->ly + r.y1, h = vh / d->ts - inset(d) - below(d), top = d->ty + inset(d);
	if (y0 < top + h * .08 || y1 > top + h * .85) view_goto_y(d, (y0 + y1) / 2 - h * .4 - inset(d));
	double x0 = p->lx + r.x0, x1 = p->lx + r.x1, half = vw / d->ts / 2;
	if (x0 < d->tx - half) d->tx = x0 - half * .2 + half;
	else if (x1 > d->tx + half) d->tx = x1 + half * .2 - half;
	clamp_target(d);
	app.dirty = true;
}

void view_rotate(Doc *d, int quarter)
{
	Pos at = view_pos(d);
	int page = view_page(d);
	d->rot = (d->rot + quarter) & 3;
	if (page != at.page) at = (Pos){page, 0};
	view_layout(d, false);
	double cx;
	if (d->fit != FIT_NONE) { d->ts = limit_scale(fit_scale(d, d->fit, d->pages[at.page].row, &cx)); d->tx = cx; }
	d->ty = pos_y(d, at);
	clamp_target(d);
	settle(d);
	app.dirty = true;
}

/* ---- coordinates ---- */

Rect view_page_rect(const Doc *d, int page)
{
	const Page *p = &d->pages[page];
	float w, h;
	page_size(d, page, &w, &h);
	/* Whole pixels keep text exactly as sharp as it was rendered. */
	float x = (float)floor((p->lx - d->x) * d->s + vw / 2. + .5), y = (float)floor((p->ly - d->y) * d->s + .5);
	return (Rect){x, y, x + (float)(w * d->s), y + (float)(h * d->s)};
}

Rect view_to_px(const Doc *d, int page, Rect r)
{
	Rect o = view_page_rect(d, page);
	r = rotate_rect(d, page, r);
	float s = (float)d->s;
	return (Rect){o.x0 + r.x0 * s, o.y0 + r.y0 * s, o.x0 + r.x1 * s, o.y0 + r.y1 * s};
}

Rect view_on_screen(const Doc *d, int page, Rect r)
{
	r = view_to_px(d, page, r);
	float x0 = r.x0, y0 = r.y0, x1 = r.x1, y1 = r.y1;
	book_warp(d, &x0, &y0);
	book_warp(d, &x1, &y1);
	return (Rect){x0, y0, x1, y1};
}

bool view_hit(const Doc *d, float px, float py, int *page, float *x, float *y)
{
	if (!d->placed) return false;
	book_unwarp(d, &px, &py);
	int row = book_turns(d) ? d->at_row : row_at(d, d->y + py / d->s), best = d->rows[row];
	if (d->rows[row + 1] - best == 2 && (px - vw / 2.) / d->s + d->x > 0) best++;
	Rect r = view_page_rect(d, best);
	const Page *p = &d->pages[best];
	float u = (px - r.x0) / (float)d->s, v = (py - r.y0) / (float)d->s;
	*page = best;
	if (d->rot == 1) { *x = v; *y = p->h - u; }
	else if (d->rot == 2) { *x = p->w - u; *y = p->h - v; }
	else if (d->rot == 3) { *x = p->w - v; *y = u; }
	else { *x = u; *y = v; }
	return rect_has(r, px, py);
}

/* ---- tiles ---- */

static Tile *tile_find(const Doc *d, int page, float scale, int rot, int tx, int ty)
{
	for (int i = 0; i < ntiles; i++) {
		Tile *t = &tiles[i];
		if (t->page == page && t->tx == tx && t->ty == ty && t->scale == scale && t->doc == d && t->rot == rot) return t;
	}
	return NULL;
}

void view_forget(Doc *d)
{
	for (int i = 0; i < ntiles; i++) if (tiles[i].doc == d) { gfx_tex_free(tiles[i].tex); tiles[i--] = tiles[--ntiles]; }
}

int view_ntiles(void) { return ntiles; }

void view_quit(void)
{
	for (int i = 0; i < ntiles; i++) gfx_tex_free(tiles[i].tex);
	free(tiles);
	tiles = NULL; ntiles = ctiles = 0;
}

void view_tile(const Msg *m, double now)
{
	if (tile_find(m->doc, m->page, m->scale, m->rot, m->tx, m->ty)) return;
	int per_view = (vw / TILE + 2) * (vh / TILE + 2), cap = CLAMP(per_view * 5, 64, 480);
	Tile t = {m->doc, m->page, m->rot, m->tx, m->ty, m->w, m->h, m->scale, 0, now, frame};
	while (ntiles >= cap) {
		int old = 0;
		for (int i = 1; i < ntiles; i++) if (tiles[i].used < tiles[old].used) old = i;
		if (t.tex) gfx_tex_free(t.tex);
		t.tex = tiles[old].tex; /* reuse the storage */
		tiles[old] = tiles[--ntiles];
	}
	if (!t.tex) t.tex = gfx_tex_new(TILE, TILE);
	gfx_tex_upload(t.tex, m->w, m->h, m->px);
	VEC_PUSH(tiles, ntiles, ctiles, t);
}

static int px_len(float len, float s) { return (int)ceilf(len * s - .05f); }

typedef struct { int x0, y0, x1, y1; } Span; /* tile indices, inclusive */

/* The tiles of a page that show between two heights of the viewport, for a
 * camera at (x, y) and the target scale. */
static bool tile_span(const Doc *d, int page, double x, double y, double top, double bottom, Span *out)
{
	const Page *p = &d->pages[page];
	float s = (float)d->ts, w, h;
	page_size(d, page, &w, &h);
	int pw = px_len(w, s), ph = px_len(h, s);
	/* one pixel of slack, since drawing rounds to whole pixels */
	int px0 = (int)floor((x - p->lx) * s - vw / 2.) - 1, px1 = px0 + vw + 2;
	int py0 = (int)floor((y - p->ly) * s + top) - 1, py1 = (int)ceil((y - p->ly) * s + bottom) + 1;
	if (px1 <= 0 || py1 <= 0 || px0 >= pw || py0 >= ph) return false;
	*out = (Span){MAX(px0, 0) / TILE, MAX(py0, 0) / TILE, (MIN(px1, pw) - 1) / TILE, (MIN(py1, ph) - 1) / TILE};
	return true;
}

static int want_tiles(Doc *d, double x, double y, double top, double bottom, Want *out, int n, int cap)
{
	float s = (float)d->ts;
	for (int r = row_at(d, y + top / s); r < d->nrows; r++) {
		if (d->pages[d->rows[r]].ly - GAP - row_height(d, r) > y + bottom / s) break;
		for (int i = d->rows[r]; i < d->rows[r + 1]; i++) {
			Span t;
			if (d->pages[i].state != ST_READY || !tile_span(d, i, x, y, top, bottom, &t)) continue;
			float w, h;
			page_size(d, i, &w, &h);
			if (MAX(w, h) * s <= TINY_PAGE) continue;
			for (int ty = t.y0; ty <= t.y1; ty++) for (int tx = t.x0; tx <= t.x1 && n < cap; tx++) {
				Tile *have = tile_find(d, i, s, d->rot, tx, ty);
				if (have) { have->used = frame; continue; }
				bool dup = false;
				for (int k = 0; k < n && !dup; k++) dup = out[k].kind == WANT_TILE && out[k].page == i && out[k].tx == tx && out[k].ty == ty;
				if (!dup) out[n++] = (Want){WANT_TILE, d, i, s, d->rot, tx, ty};
			}
		}
	}
	return n;
}

void view_wants(Doc *d)
{
	enum { CAP = 512 };
	static Want w[CAP];
	int n = 0;
	if (!d || !d->placed) { work_want(NULL, 0); return; }
	double h = vh / d->ts;
	int first = row_at(d, MIN(d->y, d->ty)), last = row_at(d, MAX(d->y, d->ty) + h);
	int goal0 = row_at(d, d->ty), goal1 = row_at(d, d->ty + h);

	/* 1. pages on screen, 2. their tiles, 3. text for the pointer, 4. what comes next */
	for (int pass = 0; pass < 2; pass++)
		for (int i = d->rows[pass ? first : goal0]; i < d->rows[(pass ? last : goal1) + 1] && n < 64; i++) {
			d->pages[i].used = frame;
			bool goal = d->pages[i].row >= goal0 && d->pages[i].row <= goal1;
			if (d->pages[i].state == ST_NONE && (!pass || !goal)) w[n++] = (Want){WANT_PAGE, d, i, 0, 0, 0, 0};
		}
	n = want_tiles(d, d->tx, d->ty, 0, vh, w, n, CAP - 128);
	if (d->s == d->ts && fabs(d->y - d->ty) * d->s > 8) n = want_tiles(d, d->x, d->y, 0, vh, w, n, CAP - 128);
	for (int i = d->rows[first]; i < d->rows[last + 1] && n < CAP - 64; i++)
		if (d->pages[i].state == ST_READY && !d->pages[i].text) w[n++] = (Want){WANT_TEXT, d, i, 0, 0, 0, 0};
	if (d->s == d->ts) {
		bool up = d->vy < 0;
		n = want_tiles(d, d->tx, d->ty, up ? -vh : vh, up ? 0 : vh * 2, w, n, CAP - 64);
		for (int k = 1; k <= 3; k++) for (int side = 0; side < 2; side++) {
			int r = (side ^ up) ? first - k : last + k;
			if (r < 0 || r >= d->nrows) continue;
			for (int i = d->rows[r]; i < d->rows[r + 1]; i++) {
				d->pages[i].used = MAX(d->pages[i].used, frame - 1);
				if (d->pages[i].state == ST_NONE && n < CAP) w[n++] = (Want){WANT_PAGE, d, i, 0, 0, 0, 0};
			}
		}
	}
	work_want(w, n);

	int loaded = 0;
	for (int i = 0; i < d->npages; i++) loaded += d->pages[i].state == ST_READY;
	while (loaded > 48) {
		int old = -1;
		for (int i = 0; i < d->npages; i++)
			if (d->pages[i].state == ST_READY && (old < 0 || d->pages[i].used < d->pages[old].used)) old = i;
		if (old < 0 || d->pages[old].used >= frame - 1) break;
		doc_evict_page(&d->pages[old]);
		loaded--;
	}
}

/* ---- drawing ---- */

static void draw_tiles(Doc *d, int page, Rect r, float scale, double now, bool fade, bool *busy)
{
	float k = (float)d->s / scale;
	for (int i = 0; i < ntiles; i++) {
		Tile *t = &tiles[i];
		if (t->doc != d || t->page != page || t->scale != scale || t->rot != d->rot) continue;
		Rect q = {r.x0 + t->tx * TILE * k, r.y0 + t->ty * TILE * k, 0, 0};
		q.x1 = q.x0 + t->w * k; q.y1 = q.y0 + t->h * k;
		if (q.y1 < 0 || q.y0 > vh || q.x1 < 0 || q.x0 > vw) continue;
		t->used = frame;
		float a = fade && cfg.animations ? (float)CLAMP((now - t->born) / FADE, 0, 1) : 1;
		if (a < 1) *busy = true;
		gfx_page_tex(t->tex, q, (float)t->w / TILE, (float)t->h / TILE, 0, a);
	}
}

/* True once sharp, fully faded-in tiles cover everything visible of a page. */
static bool covered(const Doc *d, int page, double now)
{
	Span t;
	if (d->s != d->ts || !tile_span(d, page, d->x, d->y, 0, vh, &t)) return false;
	for (int ty = t.y0; ty <= t.y1; ty++) for (int tx = t.x0; tx <= t.x1; tx++) {
		const Tile *have = tile_find(d, page, (float)d->ts, d->rot, tx, ty);
		if (!have || (cfg.animations && now - have->born < FADE)) return false;
	}
	return true;
}

static void draw_marks(Doc *d, int page)
{
	Page *p = &d->pages[page];
	if (!p->text) return;
	Rect r[256];
	Color hit = app.dark > .5f ? 0x8a6a1aff : 0xffe08aff;
	for (int i = 0; i < p->nhits; i++) {
		bool active = d->cur_page == page && d->cur_hit == i;
		if (p->hits[i].b >= p->text->n) break;
		int n = sel_rects(p->text, p->hits[i].a, p->hits[i].b, r, COUNT(r));
		for (int k = 0; k < n; k++) gfx_rect(rect_grow(view_to_px(d, page, r[k]), dpi), 2 * dpi, active ? with_alpha(theme.accent, .62f) : hit);
	}
	if (!d->has_sel) return;
	TextPos lo, hi;
	sel_range(d, &lo, &hi);
	if (page < lo.page || page > hi.page) return;
	int a = page == lo.page ? lo.ch : 0, b = page == hi.page ? hi.ch : p->text->n - 1;
	while (a <= b) { /* in batches: a page can hold more lines than the buffer */
		int n = sel_rects(p->text, a, b, r, COUNT(r)), done = 0;
		for (int k = 0; k < n; k++) gfx_rect(view_to_px(d, page, r[k]), 0, theme.sel);
		for (int k = a; k <= b && done < n; k++) { if (p->text->ch[k].eol) done++; a = k + 1; }
		if (n < COUNT(r)) break;
	}
}

int view_only_row = -1;

void view_draw(Doc *d, double now, bool *busy)
{
	frame++;
	if (!d->placed) return;
	int first = row_at(d, d->y);
	float ts = (float)d->ts;
	for (int row = first; row < d->nrows; row++) {
		if ((d->pages[d->rows[row]].ly - d->y - GAP * 4) * d->s > vh && row > first) break;
		for (int i = d->rows[row]; i < d->rows[row + 1]; i++) {
			if (app.present && i != app.present_page) continue;
			if (view_only_row >= 0 && row != view_only_row) continue;
			Page *p = &d->pages[i];
			Rect r = view_page_rect(d, i);
			if (r.y0 >= vh || r.y1 <= 0 || r.x0 >= vw || r.x1 <= 0) continue;
			p->used = frame;
			if (!covered(d, i, now)) { /* placeholders, only while something is missing */
				gfx_paper(r, 1);
				if (p->preview) {
					float a = cfg.animations ? (float)CLAMP((now - p->shown) / .12, 0, 1) : 1;
					if (a < 1) *busy = true;
					gfx_page_tex(p->preview, r, 1, 1, d->rot, a);
				}
				/* While zooming, the last sharp tiles stand in for the new ones. */
				float other = 0; uint64_t best = 0;
				for (int k = 0; k < ntiles; k++) {
					const Tile *t = &tiles[k];
					if (t->doc == d && t->page == i && t->rot == d->rot && t->scale != ts && t->used >= best) { best = t->used; other = t->scale; }
				}
				if (other > 0) draw_tiles(d, i, r, other, now, false, busy);
			}
			draw_tiles(d, i, r, ts, now, true, busy);
			if (p->state == ST_FAILED) {
				const char *msg = "This page could not be read";
				float size = 13 * dpi, w = gfx_text_width(FONT_REGULAR, size, msg);
				gfx_text(FONT_REGULAR, size, (r.x0 + r.x1 - w) / 2, MIN((r.y0 + r.y1) / 2, r.y0 + vh / 2.f), theme.dim, msg);
			}
			gfx_blend(app.dark > .5f ? BLEND_SCREEN : BLEND_MULTIPLY);
			draw_marks(d, i);
			gfx_blend(BLEND_NORMAL);
		}
	}
}
