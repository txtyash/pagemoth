/* SyncTeX: which line of the source made a spot on a page, and where on the
 * pages a line of the source ended up. TeX writes this beside the PDF when run
 * with -synctex=1, as text, usually gzipped. Nothing here knows about the
 * window; the file is read afresh each time, as TeX rewrites it on each run.
 *
 * Positions come out in points from the page's top left corner. */
#include "pagemoth.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SP_PER_BP 65781.76
#define MAX_SYNCTEX (64 << 20) /* bytes, unpacked */
#define MAX_INPUTS 4096 /* lines naming a source file that are looked at */

/* The file's records, one call each. tag is the input's number. */
typedef struct { int page, tag, line; double x, y, w, h, d; bool box; } Spot;
typedef bool (*SpotFn)(void *user, const Spot *s);

/* The whole file, unpacked and ending in a zero; NULL when there is none. */
static char *slurp(fz_context *ctx, const char *pdf)
{
	const char *dot = strrchr(path_base(pdf), '.');
	int stem = dot ? (int)(dot - pdf) : (int)strlen(pdf);
	fz_buffer *buf = NULL;
	fz_stream *file = NULL, *flat = NULL;
	char *text = NULL;
	fz_var(buf); fz_var(file); fz_var(flat); fz_var(text);
	for (int packed = 1; packed >= 0 && !text; packed--) {
		char path[PATH_CAP + 16];
		SDL_snprintf(path, sizeof path, "%.*s.synctex%s", stem, pdf, packed ? ".gz" : "");
		if (!plat_is_file(path)) continue; /* a pipe would never end */
		fz_try(ctx) {
			file = fz_open_file(ctx, path);
			/* 47: take the gzip wrapper off */
			flat = packed ? fz_open_flated(ctx, file, 47) : fz_keep_stream(ctx, file);
			unsigned char chunk[1 << 16];
			buf = fz_new_buffer(ctx, sizeof chunk);
			size_t got, n = 0;
			while (n <= MAX_SYNCTEX && (got = fz_read(ctx, flat, chunk, sizeof chunk)) > 0) { fz_append_data(ctx, buf, chunk, got); n += got; }
			unsigned char *data;
			n = fz_buffer_storage(ctx, buf, &data);
			if (n <= MAX_SYNCTEX) { text = xrealloc(NULL, n + 1); memcpy(text, data, n); text[n] = 0; }
		}
		fz_always(ctx) { fz_drop_buffer(ctx, buf); fz_drop_stream(ctx, flat); fz_drop_stream(ctx, file); buf = NULL; flat = file = NULL; }
		fz_catch(ctx) fz_ignore_error(ctx);
	}
	return text;
}

static void walk(const char *text, SpotFn fn, void *user)
{
	double unit = 1, mag = 1000, xoff = 0, yoff = 0;
	int page = -1;
	bool content = false;
	for (const char *p = text; *p;) {
		const char *end = strchr(p, '\n');
		if (!end) end = p + strlen(p);
		if (!content) {
			if (!strncmp(p, "Unit:", 5)) unit = atof(p + 5);
			else if (!strncmp(p, "Magnification:", 14)) mag = atof(p + 14);
			else if (!strncmp(p, "X Offset:", 9)) xoff = atof(p + 9);
			else if (!strncmp(p, "Y Offset:", 9)) yoff = atof(p + 9);
			else content = !strncmp(p, "Content:", 8);
		} else if (*p == '{') page = atoi(p + 1) - 1;
		else if (*p == '}') page = -1;
		else if (*p && strchr("(hxkg$", *p) && page >= 0) {
			Spot s = {.page = page, .box = *p == '(' || *p == 'h'};
			double x = 0, y = 0, w = 0, h = 0, d = 0;
			/* tag,line[,column]:x,y[:w[,h,d]] */
			int got = 0, used = 0;
			char rec[256];
			size_t len = MIN((size_t)(end - p - 1), sizeof rec - 1);
			memcpy(rec, p + 1, len);
			rec[len] = 0;
			if (sscanf(rec, "%d,%d%n", &s.tag, &s.line, &used) == 2) {
				const char *q = rec + used;
				int col, more = 0;
				if (sscanf(q, ",%d%n", &col, &more) == 1) q += more;
				got = sscanf(q, ":%lf,%lf:%lf,%lf,%lf", &x, &y, &w, &h, &d);
			}
			if (got >= 2) {
				double k = unit * (mag > 0 ? mag / 1000 : 1) / SP_PER_BP;
				s.x = (x * unit + xoff) / SP_PER_BP * (mag > 0 ? mag / 1000 : 1);
				s.y = (y * unit + yoff) / SP_PER_BP * (mag > 0 ? mag / 1000 : 1);
				if (got >= 5) { s.w = w * k; s.h = h * k; s.d = d * k; }
				if (!fn(user, &s)) return;
			}
		}
		p = *end ? end + 1 : end;
	}
}

/* The name of input tag, or NULL. */
static char *input_name(const char *text, int tag)
{
	for (const char *p = text; p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
		if (strncmp(p, "Input:", 6) || atoi(p + 6) != tag) continue;
		const char *name = strchr(p + 6, ':');
		if (!name) return NULL;
		size_t n = strcspn(++name, "\r\n");
		char *out = xrealloc(NULL, n + 1);
		memcpy(out, name, n); out[n] = 0;
		return out;
	}
	return NULL;
}

typedef struct { int page; double x, y, best; Spot found; bool any; } Back;

static bool back_spot(void *user, const Spot *s)
{
	Back *b = user;
	if (s->page != b->page || s->line <= 0) return true;
	/* how far the click is from the record: nothing inside a box, and then the
	 * smaller box wins. Pages and columns are boxes too, and lose that way. */
	double x0 = MIN(s->x, s->x + s->w), x1 = MAX(s->x, s->x + s->w), y0 = s->y - s->h, y1 = s->y + s->d;
	double dx = MAX(MAX(x0 - b->x, b->x - x1), 0), dy = MAX(MAX(y0 - b->y, b->y - y1), 0);
	double score = hypot(dx, dy * 3) + (x1 - x0) * (y1 - y0) * 1e-6 + (s->box ? .5 : 0);
	if (!b->any || score < b->best) { b->best = score; b->found = *s; b->any = true; }
	return true;
}

bool synctex_inverse(fz_context *ctx, const char *pdf, int page, float x, float y, char *file, size_t cap, int *line)
{
	char *text = slurp(ctx, pdf), *name = NULL;
	Back b = {.page = page, .x = x, .y = y};
	if (text) walk(text, back_spot, &b);
	if (b.any) name = input_name(text, b.found.tag);
	if (name && path_foreign_share(name, pdf)) { free(name); name = NULL; }
	if (name) { SDL_strlcpy(file, name, cap); *line = b.found.line; }
	free(text); free(name);
	return name != NULL;
}

typedef struct { const char *tags; int ntags, line, best; Spot found; bool any; Rect r; } Ahead;

static bool ahead_spot(void *user, const Spot *s)
{
	Ahead *a = user;
	if (s->tag < 0 || s->tag >= a->ntags || !a->tags[s->tag] || s->line <= 0) return true;
	/* the line asked for, or else the first after it that made something */
	int off = s->line >= a->line ? s->line - a->line : (a->line - s->line) + 1000000;
	Rect r = {(float)MIN(s->x, s->x + s->w), (float)(s->y - (s->h > 0 ? s->h : 8)), (float)MAX(s->x + s->w, s->x + 4), (float)(s->y + (s->d > 0 ? s->d : 2))};
	if (!a->any || off < a->best) { a->best = off; a->found = *s; a->r = r; a->any = true; }
	else if (off == a->best && s->page == a->found.page && fabs(s->y - a->found.y) < 1) { /* more of the same line */
		a->r.x0 = MIN(a->r.x0, r.x0); a->r.x1 = MAX(a->r.x1, r.x1);
	}
	return true;
}

/* TeX writes inputs as it was told to open them: often /dir/./main.tex, or
 * relative to where the PDF is. */
static bool same_file(const char *pdf, const char *input, const char *asked)
{
	char a[PATH_CAP], b[PATH_CAP], full[PATH_CAP + 8];
	if (path_foreign_share(input, pdf)) return false;
	if (plat_is_absolute(input)) SDL_strlcpy(full, input, sizeof full);
	else SDL_snprintf(full, sizeof full, "%.*s%s", (int)(path_base(pdf) - pdf), pdf, input);
	if (plat_realpath(full, a) && plat_realpath(asked, b)) return !strcmp(a, b);
	while (!strncmp(asked, "./", 2)) asked += 2;
	size_t n = strlen(input), m = strlen(asked);
	return n >= m && !strcmp(input + n - m, asked) && (n == m || input[n - m - 1] == '/' || input[n - m - 1] == '\\');
}

bool synctex_forward(fz_context *ctx, const char *pdf, const char *file, int line, int *page, Rect *r)
{
	char *text = slurp(ctx, pdf);
	if (!text) return false;
	char tags[4096] = {0};
	int inputs = 0;
	for (const char *p = text; p && inputs < MAX_INPUTS; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
		if (strncmp(p, "Input:", 6)) continue;
		inputs++;
		int tag = atoi(p + 6);
		char *name = tag >= 0 && tag < COUNT(tags) && !tags[tag] ? input_name(p, tag) : NULL;
		if (name && same_file(pdf, name, file)) tags[tag] = 1;
		free(name);
	}
	Ahead a = {.tags = tags, .ntags = COUNT(tags), .line = line};
	walk(text, ahead_spot, &a);
	free(text);
	if (!a.any) return false;
	*page = a.found.page;
	*r = a.r;
	return true;
}
