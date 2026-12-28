/* The sheet of page pictures: find a page by its look, and turn, drop, move,
 * add or save pages. The pictures are drawn here, a few a frame, and dropped
 * when the sheet goes away. */
#include "pagemoth.h"
#include <math.h>
#include <stdlib.h>

#define KEPT 160 /* pictures held at once */

typedef struct { int page; unsigned tex; uint64_t used; } Thumb;
static Thumb thumbs[KEPT];
static int sel, cols = 1, rows_seen = 1;
static float scroll, scroll_to, cell_h = 1, view_h;
static uint64_t frame;
static const Doc *shown_doc;
static float cell_w_px; /* what the pictures were drawn for */
static bool follow; /* bring the selection into view */
static bool peek;   /* opened by resting on the page number */
static Rect bounds;

bool pages_peeking(void) { return peek && app.mode == MODE_PAGES; }
void pages_pin(void) { peek = false; app.dirty = true; }
Rect pages_bounds(void) { return bounds; }

void pages_forget(void)
{
	for (int i = 0; i < KEPT; i++) if (thumbs[i].tex) { gfx_tex_free(thumbs[i].tex); thumbs[i] = (Thumb){0}; }
	shown_doc = NULL;
}

void pages_open(bool hovering)
{
	peek = hovering;
	Doc *d = cur_doc();
	sel = d ? view_page(d) : 0;
	follow = true;
	scroll = -1; /* go straight there */
}

int pages_selected(void) { Doc *d = cur_doc(); return d ? CLAMP(sel, 0, d->npages - 1) : 0; }

void pages_select(int page) { sel = page; follow = true; app.dirty = true; }

static Thumb *find(int page)
{
	for (int i = 0; i < KEPT; i++) if (thumbs[i].tex && thumbs[i].page == page) return &thumbs[i];
	return NULL;
}

/* One page as a picture that fits maxw by maxh; false when the document is busy. */
static bool draw_thumb(Doc *d, int page, float maxw, float maxh)
{
	Thumb *t = &thumbs[0];
	for (int i = 1; i < KEPT; i++) if (thumbs[i].used < t->used) t = &thumbs[i];
	if (t->used == frame) return true; /* every slot is on screen */
	if (!SDL_TryLockMutex(d->lock)) return false;
	fz_page *pg = NULL; fz_pixmap *pix = NULL;
	uint8_t *rgba = NULL;
	int w = 0, h = 0;
	fz_var(pg); fz_var(pix); fz_var(rgba);
	fz_try(main_ctx) {
		pg = fz_load_page(main_ctx, d->fz, page);
		fz_rect r = fz_bound_page(main_ctx, pg);
		float k = MIN(maxw / MAX(r.x1 - r.x0, 1.f), maxh / MAX(r.y1 - r.y0, 1.f));
		pix = fz_new_pixmap_from_page(main_ctx, pg, fz_scale(k, k), fz_device_rgb(main_ctx), 0);
		w = fz_pixmap_width(main_ctx, pix); h = fz_pixmap_height(main_ctx, pix);
		const uint8_t *s = fz_pixmap_samples(main_ctx, pix);
		int stride = fz_pixmap_stride(main_ctx, pix);
		rgba = xrealloc(NULL, (size_t)w * (size_t)h * 4);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const uint8_t *from = s + (size_t)y * (size_t)stride + (size_t)x * 3;
				uint8_t *to = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;
				to[0] = from[0]; to[1] = from[1]; to[2] = from[2]; to[3] = 255;
			}
	}
	fz_always(main_ctx) { fz_drop_pixmap(main_ctx, pix); fz_drop_page(main_ctx, pg); }
	fz_catch(main_ctx) { fz_ignore_error(main_ctx); free(rgba); rgba = NULL; }
	SDL_UnlockMutex(d->lock);
	if (t->tex) gfx_tex_free(t->tex);
	*t = (Thumb){.page = page, .used = frame};
	if (!rgba) { w = h = 1; } /* a blank stands for a broken page */
	t->tex = gfx_tex_new(w, h);
	static const uint8_t white[4] = {255, 255, 255, 255};
	gfx_tex_upload(t->tex, w, h, rgba ? rgba : white);
	free(rgba);
	return true;
}

static void act_thumb(int page)
{
	if (page != sel && !peek) { sel = page; app.dirty = true; return; } /* a peek goes at once */
	Doc *d = cur_doc();
	app_cancel_mode(); /* a second click opens it */
	if (d) view_goto(d, (Pos){page, 0}, true);
}
static void act_command(int i) { cmd_run(&commands[i], 0, 0); }

static void button(const char *name, const char *command, const char *label, Rect *at, float w, float a)
{
	const Command *c = cmd_find(command);
	Rect r = {at->x0, at->y0, at->x0 + w, at->y1};
	at->x0 = r.x1 + 6 * dpi;
	if (c) w_button(name, r, -1, label, false, a, act_command, (int)(c - commands));
}

void pages_draw(float a, bool *busy)
{
	Doc *d = cur_doc();
	if (!d || !d->placed) return;
	float u = dpi, pad = 16 * u, head = 46 * u, foot = 52 * u, edge = 10 * u, label = 20 * u;
	frame++;
	float w = MIN(920 * u, vw - 2 * edge), x0 = floorf((vw - w) / 2), y0 = floorf(edge - (1 - a) * 10 * u);
	Rect b = {x0, y0, x0 + w, y0 + vh - 2 * edge};
	if (peek) { /* smaller, beside the number that is pointed at: there is room to leave it */
		float bar = 62 * u;
		float pw = MIN(600 * u, vw - 2 * edge - (app.bar >= BAR_LEFT ? bar : 0)), ph = MAX(MIN(vh * .62f, 520 * u), MIN(300 * u, vh - 2 * edge - bar));
		b.x1 = floorf(vw - edge - (app.bar == BAR_RIGHT ? bar : 0));
		b.x0 = floorf(b.x1 - pw);
		if (app.bar == BAR_LEFT) { b.x0 = floorf(edge + bar); b.x1 = floorf(b.x0 + pw); }
		b.y1 = floorf(vh - edge - (app.bar == BAR_BOTTOM ? bar : 0));
		b.y0 = floorf(b.y1 - ph);
		if (app.bar == BAR_TOP) { b.y0 = floorf(edge + bar); b.y1 = floorf(b.y0 + ph); }
		w = pw; x0 = b.x0; y0 = b.y0;
	} else gfx_rect((Rect){0, 0, (float)vw, (float)vh}, 0, with_alpha(0x000000ff, (app.dark > .5f ? .3f : .12f) * a));
	bounds = b;
	w_glass(b, 22 * u, a, GLASS_SHEET);
	bool live = app.mode == MODE_PAGES;
	float ba = live ? a : 0;
	if (live && peek) w_block(b);

	/* head: what this is, and the way out */
	char text[96];
	SDL_snprintf(text, sizeof text, "Page %d of %d", pages_selected() + 1, d->npages);
	gfx_text(FONT_BOLD, 15 * u, b.x0 + pad + 4 * u, floorf(b.y0 + head / 2 + 6 * u), with_alpha(theme.text, a), text);
	Rect close = {b.x1 - 43 * u, b.y0 + 5 * u, b.x1 - 7 * u, b.y0 + 41 * u};
	w_button("close", close, ICON_CLOSE, NULL, false, ba, act_command, (int)(cmd_find("clear") - commands));

	/* the grid */
	Rect in = {b.x0 + pad, b.y0 + head, b.x1 - pad, b.y1 - foot};
	cols = MAX(2, (int)((in.x1 - in.x0) / (150 * u)));
	float cw = (in.x1 - in.x0) / cols;
	cell_h = floorf(cw * 1.3f) + label;
	view_h = in.y1 - in.y0;
	rows_seen = MAX(1, (int)(view_h / cell_h));
	int nrows = (d->npages + cols - 1) / cols;
	float max = MAX(0, nrows * cell_h - view_h);
	if (shown_doc != d || cell_w_px != cw) { pages_forget(); shown_doc = d; cell_w_px = cw; }
	sel = pages_selected();
	if (follow) {
		float top = (float)(sel / cols) * cell_h;
		if (scroll < 0) scroll_to = top - (view_h - cell_h) / 2;
		else scroll_to = CLAMP(scroll_to, top - view_h + cell_h, top);
		follow = false;
	}
	scroll_to = CLAMP(scroll_to, 0, max);
	if (scroll < 0) scroll = scroll_to;
	gfx_clip(&in);
	int drawn = 0;
	int first = MAX(0, (int)(scroll / cell_h)) * cols;
	for (int i = first; i < d->npages; i++) {
		float x = in.x0 + (float)(i % cols) * cw, y = in.y0 + (float)(i / cols) * cell_h - scroll;
		if (y >= in.y1) break;
		Rect cell = {x + 4 * u, y + 4 * u, x + cw - 4 * u, y + cell_h - 4 * u};
		if (i == sel) gfx_rect(cell, 10 * u, with_alpha(theme.accent, .22f * a));
		else if (app.mouse_in && rect_has(cell, app.mouse_x, app.mouse_y) && rect_has(in, app.mouse_x, app.mouse_y)) gfx_rect(cell, 10 * u, with_alpha(theme.text, .07f * a));
		float pw = d->pages[i].w, ph = d->pages[i].h, maxw = cw - 20 * u, maxh = cell_h - label - 16 * u;
		float k = MIN(maxw / MAX(pw, 1), maxh / MAX(ph, 1));
		float tw = floorf(pw * k), th = floorf(ph * k), tx = floorf(x + (cw - tw) / 2), ty = floorf(y + 8 * u + (maxh - th) / 2);
		Rect page = {tx, ty, tx + tw, ty + th};
		gfx_shadow(page, 2 * u, 8 * u, with_alpha(0x000000ff, .22f * a));
		Thumb *t = find(i);
		if (!t && drawn < 2 && draw_thumb(d, i, maxw, maxh)) { t = find(i); drawn++; }
		if (t) { t->used = frame; gfx_page_tex(t->tex, page, 1, 1, 0, a); }
		else { gfx_paper(page, a); *busy = true; }
		SDL_snprintf(text, sizeof text, "%d", i + 1);
		float nw = gfx_text_width(FONT_REGULAR, 11 * u, text);
		gfx_text(FONT_REGULAR, 11 * u, floorf(x + (cw - nw) / 2), floorf(y + cell_h - 9 * u), with_alpha(theme.dim, a), text);
		Rect hit = {cell.x0, MAX(cell.y0, in.y0), cell.x1, MIN(cell.y1, in.y1)};
		if (hit.y1 > hit.y0 + 8 * u) {
			SDL_snprintf(text, sizeof text, "thumb-%d", i + 1);
			if (live) w_area(text, hit, act_thumb, i);
		}
	}
	gfx_clip(NULL);

	/* foot: what can be done to the chosen page */
	gfx_rect((Rect){b.x0 + 14 * u, in.y1, b.x1 - 14 * u, in.y1 + u}, 0, with_alpha(theme.border, a));
	static const struct { const char *name, *command, *label; float w; bool pdf; } act[] = {
		{"page-turn", "turn-page", "Turn", 56, true}, {"page-delete", "delete-page", "Delete", 66, true},
		{"page-earlier", "move-page-earlier", "Earlier", 68, true}, {"page-later", "move-page-later", "Later", 58, true},
		{"page-add", "add-pdf", "Add PDF", 78, true}, {"page-image", "export-image", "Save image", 98, false}};
	float total = -6 * u;
	for (int i = 0; i < COUNT(act); i++) if (d->pdf || !act[i].pdf) total += act[i].w * u + 6 * u;
	float fit = MIN(1, (b.x1 - b.x0 - 2 * pad) / MAX(total, 1)); /* a narrow window squeezes them */
	Rect at = {floorf((b.x0 + b.x1 - total * fit) / 2), b.y1 - 43 * u, 0, b.y1 - 9 * u};
	for (int i = 0; i < COUNT(act); i++) if (d->pdf || !act[i].pdf) button(act[i].name, act[i].command, act[i].label, &at, act[i].w * u * fit, ba);
}

bool pages_step(double dt)
{
	if (app.mode != MODE_PAGES || scroll < 0 || scroll == scroll_to) return false;
	float next = scroll + (scroll_to - scroll) * (float)(1 - exp(-24 * dt));
	scroll = !cfg.animations || fabsf(next - scroll_to) < .5f ? scroll_to : next;
	return true;
}

void pages_scroll(float px) { scroll_to += px; app.dirty = true; }

bool pages_key(const SDL_KeyboardEvent *k)
{
	Doc *d = cur_doc();
	if (!d) return false;
	bool shift = k->mod & SDL_KMOD_SHIFT;
	if (k->mod & (MOD_PRIMARY | SDL_KMOD_ALT)) return false;
	int to = sel;
	switch (k->key) {
	case SDLK_LEFT: to--; break;
	case SDLK_H: if (shift) return false; to--; break;
	case SDLK_RIGHT: to++; break;
	case SDLK_L: if (shift) return false; to++; break;
	case SDLK_UP: to -= cols; break;
	case SDLK_K: if (shift) return false; to -= cols; break;
	case SDLK_DOWN: to += cols; break;
	case SDLK_J: if (shift) return false; to += cols; break;
	case SDLK_PAGEUP: to -= cols * rows_seen; break;
	case SDLK_PAGEDOWN: to += cols * rows_seen; break;
	case SDLK_HOME: to = 0; break;
	case SDLK_END: to = d->npages - 1; break;
	case SDLK_RETURN: case SDLK_KP_ENTER: act_thumb(sel); return true;
	case SDLK_ESCAPE: app_cancel_mode(); return true;
	default: return false;
	}
	pages_select(CLAMP(to, 0, d->npages - 1));
	return true;
}
