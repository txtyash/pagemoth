/* Documents and everything that runs off the main thread.
 *
 * The main thread never touches a fz_document. Each frame it publishes a wish
 * list ordered by importance; a small pool works through it from the top, so
 * anything scrolled out of view simply stops being asked for. Finished work
 * comes back as messages. MuPDF allows one thread per document at a time, but
 * display lists can be rasterised by any number of threads in parallel. */
#include "pagemoth.h"
#include <math.h>
#include <mupdf/pdf.h>
#include <stdlib.h>
#include <string.h>

#define MAX_WORKERS 6

typedef struct { bool active; Want w; fz_cookie cookie; } Job;

/* MuPDF polls cookie.abort while it works; that is how a job is cancelled. */
static void cancel(fz_cookie *c) { __atomic_store_n(&c->abort, 1, __ATOMIC_RELAXED); }
static bool cancelled(fz_cookie *c) { return __atomic_load_n(&c->abort, __ATOMIC_RELAXED); }

static fz_context *seed_ctx; /* only ever cloned, under seed_lock */
static SDL_Mutex *seed_lock, *ocr_lock, *fz_mutex[FZ_LOCK_MAX];
fz_context *main_ctx;

static struct {
	SDL_Mutex *m;
	SDL_Condition *cv;
	Want *wants; int nwants, cwants;
	Job jobs[MAX_WORKERS];
	Msg *head, *tail;
	bool quit;
	struct { Doc *doc; char query[256]; int from, dir, gen; bool fresh; } search;
	SDL_Condition *search_cv;
} q;
static SDL_AtomicInt woken, quitting, openers, search_gen, scanning;
static SDL_Thread *workers[MAX_WORKERS], *searcher;
static int nworkers;

static void lock_fn(void *user, int i) { (void)user; SDL_LockMutex(fz_mutex[i]); }
static void unlock_fn(void *user, int i) { (void)user; SDL_UnlockMutex(fz_mutex[i]); }
static void quiet(void *user, const char *msg) { (void)user; (void)msg; }

static fz_context *clone_ctx(void)
{
	SDL_LockMutex(seed_lock);
	fz_context *c = fz_clone_context(seed_ctx);
	SDL_UnlockMutex(seed_lock);
	return c;
}

static void wake(void)
{
	if (SDL_SetAtomicInt(&woken, 1)) return;
	SDL_Event e = {.type = SDL_EVENT_USER};
	SDL_PushEvent(&e);
}

static void post(Msg *m)
{
	if (m->doc) doc_ref(m->doc);
	SDL_LockMutex(q.m);
	if (q.tail) q.tail->next = m; else q.head = m;
	q.tail = m;
	SDL_UnlockMutex(q.m);
	wake();
}

static Msg *msg_new(int type, Doc *d, int page)
{
	Msg *m = xcalloc(1, sizeof *m);
	m->type = type; m->doc = d; m->page = page;
	return m;
}

static void links_free(Link *l, int n) { for (int i = 0; i < n; i++) free(l[i].uri); free(l); }

void msg_free(Msg *m)
{
	fz_drop_display_list(main_ctx, m->list);
	links_free(m->links, m->nlinks);
	free(m->photos); free(m->px); free(m->text); free(m->hits);
	for (int i = 0; i < m->ntoc; i++) free(m->toc[i].title);
	free(m->toc);
	for (int i = 0; i < m->nfiles; i++) free(m->files[i]);
	free(m->files);
	if (m->doc) doc_unref(m->doc, main_ctx);
	free(m);
}

Msg *work_next(int max_uploads, int *uploads)
{
	SDL_SetAtomicInt(&woken, 0);
	SDL_LockMutex(q.m);
	Msg *m = q.head;
	if (m && (m->type == MSG_TILE || m->type == MSG_PAGE || m->type == MSG_THUMB) && *uploads >= max_uploads) m = NULL;
	if (m) {
		if (m->type == MSG_TILE || m->type == MSG_PAGE || m->type == MSG_THUMB) ++*uploads;
		q.head = m->next;
		if (!q.head) q.tail = NULL;
		m->next = NULL;
	}
	SDL_UnlockMutex(q.m);
	return m;
}

bool work_busy(void)
{
	SDL_LockMutex(q.m);
	bool r = q.head != NULL || q.nwants > 0 || dict_loading() || mw_pending();
	for (int i = 0; i < MAX_WORKERS; i++) r |= q.jobs[i].active; /* its answer is still to come */
	SDL_UnlockMutex(q.m);
	return r;
}

bool work_pending(void)
{
	SDL_LockMutex(q.m);
	bool r = q.head != NULL;
	SDL_UnlockMutex(q.m);
	return r;
}

static bool same(const Want *a, const Want *b)
{
	return a->kind == b->kind && a->doc == b->doc && a->page == b->page &&
		(a->kind != WANT_TILE || (a->scale == b->scale && a->rot == b->rot && a->tx == b->tx && a->ty == b->ty)) &&
		(a->kind != WANT_THUMB || (a->scale == b->scale && a->rot == b->rot));
}

void work_want(const Want *w, int n)
{
	SDL_LockMutex(q.m);
	q.nwants = 0;
	bool keep[MAX_WORKERS] = {false};
	for (int i = 0; i < n; i++) {
		bool busy = false;
		for (int j = 0; j < nworkers; j++)
			if (q.jobs[j].active && !cancelled(&q.jobs[j].cookie) && same(&q.jobs[j].w, &w[i])) { keep[j] = true; busy = true; }
		for (Msg *m = q.head; m && !busy; m = m->next) {
			int kind = m->type == MSG_PAGE ? WANT_PAGE : m->type == MSG_TILE ? WANT_TILE : m->type == MSG_TEXT ? WANT_TEXT : m->type == MSG_THUMB ? WANT_THUMB : -1;
			busy = same(&(Want){kind, m->doc, m->page, m->scale, m->rot, m->tx, m->ty}, &w[i]);
		}
		if (!busy) VEC_PUSH(q.wants, q.nwants, q.cwants, w[i]);
	}
	for (int j = 0; j < nworkers; j++) if (q.jobs[j].active && !keep[j]) cancel(&q.jobs[j].cookie);
	if (q.nwants) SDL_BroadcastCondition(q.cv);
	SDL_UnlockMutex(q.m);
}

/* ---- text ---- */

static uint16_t quant(float v, float unit) { return (uint16_t)CLAMP(v / unit + .5f, 0.f, 65535.f); }

#define MAX_PAGE_CHARS (1 << 20) /* far past any real page */

PageText *text_from_stext(fz_context *ctx, fz_stext_page *st, float w, float h, float ox, float oy)
{
	(void)ctx;
	int n = 0;
	for (fz_stext_block *b = st->first_block; b; b = b->next) if (b->type == FZ_STEXT_BLOCK_TEXT)
		for (fz_stext_line *l = b->u.t.first_line; l; l = l->next)
			for (fz_stext_char *c = l->first_char; c && n < MAX_PAGE_CHARS; c = c->next) n++;
	PageText *t = xcalloc(1, sizeof *t + (size_t)n * sizeof(Char));
	t->unit = MAX(MAX(w, h), 1) / 65535;
	for (fz_stext_block *b = st->first_block; b; b = b->next) if (b->type == FZ_STEXT_BLOCK_TEXT) {
		int block_start = t->n;
		for (fz_stext_line *l = b->u.t.first_line; l; l = l->next) {
			int line_start = t->n;
			for (fz_stext_char *c = l->first_char; c && t->n < n; c = c->next) {
				fz_rect r = fz_rect_from_quad(c->quad);
				uint32_t cp = c->c < 32 || c->c > 0x10ffff ? ' ' : (uint32_t)c->c;
				t->ch[t->n++] = (Char){quant(r.x0 - ox, t->unit), quant(r.y0 - oy, t->unit),
					quant(r.x1 - ox, t->unit), quant(r.y1 - oy, t->unit), cp, 0, 0};
			}
			if (t->n > line_start) t->ch[t->n - 1].eol = 1;
		}
		if (t->n > block_start) t->ch[t->n - 1].eob = 1;
	}
	return t;
}

static bool is_hyphen(uint32_t c) { return c == '-' || c == 0xad || c == 0x2010; }

int text_find(const PageText *t, const uint32_t *query, int nq, bool exact, Range **out)
{
	*out = NULL;
	if (!nq || !t->n) return 0;
	uint32_t *f = xrealloc(NULL, (size_t)t->n * 2 * sizeof *f);
	int *map = xrealloc(NULL, (size_t)t->n * 2 * sizeof *map), n = 0;
	for (int i = 0; i < t->n; i++) {
		Char c = t->ch[i];
		if (c.eol && is_hyphen(c.cp) && i > 0 && i + 1 < t->n && !c.eob) continue; /* word split over two lines */
		uint32_t folded = fold_char(c.cp), cp = exact && folded < 0x2000 && folded != ' ' && folded != '-' && folded != '\'' && folded != '"' ? c.cp : folded;
		if (cp != ' ' || (n && f[n - 1] != ' ')) { f[n] = cp; map[n++] = i; }
		if (c.eol && n && f[n - 1] != ' ') { f[n] = ' '; map[n++] = i; }
	}
	Range *r = NULL; int nr = 0, cap = 0;
	for (int i = 0; i + nq <= n;) {
		int k = 0;
		while (k < nq && f[i + k] == query[k]) k++;
		if (k < nq) { i++; continue; }
		Range hit = {map[i], map[i + nq - 1]};
		VEC_PUSH(r, nr, cap, hit);
		i += nq;
	}
	free(f); free(map);
	*out = r;
	return nr;
}

static int parse_query(const char *s, uint32_t out[256], bool *exact)
{
	int n = 0;
	uint32_t cp;
	*exact = false;
	for (const char *p = s; *p; p++) *exact |= *p >= 'A' && *p <= 'Z';
	for (int k; n < 255 && (k = utf8_decode(s, &cp)); s += k) {
		uint32_t folded = fold_char(cp);
		if (!*exact || folded == ' ' || folded == '-' || folded == '\'' || folded == '"') cp = folded;
		if (cp == ' ' && n && out[n - 1] == ' ') continue;
		out[n++] = cp;
	}
	return n;
}

/* ---- text recognition, for pages that are only a picture ---- */

static SDL_AtomicInt recognising;
static char ocr_dir[PATH_CAP]; /* holds the language data once written out */

#ifdef OCR_DATA
extern const unsigned char ocr_eng[], ocr_eng_end[];
#ifdef __APPLE__
__asm__(".const_data\n.globl _ocr_eng\n_ocr_eng:\n.incbin \"" OCR_DATA "\"\n.globl _ocr_eng_end\n_ocr_eng_end:\n.byte 0\n.text\n");
#elif defined(_WIN32)
__asm__(".section .rdata,\"dr\"\n.globl ocr_eng\nocr_eng:\n.incbin \"" OCR_DATA "\"\n.globl ocr_eng_end\nocr_eng_end:\n.byte 0\n.text\n");
#else
__asm__(".pushsection .rodata\n.globl ocr_eng\nocr_eng:\n.incbin \"" OCR_DATA "\"\n.globl ocr_eng_end\nocr_eng_end:\n.byte 0\n.popsection\n");
#endif
#endif

bool doc_recognise(bool on)
{
#ifdef OCR_DATA
	if (on && !*ocr_dir) {
		/* Tesseract reads its data from a file: put ours in the cache once */
		char dir[PATH_CAP], path[PATH_CAP + 32];
		plat_dir("XDG_CACHE_HOME", ".cache", dir, sizeof dir);
		SDL_snprintf(path, sizeof path, "%s/eng.traineddata", dir);
		size_t n = (size_t)(ocr_eng_end - ocr_eng);
		int64_t have = -1;
		if (!plat_stat(path, NULL, &have, NULL) || have != (int64_t)n) {
			char tmp[PATH_CAP];
			if (!plat_mkdirs(dir) || !plat_temp_beside(path, tmp, sizeof tmp)) return false;
			if (!SDL_SaveFile(tmp, ocr_eng, n) || !plat_replace(tmp, path)) { SDL_RemovePath(tmp); return false; }
		}
		SDL_strlcpy(ocr_dir, dir, sizeof ocr_dir);
	}
	SDL_SetAtomicInt(&recognising, on);
	return true;
#else
	(void)on;
	return false;
#endif
}

bool doc_recognising(void) { return SDL_GetAtomicInt(&recognising); }

static int ocr_interrupted(fz_context *ctx, void *unused, int percent)
{
	(void)ctx; (void)unused; (void)percent;
	return SDL_GetAtomicInt(&quitting); /* do not hold up quitting */
}

/* Reads the text in a page's pictures. NULL when it cannot. Tesseract takes
 * one page at a time. */
static PageText *recognise(fz_context *ctx, fz_display_list *list, const Page *p)
{
	fz_stext_page *st = NULL; fz_device *text = NULL, *ocr = NULL;
	PageText *t = NULL;
	fz_var(st); fz_var(text); fz_var(ocr); fz_var(t);
	SDL_LockMutex(ocr_lock);
	fz_try(ctx) {
		fz_rect box = fz_make_rect(p->ox, p->oy, p->ox + p->w, p->oy + p->h);
		st = fz_new_stext_page(ctx, box);
		text = fz_new_stext_device(ctx, st, NULL);
		/* 300 dots an inch, as scans are read best, but no more than 4000 across */
		float k = MIN(300.f / 72, 4000 / MAX(MAX(p->w, p->h), 1.f));
		ocr = fz_new_ocr_device(ctx, text, fz_scale(k, k), box, true, "eng", ocr_dir, ocr_interrupted, NULL);
		fz_run_display_list(ctx, list, ocr, fz_identity, fz_infinite_rect, NULL);
		fz_close_device(ctx, ocr);
		fz_close_device(ctx, text);
		t = text_from_stext(ctx, st, p->w, p->h, p->ox, p->oy);
	}
	fz_always(ctx) { fz_drop_device(ctx, ocr); fz_drop_device(ctx, text); fz_drop_stext_page(ctx, st); }
	fz_catch(ctx) fz_report_error(ctx);
	SDL_UnlockMutex(ocr_lock);
	return t;
}

static PageText *extract_list(fz_context *ctx, fz_display_list *list, const Page *p)
{
	PageText *t = NULL;
	fz_stext_page *st = NULL;
	fz_stext_options opt = {.flags = FZ_STEXT_CLIP};
	fz_var(st);
	fz_try(ctx) {
		st = fz_new_stext_page_from_display_list(ctx, list, &opt);
		t = text_from_stext(ctx, st, p->w, p->h, p->ox, p->oy);
	}
	fz_always(ctx) fz_drop_stext_page(ctx, st);
	fz_catch(ctx) { fz_ignore_error(ctx); t = xcalloc(1, sizeof *t); t->unit = 1; }
	if (t && !t->n && SDL_GetAtomicInt(&recognising)) {
		PageText *seen = recognise(ctx, list, p);
		if (seen) { free(t); t = seen; }
	}
	return t;
}

/* For searching: straight from the page, without building a display list. */
static PageText *extract_page(fz_context *ctx, Doc *d, int page, bool may_read)
{
	Page *p = &d->pages[page];
	PageText *t = NULL;
	fz_page *pg = NULL; fz_stext_page *st = NULL; fz_device *dev = NULL;
	fz_display_list *list = NULL;
	fz_stext_options opt = {.flags = FZ_STEXT_CLIP};
	fz_var(pg); fz_var(st); fz_var(dev); fz_var(list);
	SDL_LockMutex(d->lock);
	fz_try(ctx) {
		pg = fz_load_page(ctx, d->fz, page);
		st = fz_new_stext_page(ctx, fz_bound_page(ctx, pg));
		dev = fz_new_stext_device(ctx, st, &opt);
		fz_run_page(ctx, pg, dev, fz_identity, NULL);
		fz_close_device(ctx, dev);
		t = text_from_stext(ctx, st, p->w, p->h, p->ox, p->oy);
		if (t && !t->n && may_read && SDL_GetAtomicInt(&recognising)) list = fz_new_display_list_from_page(ctx, pg);
	}
	fz_always(ctx) { fz_drop_device(ctx, dev); fz_drop_stext_page(ctx, st); fz_drop_page(ctx, pg); }
	fz_catch(ctx) { fz_ignore_error(ctx); t = xcalloc(1, sizeof *t); t->unit = 1; }
	SDL_UnlockMutex(d->lock); /* reading a picture takes seconds: not under it */
	if (list) {
		PageText *seen = recognise(ctx, list, p);
		if (seen) { free(t); t = seen; }
		fz_drop_display_list(ctx, list);
	}
	return t;
}

/* ---- finding photos, which keep their colours on dark pages ---- */

typedef struct {
	fz_device super;
	fz_rect clip[64]; int depth;
	Rect *v; int n, cap;
} PhotoDev;

static void push_clip(PhotoDev *d, fz_rect r)
{
	if (d->depth < COUNT(d->clip) - 1) d->clip[d->depth + 1] = fz_intersect_rect(d->clip[d->depth], r);
	d->depth++;
}
static fz_rect top_clip(const PhotoDev *d) { return d->clip[MIN(d->depth, COUNT(d->clip) - 1)]; }
static void ph_clip_path(fz_context *c, fz_device *d, const fz_path *p, int eo, fz_matrix m, fz_rect s) { (void)eo; (void)s; push_clip((PhotoDev *)d, fz_bound_path(c, p, NULL, m)); }
static void ph_clip_stroke(fz_context *c, fz_device *d, const fz_path *p, const fz_stroke_state *st, fz_matrix m, fz_rect s) { (void)s; push_clip((PhotoDev *)d, fz_bound_path(c, p, st, m)); }
static void ph_clip_text(fz_context *c, fz_device *d, const fz_text *t, fz_matrix m, fz_rect s) { (void)s; push_clip((PhotoDev *)d, fz_bound_text(c, t, NULL, m)); }
static void ph_clip_stroke_text(fz_context *c, fz_device *d, const fz_text *t, const fz_stroke_state *st, fz_matrix m, fz_rect s) { (void)s; push_clip((PhotoDev *)d, fz_bound_text(c, t, st, m)); }
static void ph_clip_mask(fz_context *c, fz_device *d, fz_image *i, fz_matrix m, fz_rect s) { (void)c; (void)i; (void)s; push_clip((PhotoDev *)d, fz_transform_rect(fz_unit_rect, m)); }
static void ph_begin_mask(fz_context *c, fz_device *d, fz_rect a, int l, fz_colorspace *cs, const float *bc, fz_color_params cp) { (void)c; (void)l; (void)cs; (void)bc; (void)cp; push_clip((PhotoDev *)d, a); }
static void ph_pop(fz_context *c, fz_device *d) { (void)c; if (((PhotoDev *)d)->depth > 0) ((PhotoDev *)d)->depth--; }
static void ph_image(fz_context *c, fz_device *dev, fz_image *img, fz_matrix m, float alpha, fz_color_params cp)
{
	(void)c; (void)img; (void)alpha; (void)cp;
	PhotoDev *d = (PhotoDev *)dev;
	fz_rect r = fz_intersect_rect(fz_transform_rect(fz_unit_rect, m), top_clip(d));
	if (fz_is_empty_rect(r) || d->n >= 512) return;
	/* strips of one picture are common: merge neighbours that line up */
	for (int i = d->n - 1; i >= 0 && i >= d->n - 4; i--) {
		Rect *o = &d->v[i];
		bool cols = fabsf(o->x0 - r.x0) < 1 && fabsf(o->x1 - r.x1) < 1 && r.y0 <= o->y1 + 1 && r.y1 >= o->y0 - 1;
		bool rows = fabsf(o->y0 - r.y0) < 1 && fabsf(o->y1 - r.y1) < 1 && r.x0 <= o->x1 + 1 && r.x1 >= o->x0 - 1;
		if (cols || rows) { *o = (Rect){MIN(o->x0, r.x0), MIN(o->y0, r.y0), MAX(o->x1, r.x1), MAX(o->y1, r.y1)}; return; }
	}
	Rect n = {r.x0, r.y0, r.x1, r.y1};
	VEC_PUSH(d->v, d->n, d->cap, n);
}

static int find_photos(fz_context *ctx, fz_display_list *list, Rect **out)
{
	PhotoDev *d = NULL;
	fz_var(d);
	*out = NULL;
	int n = 0;
	fz_try(ctx) {
		d = fz_new_derived_device(ctx, PhotoDev);
		d->clip[0] = fz_infinite_rect;
		d->super.clip_path = ph_clip_path;
		d->super.clip_stroke_path = ph_clip_stroke;
		d->super.clip_text = ph_clip_text;
		d->super.clip_stroke_text = ph_clip_stroke_text;
		d->super.clip_image_mask = ph_clip_mask;
		d->super.begin_mask = ph_begin_mask;
		d->super.pop_clip = ph_pop;
		d->super.fill_image = ph_image;
		fz_run_display_list(ctx, list, &d->super, fz_identity, fz_infinite_rect, NULL);
		fz_close_device(ctx, &d->super);
	}
	fz_always(ctx) {
		if (d) { *out = d->v; n = d->n; fz_drop_device(ctx, &d->super); }
	}
	fz_catch(ctx) fz_ignore_error(ctx);
	return n;
}

/* ---- rendering ---- */

static fz_matrix page_matrix(const Page *p, float s, int rot)
{
	fz_matrix m = fz_concat(fz_translate(-p->ox, -p->oy), fz_scale(s, s));
	float w = p->w * s, h = p->h * s;
	if (rot == 1) return fz_concat(m, (fz_matrix){0, 1, -1, 0, h, 0});
	if (rot == 2) return fz_concat(m, (fz_matrix){-1, 0, 0, -1, w, h});
	if (rot == 3) return fz_concat(m, (fz_matrix){0, -1, 1, 0, 0, w});
	return m;
}

static uint8_t *raster(fz_context *ctx, fz_display_list *list, fz_matrix m, fz_irect box, fz_cookie *cookie, const Rect *photos, int np, bool *ok)
{
	int w = box.x1 - box.x0, h = box.y1 - box.y0;
	uint8_t *out = xrealloc(NULL, (size_t)w * (size_t)h * 4);
	fz_pixmap *pix = NULL; fz_device *dev = NULL;
	fz_var(pix); fz_var(dev);
	*ok = true;
	fz_try(ctx) {
		/* straight into the buffer to be uploaded: opaque RGBA, nothing to convert */
		pix = fz_new_pixmap_with_bbox_and_data(ctx, fz_device_rgb(ctx), box, NULL, 1, out);
		fz_clear_pixmap_with_value(ctx, pix, 255);
		dev = fz_new_draw_device(ctx, fz_identity, pix);
		fz_run_display_list(ctx, list, dev, m, fz_rect_from_irect(box), cookie);
		fz_close_device(ctx, dev);
	}
	fz_always(ctx) fz_drop_device(ctx, dev);
	fz_catch(ctx) { fz_ignore_error(ctx); *ok = pix != NULL; } /* keep whatever was drawn */
	if (!pix) { memset(out, 255, (size_t)w * (size_t)h * 4); return out; }
	for (int i = 0; i < np; i++) {
		fz_irect r = fz_round_rect(fz_transform_rect((fz_rect){photos[i].x0, photos[i].y0, photos[i].x1, photos[i].y1}, m));
		r = fz_intersect_irect(r, box);
		for (int y = r.y0; y < r.y1; y++)
			for (int x = r.x0; x < r.x1; x++) out[((y - box.y0) * w + (x - box.x0)) * 4 + 3] = 0;
	}
	fz_drop_pixmap(ctx, pix);
	return out;
}

/* Scans and white-background figures should turn dark with the page; only
 * pictures that are not mostly paper-white keep their colours. */
static int keep_photos(Rect *v, int n, const uint8_t *px, int w, int h, const Page *p, float s)
{
	int kept = 0;
	for (int i = 0; i < n; i++) {
		Rect r = {v[i].x0 - p->ox, v[i].y0 - p->oy, v[i].x1 - p->ox, v[i].y1 - p->oy};
		int x0 = CLAMP((int)(r.x0 * s), 0, w - 1), y0 = CLAMP((int)(r.y0 * s), 0, h - 1);
		int x1 = CLAMP((int)(r.x1 * s), x0 + 1, w), y1 = CLAMP((int)(r.y1 * s), y0 + 1, h);
		int white = 0, total = (x1 - x0) * (y1 - y0);
		if (total > w * h * 85 / 100) {
			/* A page that is one big image is a scan if it is mostly paper:
			 * bright and without much colour, though not always white. */
			int paper = 0;
			for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
				const uint8_t *c = px + (y * w + x) * 4;
				int hi = MAX(c[0], MAX(c[1], c[2])), lo = MIN(c[0], MIN(c[1], c[2]));
				paper += (c[0] * 3 + c[1] * 6 + c[2]) / 10 > 165 && hi - lo < 80;
			}
			if (paper * 100 > w * h * 45) continue;
		} else {
			for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
				const uint8_t *c = px + (y * w + x) * 4;
				white += MIN(c[0], MIN(c[1], c[2])) > 225;
			}
			if (white * 100 > total * 40) continue;
		}
		v[kept++] = v[i];
	}
	return kept;
}

#define MAX_LINKS 4096 /* of each kind, on one page */
#define MAX_LINK_BYTES (1 << 20) /* all of a page's addresses and notes */

static void do_page(fz_context *ctx, Doc *d, int page, fz_cookie *cookie)
{
	Page *p = &d->pages[page];
	Msg *m = msg_new(MSG_PAGE, d, page);
	fz_page *pg = NULL; fz_link *links = NULL;
	int cap = 0;
	size_t bytes = 0;
	fz_var(pg); fz_var(links); fz_var(bytes);

	SDL_LockMutex(d->lock);
	fz_try(ctx) {
		pg = fz_load_page(ctx, d->fz, page);
		m->list = fz_new_display_list_from_page(ctx, pg);
		m->ok = true;
		links = fz_load_links(ctx, pg);
		for (fz_link *l = links; l && m->nlinks < MAX_LINKS && bytes < MAX_LINK_BYTES; l = l->next) {
			Link k = {.r = {l->rect.x0 - p->ox, l->rect.y0 - p->oy, l->rect.x1 - p->ox, l->rect.y1 - p->oy}, .page = -1};
			if (!l->uri) continue;
			if (fz_is_external_link(ctx, l->uri)) {
				k.uri = xstrndup(l->uri, MAX_URI);
				bytes += strlen(k.uri);
			} else {
				float x = 0, y = 0;
				fz_location loc = fz_resolve_link(ctx, d->fz, l->uri, &x, &y);
				k.page = fz_page_number_from_location(ctx, d->fz, loc);
				if (k.page < 0 || k.page >= d->npages) continue;
				k.x = isfinite(x) ? x : 0;
				k.y = isfinite(y) ? y : 0;
			}
			VEC_PUSH(m->links, m->nlinks, cap, k);
		}
		/* notes to show and form fields to fill in come after the links */
		pdf_page *pp = pdf_page_from_fz_page(ctx, pg);
		for (pdf_annot *a = pp ? pdf_first_annot(ctx, pp) : NULL; a && m->nlinks < 2 * MAX_LINKS && bytes < 2 * MAX_LINK_BYTES; a = pdf_next_annot(ctx, a)) {
			if (!pdf_annot_has_quad_points(ctx, a) || !*pdf_annot_contents(ctx, a)) continue;
			fz_rect r = pdf_bound_annot(ctx, a);
			Link k = {.r = {r.x0 - p->ox, r.y0 - p->oy, r.x1 - p->ox, r.y1 - p->oy}, .page = LINK_MARK};
			k.uri = xstrndup(pdf_annot_contents(ctx, a), 4000);
			bytes += strlen(k.uri);
			VEC_PUSH(m->links, m->nlinks, cap, k);
		}
		for (pdf_annot *w = pp ? pdf_first_widget(ctx, pp) : NULL; w && m->nlinks < 3 * MAX_LINKS; w = pdf_next_widget(ctx, w)) {
			if (pdf_widget_is_readonly(ctx, w)) continue;
			fz_rect r = pdf_bound_widget(ctx, w);
			Link k = {.r = {r.x0 - p->ox, r.y0 - p->oy, r.x1 - p->ox, r.y1 - p->oy}, .page = LINK_FIELD};
			VEC_PUSH(m->links, m->nlinks, cap, k);
		}
	}
	fz_always(ctx) { fz_drop_link(ctx, links); fz_drop_page(ctx, pg); }
	fz_catch(ctx) fz_ignore_error(ctx);
	SDL_UnlockMutex(d->lock);

	if (m->list) {
		float s = MIN(360 / MAX(MAX(p->w, p->h) * .72f, 1), 4); /* a stamp-sized page stays small */
		m->w = CLAMP((int)ceilf(p->w * s), 1, 1024);
		m->h = CLAMP((int)ceilf(p->h * s), 1, 1024);
		fz_rect box = fz_empty_rect;
		fz_device *dev = NULL;
		fz_var(dev);
		fz_try(ctx) {
			dev = fz_new_bbox_device(ctx, &box);
			fz_run_display_list(ctx, m->list, dev, fz_identity, fz_infinite_rect, cookie);
			fz_close_device(ctx, dev);
		}
		fz_always(ctx) fz_drop_device(ctx, dev);
		fz_catch(ctx) fz_ignore_error(ctx);
		m->content = (Rect){0, 0, p->w, p->h};
		if (!fz_is_empty_rect(box) && !fz_is_infinite_rect(box)) {
			Rect c = {MAX(box.x0 - p->ox, 0), MAX(box.y0 - p->oy, 0), MIN(box.x1 - p->ox, p->w), MIN(box.y1 - p->oy, p->h)};
			if (c.x1 - c.x0 > p->w * .15f && c.y1 > c.y0) m->content = c;
		}
		m->nphotos = find_photos(ctx, m->list, &m->photos);
		bool ok;
		m->px = raster(ctx, m->list, page_matrix(p, s, 0), (fz_irect){0, 0, m->w, m->h}, cookie, NULL, 0, &ok);
		m->nphotos = keep_photos(m->photos, m->nphotos, m->px, m->w, m->h, p, s);
		for (int i = 0; m->photos && i < m->nphotos; i++) {
			Rect r = m->photos[i];
			for (int y = MAX(0, (int)((r.y0 - p->oy) * s)); y < MIN(m->h, (int)((r.y1 - p->oy) * s + .5f)); y++)
				for (int x = MAX(0, (int)((r.x0 - p->ox) * s)); x < MIN(m->w, (int)((r.x1 - p->ox) * s + .5f)); x++)
					m->px[(y * m->w + x) * 4 + 3] = 0;
		}
	}
	if (cancelled(cookie)) { /* scrolled away: throw it out, on this thread's context */
		fz_drop_display_list(ctx, m->list);
		m->list = NULL;
		m->doc = NULL;
		msg_free(m);
		return;
	}
	post(m);
}

static void do_tile(fz_context *ctx, const Want *w, fz_display_list *list, const Rect *photos, int np, fz_cookie *cookie)
{
	const Page *p = &w->doc->pages[w->page];
	bool side = w->rot & 1, ok;
	int pw = (int)ceilf((side ? p->h : p->w) * w->scale - .05f), ph = (int)ceilf((side ? p->w : p->h) * w->scale - .05f);
	fz_irect box = {w->tx * TILE, w->ty * TILE, MIN((w->tx + 1) * TILE, pw), MIN((w->ty + 1) * TILE, ph)};
	if (box.x1 <= box.x0 || box.y1 <= box.y0) return;
	uint8_t *px = raster(ctx, list, page_matrix(p, w->scale, w->rot), box, cookie, photos, np, &ok);
	if (cancelled(cookie)) { free(px); return; }
	Msg *m = msg_new(MSG_TILE, w->doc, w->page);
	m->px = px; m->w = box.x1 - box.x0; m->h = box.y1 - box.y0;
	m->scale = w->scale; m->rot = w->rot; m->tx = w->tx; m->ty = w->ty;
	post(m);
}

/* A small picture of a whole page, turned as the reader has it, for the sheet. */
static void do_thumb(fz_context *ctx, const Want *w, fz_display_list *list, fz_cookie *cookie)
{
	const Page *p = &w->doc->pages[w->page];
	fz_display_list *made = NULL; fz_page *pg = NULL;
	fz_var(made); fz_var(pg);
	if (!list) {
		SDL_LockMutex(w->doc->lock);
		fz_try(ctx) {
			pg = fz_load_page(ctx, w->doc->fz, w->page);
			made = fz_new_display_list_from_page(ctx, pg);
		}
		fz_always(ctx) fz_drop_page(ctx, pg);
		fz_catch(ctx) fz_ignore_error(ctx);
		SDL_UnlockMutex(w->doc->lock);
		list = made;
	}
	bool side = w->rot & 1, ok = false;
	int pw = MAX(1, (int)ceilf((side ? p->h : p->w) * w->scale - .05f)), ph = MAX(1, (int)ceilf((side ? p->w : p->h) * w->scale - .05f));
	uint8_t *px = list ? raster(ctx, list, page_matrix(p, w->scale, w->rot), (fz_irect){0, 0, pw, ph}, cookie, NULL, 0, &ok) : NULL;
	fz_drop_display_list(ctx, made);
	if (cancelled(cookie)) { free(px); return; }
	if (!px) { /* a blank stands for a broken page */
		px = xrealloc(NULL, 4);
		memset(px, 255, 4);
		pw = ph = 1;
	}
	Msg *m = msg_new(MSG_THUMB, w->doc, w->page);
	m->px = px; m->w = pw; m->h = ph;
	m->scale = w->scale; m->rot = w->rot;
	post(m);
}

static bool page_running(const Doc *d)
{
	for (int j = 0; j < nworkers; j++)
		if (q.jobs[j].active && (q.jobs[j].w.kind == WANT_PAGE || q.jobs[j].w.kind == WANT_THUMB) && q.jobs[j].w.doc == d) return true;
	return false;
}

static bool text_running(void)
{
	for (int i = 0; i < MAX_WORKERS; i++) if (q.jobs[i].active && q.jobs[i].w.kind == WANT_TEXT) return true;
	return false;
}

static int SDLCALL worker(void *arg)
{
	Job *job = &q.jobs[(intptr_t)arg];
	fz_context *ctx = clone_ctx();
	SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
	SDL_LockMutex(q.m);
	while (!q.quit) {
		int i = 0;
		while (i < q.nwants && (((q.wants[i].kind == WANT_PAGE || q.wants[i].kind == WANT_THUMB) && page_running(q.wants[i].doc)) ||
			/* reading a picture takes seconds: the other workers keep drawing */
			(q.wants[i].kind == WANT_TEXT && SDL_GetAtomicInt(&recognising) && text_running()) ||
			((q.wants[i].kind == WANT_TILE || q.wants[i].kind == WANT_TEXT) && !q.wants[i].doc->pages[q.wants[i].page].list))) i++;
		if (i == q.nwants) { SDL_WaitCondition(q.cv, q.m); continue; }
		Want w = q.wants[i];
		memmove(q.wants + i, q.wants + i + 1, (size_t)(--q.nwants - i) * sizeof w);
		job->w = w;
		job->active = true;
		memset(&job->cookie, 0, sizeof job->cookie);
		doc_ref(w.doc);
		Page *p = &w.doc->pages[w.page];
		fz_display_list *list = NULL; Rect *photos = NULL; int np = 0;
		if (w.kind != WANT_PAGE && (w.kind != WANT_THUMB || p->list)) {
			list = fz_keep_display_list(ctx, p->list);
			np = p->nphotos;
			if (np) { photos = xrealloc(NULL, (size_t)np * sizeof *photos); memcpy(photos, p->photos, (size_t)np * sizeof *photos); }
		}
		SDL_UnlockMutex(q.m);

		if (w.kind == WANT_PAGE) do_page(ctx, w.doc, w.page, &job->cookie);
		else if (w.kind == WANT_TILE) do_tile(ctx, &w, list, photos, np, &job->cookie);
		else if (w.kind == WANT_THUMB) do_thumb(ctx, &w, list, &job->cookie);
		else { Msg *m = msg_new(MSG_TEXT, w.doc, w.page); m->text = extract_list(ctx, list, p); post(m); }
		fz_drop_display_list(ctx, list);
		free(photos);

		SDL_LockMutex(q.m);
		job->active = false;
		if (cancelled(&job->cookie)) wake(); /* only now can it be asked for again */
		if (w.kind == WANT_PAGE || w.kind == WANT_THUMB) SDL_BroadcastCondition(q.cv); /* the document is free again */
		SDL_UnlockMutex(q.m);
		doc_unref(w.doc, ctx);
		SDL_LockMutex(q.m);
	}
	SDL_UnlockMutex(q.m);
	fz_drop_context(ctx);
	return 0;
}

/* ---- opening ---- */

static void measure(fz_context *ctx, Doc *d)
{
	pdf_document *pdf = pdf_document_from_fz_document(ctx, d->fz);
	bool tree = false;
	fz_var(tree);
	if (pdf) {
		fz_try(ctx) { pdf_load_page_tree(ctx, pdf); tree = true; }
		fz_catch(ctx) fz_ignore_error(ctx);
	}
	for (int i = 0; i < d->npages && !SDL_GetAtomicInt(&d->dead); i++) {
		Page *p = &d->pages[i];
		fz_page *pg = NULL;
		fz_rect r = {0, 0, 612, 792};
		fz_var(pg);
		fz_try(ctx) {
			if (tree) { /* far cheaper than loading every page */
				fz_matrix m;
				pdf_page_obj_transform(ctx, pdf_lookup_page_obj(ctx, pdf, i), &r, &m);
				r = fz_transform_rect(r, m);
			} else {
				pg = fz_load_page(ctx, d->fz, i);
				r = fz_bound_page(ctx, pg);
			}
		}
		fz_always(ctx) fz_drop_page(ctx, pg);
		fz_catch(ctx) { fz_ignore_error(ctx); r = (fz_rect){0, 0, 612, 792}; }
		p->ox = r.x0; p->oy = r.y0;
		p->w = r.x1 - r.x0; p->h = r.y1 - r.y0;
		if (!(p->w >= 1 && p->h >= 1 && p->w <= MAX_PAGE_PT && p->h <= MAX_PAGE_PT && isfinite(p->ox) && isfinite(p->oy))) {
			p->ox = p->oy = 0; p->w = 612; p->h = 792;
		}
	}
	if (tree) pdf_drop_page_tree(ctx, pdf);
}

static void flatten(fz_context *ctx, Doc *d, fz_outline *o, int level, Msg *m, int *cap)
{
	for (; o && level < 32; o = o->next) {
		int page = fz_page_number_from_location(ctx, d->fz, o->page);
		if (o->title && page >= 0 && page < d->npages) {
			char *t = xstrndup(o->title, MAX_LABEL);
			for (char *c = t; *c; c++) if ((uint8_t)*c < 32) *c = ' ';
			TocItem it = {t, level, page, isfinite(o->y) ? o->y : 0};
			VEC_PUSH(m->toc, m->ntoc, *cap, it);
		}
		flatten(ctx, d, o->down, level + 1, m, cap);
	}
}

static int SDLCALL opener(void *arg)
{
	Doc *d = arg;
	fz_context *ctx = clone_ctx();
	int result = MSG_OPENED;
	fz_buffer *buf = NULL;
	fz_var(buf);
	SDL_LockMutex(d->lock);
	fz_try(ctx) {
		/* Keep reasonable files in memory: programs like pdflatex rewrite them
		 * in place, and lazy reads from a half-written file would be garbage. */
		if (d->size > 0 && d->size <= IN_MEMORY_LIMIT) {
			buf = fz_read_file(ctx, d->path);
			d->fz = fz_open_document_with_buffer(ctx, d->path, buf);
		} else {
			d->fz = fz_open_document(ctx, d->path);
		}
		if (fz_needs_password(ctx, d->fz) && (!d->password || !fz_authenticate_password(ctx, d->fz, d->password))) {
			result = MSG_LOCKED;
		} else {
			char title[512] = "";
			fz_lookup_metadata(ctx, d->fz, FZ_META_INFO_TITLE, title, sizeof title);
			d->title = xstrdup(title);
			d->npages = fz_count_pages(ctx, d->fz);
			d->pdf = pdf_document_from_fz_document(ctx, d->fz) != NULL;
			if (d->npages < 1) fz_throw(ctx, FZ_ERROR_FORMAT, "it has no pages");
			if (d->npages > MAX_PAGES) { d->npages = 0; fz_throw(ctx, FZ_ERROR_FORMAT, "it claims too many pages"); }
			d->pages = xcalloc((size_t)d->npages, sizeof *d->pages);
			measure(ctx, d);
		}
	}
	fz_always(ctx) fz_drop_buffer(ctx, buf);
	fz_catch(ctx) {
		SDL_strlcpy(d->error, fz_caught_message(ctx), sizeof d->error);
		fz_ignore_error(ctx);
		result = MSG_OPEN_FAILED;
	}
	SDL_UnlockMutex(d->lock);
	post(msg_new(result, d, 0));

	if (result == MSG_OPENED && !SDL_GetAtomicInt(&d->dead)) {
		Msg *m = msg_new(MSG_TOC, d, 0);
		fz_outline *o = NULL;
		int cap = 0;
		fz_var(o);
		SDL_LockMutex(d->lock);
		fz_try(ctx) { o = fz_load_outline(ctx, d->fz); flatten(ctx, d, o, 0, m, &cap); }
		fz_always(ctx) fz_drop_outline(ctx, o);
		fz_catch(ctx) fz_ignore_error(ctx);
		SDL_UnlockMutex(d->lock);
		post(m);
	}
	doc_unref(d, ctx);
	fz_drop_context(ctx);
	SDL_AddAtomicInt(&openers, -1);
	return 0;
}

Doc *doc_open(const char *path, const char *password, Doc *replaces)
{
	Doc *d = xcalloc(1, sizeof *d);
	SDL_SetAtomicInt(&d->refs, 2); /* the caller and the opener thread */
	d->lock = SDL_CreateMutex();
	d->path = xstrdup(path);
	d->password = password ? xstrdup(password) : NULL;
	d->cur_page = -1;
	d->fit = cfg.default_fit;
	d->s = d->ts = 1;
	for (int i = 0; i < 26; i++) d->marks[i].page = -1;
	plat_stat(path, &d->mtime, &d->size, NULL);
	d->seen_mtime = d->read_mtime = d->mtime; d->seen_size = d->read_size = d->size;
	if (replaces) { doc_ref(replaces); d->replaces = replaces; }
	SDL_AddAtomicInt(&openers, 1);
	SDL_Thread *t = SDL_CreateThread(opener, "open", d);
	if (t) SDL_DetachThread(t);
	else { SDL_AddAtomicInt(&openers, -1); doc_unref(d, main_ctx); SDL_strlcpy(d->error, "cannot start a thread", sizeof d->error); d->state = DOC_FAILED; }
	return d;
}

void doc_ref(Doc *d) { SDL_AddAtomicInt(&d->refs, 1); }

void doc_unref(Doc *d, fz_context *ctx)
{
	if (SDL_AddAtomicInt(&d->refs, -1) != 1) return;
	for (int i = 0; i < d->npages && d->pages; i++) {
		Page *p = &d->pages[i];
		fz_drop_display_list(ctx, p->list);
		links_free(p->links, p->nlinks);
		free(p->photos); free(p->text); free(p->hits);
	}
	fz_drop_document(ctx, d->fz);
	if (d->replaces) doc_unref(d->replaces, ctx);
	for (int i = 0; i < d->ntoc; i++) free(d->toc[i].title);
	free(d->toc); free(d->pages); free(d->rows); free(d->jumps);
	free(d->path); free(d->title); free(d->password);
	SDL_DestroyMutex(d->lock);
	free(d);
}

/* Only textures belong to the main thread; the rest goes with the last job. */
void doc_close(Doc *d)
{
	SDL_SetAtomicInt(&d->dead, 1);
	work_want(NULL, 0);
	view_forget(d);
	/* Before that the opener may still be filling the pages in. */
	if (d->state == DOC_READY)
		for (int i = 0; i < d->npages; i++) { gfx_tex_free(d->pages[i].preview); d->pages[i].preview = 0; }
	doc_unref(d, main_ctx);
}

/* Workers read these fields under the queue lock, so they change under it too. */
void doc_take_page(Msg *m)
{
	Page *p = &m->doc->pages[m->page];
	SDL_LockMutex(q.m);
	p->list = m->list; p->photos = m->photos; p->nphotos = m->nphotos;
	p->state = m->ok ? ST_READY : ST_FAILED;
	SDL_UnlockMutex(q.m);
	p->links = m->links; p->nlinks = m->nlinks;
	p->content = m->content;
	m->list = NULL; m->photos = NULL; m->links = NULL; m->nlinks = 0;
}

void doc_take_text(Msg *m)
{
	Page *p = &m->doc->pages[m->page];
	if (p->text) return;
	SDL_LockMutex(q.m);
	p->text = m->text;
	if (p->text) m->doc->text_bytes += sizeof *p->text + (size_t)p->text->n * sizeof(Char);
	SDL_UnlockMutex(q.m);
	m->text = NULL;
}

void doc_need_text(Doc *d, int page)
{
	Msg m = {.doc = d, .page = page};
	if (d->pages[page].text) return;
	m.text = extract_page(main_ctx, d, page, false);
	/* a picture is read by the workers, when the page is on screen */
	if (m.text->n || !SDL_GetAtomicInt(&recognising)) doc_take_text(&m);
	free(m.text);
}

void doc_evict_page(Page *p)
{
	SDL_LockMutex(q.m);
	fz_drop_display_list(main_ctx, p->list);
	p->list = NULL;
	free(p->photos); p->photos = NULL; p->nphotos = 0;
	p->state = ST_NONE;
	SDL_UnlockMutex(q.m);
	links_free(p->links, p->nlinks);
	p->links = NULL; p->nlinks = 0;
	gfx_tex_free(p->preview);
	p->preview = 0;
}

/* ---- search ---- */

void search_start(Doc *d, const char *query, int from, int dir, int gen)
{
	SDL_SetAtomicInt(&search_gen, gen);
	SDL_LockMutex(q.m);
	Doc *old = q.search.doc;
	q.search.doc = d;
	if (d) doc_ref(d);
	SDL_strlcpy(q.search.query, query, sizeof q.search.query);
	q.search.from = from; q.search.dir = dir; q.search.gen = gen; q.search.fresh = d != NULL;
	SDL_SignalCondition(q.search_cv);
	SDL_UnlockMutex(q.m);
	if (old) doc_unref(old, main_ctx);
}

static int SDLCALL search_thread(void *arg)
{
	(void)arg;
	fz_context *ctx = clone_ctx();
	SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
	SDL_LockMutex(q.m);
	while (!q.quit) {
		if (!q.search.fresh) { SDL_WaitCondition(q.search_cv, q.m); continue; }
		Doc *d = q.search.doc;
		int from = q.search.from, dir = q.search.dir, gen = q.search.gen, nq;
		uint32_t query[256]; bool exact;
		nq = parse_query(q.search.query, query, &exact);
		q.search.doc = NULL; q.search.fresh = false; /* we own the reference now */
		SDL_UnlockMutex(q.m);

		int i = 0;
		for (; i < d->npages; i++) {
			if (SDL_GetAtomicInt(&search_gen) != gen || SDL_GetAtomicInt(&d->dead) || SDL_GetAtomicInt(&quitting)) break;
			int page = (from + dir * i + d->npages) % d->npages;
			SDL_LockMutex(q.m);
			PageText *t = d->pages[page].text; /* once set it lives as long as the document */
			size_t held = d->text_bytes;
			SDL_UnlockMutex(q.m);
			PageText *mine = t ? NULL : extract_page(ctx, d, page, true);
			Range *hits;
			int n = text_find(t ? t : mine, query, nq, exact, &hits);
			if (mine && text_worth_keeping(held, n)) { Msg *m = msg_new(MSG_TEXT, d, page); m->text = mine; post(m); }
			else free(mine);
			if (n) { Msg *m = msg_new(MSG_HITS, d, page); m->hits = hits; m->nhits = n; m->gen = gen; post(m); }
		}
		if (i == d->npages) { Msg *m = msg_new(MSG_SEARCH_END, d, 0); m->gen = gen; post(m); }
		doc_unref(d, ctx);
		SDL_LockMutex(q.m);
	}
	SDL_UnlockMutex(q.m);
	fz_drop_context(ctx);
	return 0;
}

/* ---- looking for documents on disk ---- */

typedef struct { Msg *m; int cap, total; } Scan;

static bool is_document(const char *path)
{
	static const char *const ext[] = {".pdf", ".epub", ".xps", ".oxps", ".cbz"};
	const char *dot = strrchr(path_base(path), '.');
	for (int i = 0; dot && i < COUNT(ext); i++) if (!SDL_strcasecmp(dot, ext[i])) return true;
	return false;
}

static bool scan_found(void *user, const char *path, bool is_dir)
{
	Scan *s = user;
	if (SDL_GetAtomicInt(&quitting) || s->total >= 100000) return false;
	if (is_dir || !is_document(path)) return true;
	VEC_PUSH(s->m->files, s->m->nfiles, s->cap, xstrdup(path));
	s->total++;
	if (s->m->nfiles == 256) { post(s->m); s->m = msg_new(MSG_FILES, NULL, 0); s->cap = 0; }
	return true;
}

static int SDLCALL scanner(void *arg)
{
	(void)arg;
	SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
	Scan s = {.m = msg_new(MSG_FILES, NULL, 0)};
	for (int i = 0; i < cfg.nsearch; i++) plat_scan(cfg.search_dirs[i], 10, scan_found, &s);
	const char *home = plat_home();
	if (!cfg.nsearch && home) plat_scan(home, 8, scan_found, &s);
	s.m->ok = true; /* last batch */
	post(s.m);
	SDL_SetAtomicInt(&scanning, 0);
	return 0;
}

bool scan_start(void)
{
	if (SDL_SetAtomicInt(&scanning, 1)) return false;
	SDL_Thread *t = SDL_CreateThread(scanner, "scan", NULL);
	if (!t) { SDL_SetAtomicInt(&scanning, 0); return false; }
	SDL_DetachThread(t);
	return true;
}

/* ---- start and stop ---- */

bool work_init(void)
{
	for (int i = 0; i < FZ_LOCK_MAX; i++) fz_mutex[i] = SDL_CreateMutex();
	seed_lock = SDL_CreateMutex();
	ocr_lock = SDL_CreateMutex();
	static fz_locks_context locks = {NULL, lock_fn, unlock_fn};
	seed_ctx = fz_new_context(NULL, &locks, 96 << 20);
	if (!seed_ctx) return false;
	fz_set_warning_callback(seed_ctx, quiet, NULL);
	fz_set_error_callback(seed_ctx, quiet, NULL);
	fz_try(seed_ctx) fz_register_document_handlers(seed_ctx);
	fz_catch(seed_ctx) return false;
	main_ctx = clone_ctx();
	q.m = SDL_CreateMutex();
	q.cv = SDL_CreateCondition();
	q.search_cv = SDL_CreateCondition();
	nworkers = CLAMP(SDL_GetNumLogicalCPUCores() - 1, 2, MAX_WORKERS);
	for (int i = 0; i < nworkers; i++) workers[i] = SDL_CreateThread(worker, "render", (void *)(intptr_t)i);
	searcher = SDL_CreateThread(search_thread, "search", NULL);
	return true;
}

void work_quit(void)
{
	SDL_SetAtomicInt(&quitting, 1);
	SDL_LockMutex(q.m);
	q.quit = true;
	q.nwants = 0;
	for (int i = 0; i < nworkers; i++) cancel(&q.jobs[i].cookie);
	SDL_BroadcastCondition(q.cv);
	SDL_BroadcastCondition(q.search_cv);
	SDL_UnlockMutex(q.m);
	for (int i = 0; i < nworkers; i++) SDL_WaitThread(workers[i], NULL);
	SDL_WaitThread(searcher, NULL);
	/* An opener stuck in a huge file must not keep a closed window alive. */
	for (int i = 0; i < 50 && (SDL_GetAtomicInt(&openers) || SDL_GetAtomicInt(&scanning)); i++) SDL_Delay(10);
	if (SDL_GetAtomicInt(&openers) || SDL_GetAtomicInt(&scanning)) return;
	Msg *m;
	int n = 0;
	while ((m = work_next(1 << 30, &n))) msg_free(m);
	if (q.search.doc) doc_unref(q.search.doc, main_ctx);
	free(q.wants);
	fz_drop_context(main_ctx);
	fz_drop_context(seed_ctx);
}
