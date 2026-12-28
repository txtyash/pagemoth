/* Changing a PDF: marks on text, notes, form fields, and writing the file back.
 * Nothing here knows about the window. The caller holds the document's lock.
 *
 * Points and rects are in page space as the rest of the program has it: points,
 * unrotated, from the page's top left corner (ox, oy in MuPDF's terms). */
#include "pagemoth.h"
#include <mupdf/pdf.h>
#include <stdlib.h>
#include <string.h>

static const enum pdf_annot_type mark_types[] = {PDF_ANNOT_HIGHLIGHT, PDF_ANNOT_UNDERLINE, PDF_ANNOT_STRIKE_OUT};
static const float mark_colors[][3] = {{1, .83f, .25f}, {.1f, .55f, .3f}, {.86f, .2f, .18f}};

static bool is_markup(enum pdf_annot_type t)
{
	return t == PDF_ANNOT_HIGHLIGHT || t == PDF_ANNOT_UNDERLINE || t == PDF_ANNOT_STRIKE_OUT || t == PDF_ANNOT_SQUIGGLY;
}

/* Lines of a selection touch their neighbours: only a real overlap counts. */
static bool covers(fz_rect a, const Rect *b)
{
	float w = MIN(a.x1, b->x1) - MAX(a.x0, b->x0), h = MIN(a.y1, b->y1) - MAX(a.y0, b->y0);
	return w > .5f && h > MIN(a.y1 - a.y0, b->y1 - b->y0) * .4f;
}

/* The first mark of one of these kinds under any of the rects. */
static pdf_annot *mark_under(fz_context *ctx, pdf_page *pg, const Rect *r, int n, int kind)
{
	for (pdf_annot *a = pdf_first_annot(ctx, pg); a; a = pdf_next_annot(ctx, a)) {
		enum pdf_annot_type t = pdf_annot_type(ctx, a);
		if (!is_markup(t) || (kind >= 0 && t != mark_types[kind])) continue;
		for (int q = 0; q < pdf_annot_quad_point_count(ctx, a); q++) {
			fz_rect box = fz_rect_from_quad(pdf_annot_quad_point(ctx, a, q));
			for (int i = 0; i < n; i++) if (covers(box, &r[i])) return a;
		}
	}
	return NULL;
}

static void add_mark(fz_context *ctx, pdf_page *pg, const Rect *r, int n, int kind, const char *note)
{
	fz_quad *q = fz_malloc_array(ctx, n, fz_quad);
	for (int i = 0; i < n; i++) q[i] = fz_quad_from_rect((fz_rect){r[i].x0, r[i].y0, r[i].x1, r[i].y1});
	pdf_annot *a = NULL;
	fz_var(a);
	fz_try(ctx) {
		a = pdf_create_annot(ctx, pg, mark_types[kind]);
		pdf_set_annot_quad_points(ctx, a, n, q);
		pdf_set_annot_color(ctx, a, 3, mark_colors[kind]);
		if (note) pdf_set_annot_contents(ctx, a, note);
		pdf_update_annot(ctx, a);
	}
	fz_always(ctx) { pdf_drop_annot(ctx, a); fz_free(ctx, q); }
	fz_catch(ctx) fz_rethrow(ctx);
}

/* Whether a mark of this kind already runs the length of the rect. */
static bool has_mark(fz_context *ctx, pdf_page *pg, Rect r, int kind)
{
	for (pdf_annot *a = pdf_first_annot(ctx, pg); a; a = pdf_next_annot(ctx, a)) {
		enum pdf_annot_type t = pdf_annot_type(ctx, a);
		if (!is_markup(t) || (kind >= 0 && t != mark_types[kind])) continue;
		for (int q = 0; q < pdf_annot_quad_point_count(ctx, a); q++) {
			fz_rect box = fz_rect_from_quad(pdf_annot_quad_point(ctx, a, q));
			if (covers(box, &r) && MIN(box.x1, r.x1) - MAX(box.x0, r.x0) > .9f * (r.x1 - r.x0)) return true;
		}
	}
	return false;
}

bool edit_marked(fz_context *ctx, pdf_document *pdf, int page, const Rect *r, int n, int kind)
{
	pdf_page *pg = NULL;
	bool found = false;
	fz_var(pg); fz_var(found);
	fz_try(ctx) {
		pg = pdf_load_page(ctx, pdf, page);
		found = n > 0;
		for (int i = 0; i < n && found; i++) found = has_mark(ctx, pg, r[i], kind);
	}
	fz_always(ctx) fz_drop_page(ctx, (fz_page *)pg);
	fz_catch(ctx) fz_ignore_error(ctx);
	return found;
}

bool edit_mark(fz_context *ctx, pdf_document *pdf, int page, const Rect *r, int n, int kind, bool remove, const char *note)
{
	pdf_page *pg = NULL;
	bool ok = false;
	fz_var(pg); fz_var(ok);
	if (n < 1) return true;
	fz_try(ctx) {
		pg = pdf_load_page(ctx, pdf, page);
		if (remove) {
			for (pdf_annot *a; (a = mark_under(ctx, pg, r, n, kind));) pdf_delete_annot(ctx, pg, a);
		} else if (note) { /* a note goes on the mark that is there, or on a new one */
			pdf_annot *a = mark_under(ctx, pg, r, n, -1);
			if (a) { pdf_set_annot_contents(ctx, a, note); pdf_update_annot(ctx, a); }
			else add_mark(ctx, pg, r, n, kind, note);
		} else {
			add_mark(ctx, pg, r, n, kind, NULL);
		}
		ok = true;
	}
	fz_always(ctx) fz_drop_page(ctx, (fz_page *)pg);
	fz_catch(ctx) fz_ignore_error(ctx);
	return ok;
}

char *edit_note(fz_context *ctx, pdf_document *pdf, int page, const Rect *r, int n)
{
	pdf_page *pg = NULL;
	char *text = NULL;
	fz_var(pg); fz_var(text);
	fz_try(ctx) {
		pg = pdf_load_page(ctx, pdf, page);
		pdf_annot *a = mark_under(ctx, pg, r, n, -1);
		if (a) text = xstrdup(pdf_annot_contents(ctx, a));
	}
	fz_always(ctx) fz_drop_page(ctx, (fz_page *)pg);
	fz_catch(ctx) fz_ignore_error(ctx);
	return text;
}

/* ---- form fields ---- */

static pdf_annot *widget_at(fz_context *ctx, pdf_page *pg, float x, float y)
{
	pdf_annot *found = NULL; /* the last drawn is the one on top */
	for (pdf_annot *w = pdf_first_widget(ctx, pg); w; w = pdf_next_widget(ctx, w)) {
		fz_rect r = pdf_bound_widget(ctx, w);
		if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) found = w;
	}
	return found;
}

static int field_kind(fz_context *ctx, pdf_annot *w)
{
	if (pdf_widget_is_readonly(ctx, w)) return FIELD_NONE;
	switch (pdf_widget_type(ctx, w)) {
	case PDF_WIDGET_TYPE_CHECKBOX: case PDF_WIDGET_TYPE_RADIOBUTTON: return FIELD_TOGGLE;
	case PDF_WIDGET_TYPE_TEXT: return FIELD_TEXT;
	case PDF_WIDGET_TYPE_COMBOBOX: case PDF_WIDGET_TYPE_LISTBOX: return FIELD_CHOICE;
	default: return FIELD_NONE;
	}
}

void edit_field_free(Field_info *f)
{
	for (int i = 0; i < f->noptions; i++) { free(f->options[i]); free(f->exports[i]); }
	free(f->options); free(f->exports); free(f->value);
	*f = (Field_info){0};
}

bool edit_field(fz_context *ctx, pdf_document *pdf, int page, float x, float y, Field_info *out)
{
	pdf_page *pg = NULL;
	const char **opts = NULL;
	fz_var(pg); fz_var(opts);
	*out = (Field_info){0};
	fz_try(ctx) {
		pg = pdf_load_page(ctx, pdf, page);
		pdf_annot *w = widget_at(ctx, pg, x, y);
		if (w) out->kind = field_kind(ctx, w);
		if (out->kind == FIELD_TEXT) out->value = xstrdup(pdf_annot_field_value(ctx, w));
		if (out->kind == FIELD_CHOICE) {
			/* MuPDF writes every option there is, so there must be room for all */
			int all = MAX(pdf_choice_widget_options(ctx, w, 0, NULL), 0), n = MIN(all, 2000);
			opts = fz_calloc(ctx, (size_t)MAX(all, 1) * 2, sizeof *opts);
			if (all) { pdf_choice_widget_options(ctx, w, 0, opts); pdf_choice_widget_options(ctx, w, 1, opts + all); }
			out->options = xcalloc((size_t)MAX(n, 1), sizeof *out->options);
			out->exports = xcalloc((size_t)MAX(n, 1), sizeof *out->exports);
			for (int i = 0; i < n; i++) {
				out->options[i] = xstrndup(opts[i] ? opts[i] : "", MAX_LABEL);
				out->exports[i] = xstrdup(opts[all + i] ? opts[all + i] : "");
				out->noptions++;
			}
		}
	}
	fz_always(ctx) { fz_free(ctx, opts); fz_drop_page(ctx, (fz_page *)pg); }
	fz_catch(ctx) { fz_ignore_error(ctx); edit_field_free(out); }
	return out->kind != FIELD_NONE;
}

bool edit_field_set(fz_context *ctx, pdf_document *pdf, int page, float x, float y, const char *value)
{
	pdf_page *pg = NULL;
	bool ok = false;
	fz_var(pg); fz_var(ok);
	fz_try(ctx) {
		pg = pdf_load_page(ctx, pdf, page);
		pdf_annot *w = widget_at(ctx, pg, x, y);
		switch (w ? field_kind(ctx, w) : FIELD_NONE) {
		case FIELD_TOGGLE: ok = pdf_toggle_widget(ctx, w); break;
		case FIELD_TEXT: ok = pdf_set_text_field_value(ctx, w, value); break;
		case FIELD_CHOICE: ok = pdf_set_choice_field_value(ctx, w, value); break;
		default: break;
		}
		if (ok) pdf_update_widget(ctx, w);
	}
	fz_always(ctx) fz_drop_page(ctx, (fz_page *)pg);
	fz_catch(ctx) { fz_ignore_error(ctx); ok = false; }
	return ok;
}

/* ---- whole pages ---- */

bool edit_page_turn(fz_context *ctx, pdf_document *pdf, int page, int degrees)
{
	bool ok = false;
	fz_var(ok);
	fz_try(ctx) {
		pdf_obj *obj = pdf_lookup_page_obj(ctx, pdf, page);
		int now = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, obj, PDF_NAME(Rotate)));
		pdf_dict_put_int(ctx, obj, PDF_NAME(Rotate), ((now + degrees) % 360 + 360) % 360);
		ok = true;
	}
	fz_catch(ctx) fz_ignore_error(ctx);
	return ok;
}

/* Takes everything that can hold what was on a page out of an object. */
static void scrub(fz_context *ctx, pdf_obj *obj)
{
	pdf_obj *const gone[] = {PDF_NAME(Contents), PDF_NAME(Resources), PDF_NAME(Annots), PDF_NAME(AP), PDF_NAME(V), PDF_NAME(DV), PDF_NAME(RV),
		PDF_NAME(Thumb), PDF_NAME(PieceInfo), PDF_NAME(Metadata), PDF_NAME(P)};
	for (int i = 0; i < COUNT(gone); i++) pdf_dict_del(ctx, obj, gone[i]);
}

bool edit_page_delete(fz_context *ctx, pdf_document *pdf, int page)
{
	bool ok = false;
	fz_var(ok);
	fz_try(ctx) {
		int n = pdf_count_pages(ctx, pdf);
		if (n > 1 && page >= 0 && page < n) {
			/* Bookmarks, links and form fields may still refer to the page,
			 * which would keep it and its words in the file: empty it. */
			pdf_obj *obj = pdf_lookup_page_obj(ctx, pdf, page);
			pdf_obj *annots = pdf_dict_get(ctx, obj, PDF_NAME(Annots));
			for (int i = 0; i < pdf_array_len(ctx, annots); i++) {
				pdf_obj *a = pdf_array_get(ctx, annots, i);
				scrub(ctx, a);
				pdf_obj *parent = pdf_dict_get(ctx, a, PDF_NAME(Parent));
				/* a field with this one widget keeps its value one level up */
				if (pdf_array_len(ctx, pdf_dict_get(ctx, parent, PDF_NAME(Kids))) == 1) scrub(ctx, parent);
			}
			pdf_delete_page(ctx, pdf, page);
			scrub(ctx, obj);
			ok = true;
		}
	}
	fz_catch(ctx) fz_ignore_error(ctx);
	return ok;
}

bool edit_page_move(fz_context *ctx, pdf_document *pdf, int from, int to)
{
	pdf_obj *obj = NULL;
	bool ok = false;
	fz_var(obj); fz_var(ok);
	fz_try(ctx) {
		int n = pdf_count_pages(ctx, pdf);
		if (from >= 0 && from < n && to >= 0 && to < n && from != to) {
			obj = pdf_keep_obj(ctx, pdf_lookup_page_obj(ctx, pdf, from));
			/* what a page inherits from the tree must come along */
			pdf_flatten_inheritable_page_items(ctx, obj);
			pdf_delete_page(ctx, pdf, from);
			pdf_insert_page(ctx, pdf, to, obj);
			ok = true;
		}
	}
	fz_always(ctx) pdf_drop_obj(ctx, obj);
	fz_catch(ctx) fz_ignore_error(ctx);
	return ok;
}

/* All the pages of another PDF, before page `at`. Returns how many, or -1. */
int edit_insert(fz_context *ctx, pdf_document *pdf, int at, const char *path, char *error, size_t cap)
{
	pdf_document *src = NULL;
	pdf_graft_map *map = NULL;
	int added = -1;
	fz_var(src); fz_var(map); fz_var(added);
	fz_try(ctx) {
		src = pdf_open_document(ctx, path);
		if (pdf_needs_password(ctx, src)) fz_throw(ctx, FZ_ERROR_ARGUMENT, "it needs a password");
		if (!fz_has_permission(ctx, (fz_document *)src, FZ_PERMISSION_COPY)) fz_throw(ctx, FZ_ERROR_ARGUMENT, "it does not allow copying");
		int n = pdf_count_pages(ctx, src);
		if (pdf_count_pages(ctx, pdf) + n > MAX_PAGES) fz_throw(ctx, FZ_ERROR_LIMIT, "too many pages");
		map = pdf_new_graft_map(ctx, pdf);
		for (int i = 0; i < n; i++) pdf_graft_mapped_page(ctx, map, at + i, src, i);
		added = n;
	}
	fz_always(ctx) { pdf_drop_graft_map(ctx, map); pdf_drop_document(ctx, src); }
	fz_catch(ctx) { SDL_strlcpy(error, fz_caught_message(ctx), cap); fz_ignore_error(ctx); added = -1; }
	return added;
}

/* ---- saving ---- */

/* Into the file that is there, keeping it and its permissions. */
static bool copy_into(const char *from, const char *to)
{
	SDL_IOStream *in = SDL_IOFromFile(from, "rb"), *out = in ? SDL_IOFromFile(to, "r+b") : NULL;
	bool ok = in && out;
	char buf[1 << 16];
	for (size_t n; ok && (n = SDL_ReadIO(in, buf, sizeof buf)) > 0;) ok = SDL_WriteIO(out, buf, n) == n;
	if (ok) ok = SDL_GetIOStatus(in) == SDL_IO_STATUS_EOF;
	if (in) SDL_CloseIO(in);
	if (out) ok = SDL_CloseIO(out) && ok;
	return ok;
}

/* Writes beside the file and then renames over it, so that whatever goes wrong
 * the old file is still whole. Changes are appended where the format allows,
 * which keeps earlier signatures and whatever MuPDF does not understand. */
bool edit_save(fz_context *ctx, pdf_document *pdf, const char *path, bool rewrite, char *error, size_t cap)
{
	char tmp[PATH_CAP];
	if (!plat_temp_beside(path, tmp, sizeof tmp)) { SDL_strlcpy(error, "cannot write in that folder", cap); return false; }
	bool ok = false;
	fz_var(ok);
	fz_try(ctx) {
		pdf_write_options opts = pdf_default_write_options;
		opts.do_incremental = !rewrite && pdf_can_be_saved_incrementally(ctx, pdf);
		/* a removed page must be gone from the file, not only from its list */
		if (rewrite) opts.do_garbage = 2;
		/* appending needs the original to append to */
		if (opts.do_incremental && !copy_into(path, tmp)) fz_throw(ctx, FZ_ERROR_SYSTEM, "%s", SDL_GetError());
		pdf_save_document(ctx, pdf, tmp, &opts);
		plat_copy_mode(path, tmp);
		if (!plat_replace(tmp, path)) fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot replace the file");
		ok = true;
	}
	fz_catch(ctx) {
		SDL_strlcpy(error, fz_caught_message(ctx), cap);
		fz_ignore_error(ctx);
		SDL_RemovePath(tmp);
	}
	return ok;
}
