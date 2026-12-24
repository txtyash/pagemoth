/* Reading history: one tab-separated line per file, newest first. */
#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ENTRIES 2000
HistEntry *hist;
int nhist, hist_win_w, hist_win_h;
static int chist;
static char file[PATH_CAP];
static char **touched; static int ntouched, ctouched;
static char **removed; static int nremoved, cremoved;

static bool listed(char **v, int n, const char *path)
{
	for (int i = 0; i < n; i++) if (!strcmp(v[i], path)) return true;
	return false;
}

static void unlist(char **v, int *n, const char *path)
{
	for (int i = 0; i < *n; i++) if (!strcmp(v[i], path)) { free(v[i]); v[i] = v[--*n]; return; }
}

static void entry_init(HistEntry *e, const char *path)
{
	*e = (HistEntry){.path = xstrdup(path), .title = xstrdup(""), .zoom = 1, .fit = -1};
	for (int i = 0; i < 26; i++) e->marks[i].page = -1;
}

static void entry_free(HistEntry *e) { free(e->path); free(e->title); }

static void put(FILE *f, const char *s)
{
	for (; *s; s++) {
		if (*s == '%' || *s == '\t' || *s == '\n' || *s == '\r') fprintf(f, "%%%02x", (uint8_t)*s);
		else fputc(*s, f);
	}
}

static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static char *unescape(char *s)
{
	char *o = s;
	for (char *p = s; *p; p++) {
		if (*p == '%' && p[1] && p[2] && hex(p[1]) >= 0 && hex(p[2]) >= 0) { *o++ = (char)(hex(p[1]) << 4 | hex(p[2])); p += 2; }
		else *o++ = *p;
	}
	*o = 0;
	return s;
}

static float num(const char *s, float lo, float hi, float def)
{
	char *end;
	double v = SDL_strtod(s, &end); /* locale independent */
	return end == s || !(v >= lo && v <= hi) ? def : (float)v;
}

static int load(HistEntry **out, int *ww, int *wh)
{
	HistEntry *v = NULL; int n = 0, cap = 0;
	FILE *f = fopen(file, "r");
	if (!f) { *out = NULL; return 0; }
	char *line = NULL; size_t lcap = 0; ssize_t len;
	while ((len = getline(&line, &lcap, f)) > 0) {
		if (line[len - 1] == '\n') line[--len] = 0;
		if (!strncmp(line, "#window ", 8)) { if (ww) sscanf(line + 8, "%d %d", ww, wh); continue; }
		if (*line == '#' || !*line) continue;
		char *save = NULL, *tok = strtok_r(line, "\t", &save);
		if (!tok || *tok != '/') continue;
		HistEntry e;
		entry_init(&e, unescape(tok));
		while ((tok = strtok_r(NULL, "\t", &save))) {
			char *val = strchr(tok, '=');
			if (!val) continue;
			*val++ = 0;
			if (!strcmp(tok, "title")) { free(e.title); e.title = xstrdup(unescape(val)); }
			else if (!strcmp(tok, "opened")) e.opened = strtoll(val, NULL, 10);
			else if (!strcmp(tok, "page")) e.page = MAX(0, atoi(val));
			else if (!strcmp(tok, "pages")) e.npages = MAX(0, atoi(val));
			else if (!strcmp(tok, "y")) e.yfrac = num(val, -1, 2, 0);
			else if (!strcmp(tok, "x")) e.x = num(val, -1e5f, 1e5f, 0);
			else if (!strcmp(tok, "zoom")) e.zoom = num(val, .01f, 100, 1);
			else if (!strcmp(tok, "fit")) e.fit = CLAMP(atoi(val), -1, FIT_CONTENT);
			else if (!strcmp(tok, "rot")) e.rot = atoi(val) & 3;
			else if (!strcmp(tok, "spread")) e.spread = CLAMP(atoi(val), 0, 2);
			else if (!strncmp(tok, "m.", 2) && tok[2] >= 'a' && tok[2] <= 'z') {
				char *colon = strchr(val, ':');
				if (!colon) continue;
				*colon++ = 0;
				e.marks[tok[2] - 'a'].page = MAX(0, atoi(val));
				e.marks[tok[2] - 'a'].yfrac = num(colon, -1, 2, 0);
			}
		}
		VEC_PUSH(v, n, cap, e);
	}
	free(line);
	fclose(f);
	*out = v;
	return n;
}

static int newest(const void *a, const void *b)
{
	int64_t x = ((const HistEntry *)a)->opened, y = ((const HistEntry *)b)->opened;
	return (x < y) - (x > y);
}

void hist_set_file(const char *path) { SDL_strlcpy(file, path, sizeof file); }

void hist_load(void)
{
	if (!*file) {
		plat_dir("XDG_STATE_HOME", ".local/state", file, sizeof file);
		plat_mkdirs(file);
		SDL_strlcat(file, "/history", sizeof file);
	}
	for (int i = 0; i < nhist; i++) entry_free(&hist[i]);
	free(hist);
	nhist = chist = load(&hist, &hist_win_w, &hist_win_h);
	if (nhist) qsort(hist, (size_t)nhist, sizeof *hist, newest);
}

HistEntry *hist_find(const char *path)
{
	for (int i = 0; i < nhist; i++) if (!strcmp(hist[i].path, path)) return &hist[i];
	return NULL;
}

HistEntry *hist_touch(const char *path)
{
	unlist(removed, &nremoved, path);
	if (!listed(touched, ntouched, path)) VEC_PUSH(touched, ntouched, ctouched, xstrdup(path));
	HistEntry *e = hist_find(path);
	if (e) return e;
	HistEntry n;
	entry_init(&n, path);
	VEC_PUSH(hist, nhist, chist, n);
	return &hist[nhist - 1];
}

void hist_remove(const char *path)
{
	unlist(touched, &ntouched, path);
	if (!listed(removed, nremoved, path)) VEC_PUSH(removed, nremoved, cremoved, xstrdup(path));
	HistEntry *e = hist_find(path);
	if (!e) return;
	entry_free(e);
	memmove(e, e + 1, (size_t)(hist + --nhist - e) * sizeof *e);
}

static void write_entry(FILE *f, const HistEntry *e)
{
	char num_buf[256];
	put(f, e->path);
	SDL_snprintf(num_buf, sizeof num_buf, "\topened=%lld\tpage=%d\tpages=%d\ty=%.4f\tx=%.2f\tzoom=%.4f\tfit=%d\trot=%d\tspread=%d",
		(long long)e->opened, e->page, e->npages, e->yfrac, e->x, e->zoom, e->fit, e->rot, e->spread);
	fputs(num_buf, f);
	if (*e->title) { fputs("\ttitle=", f); put(f, e->title); }
	for (int i = 0; i < 26; i++) if (e->marks[i].page >= 0) {
		SDL_snprintf(num_buf, sizeof num_buf, "\tm.%c=%d:%.4f", 'a' + i, e->marks[i].page, e->marks[i].yfrac);
		fputs(num_buf, f);
	}
	fputc('\n', f);
}

void hist_save(void)
{
	if (!*file) return;
	char lock[PATH_CAP], tmp[PATH_CAP];
	SDL_snprintf(lock, sizeof lock, "%s.lock", file);
	SDL_snprintf(tmp, sizeof tmp, "%s.tmp", file);
	int fd = plat_lock(lock);

	/* Other windows may have saved since: keep their entries, ours win only
	 * for files this window actually had open. */
	HistEntry *disk;
	int n = load(&disk, NULL, NULL), cap = n;
	for (int i = 0; i < n; i++) {
		if (listed(touched, ntouched, disk[i].path) || listed(removed, nremoved, disk[i].path)) {
			entry_free(&disk[i]);
			disk[i--] = disk[--n];
		}
	}
	for (int i = 0; i < ntouched; i++) {
		HistEntry *e = hist_find(touched[i]);
		if (!e) continue;
		HistEntry c = *e;
		c.path = xstrdup(e->path);
		c.title = xstrdup(e->title);
		VEC_PUSH(disk, n, cap, c);
	}
	if (n) qsort(disk, (size_t)n, sizeof *disk, newest);

	FILE *f = fopen(tmp, "w");
	if (f) {
		if (hist_win_w > 0) fprintf(f, "#window %d %d\n", hist_win_w, hist_win_h);
		for (int i = 0; i < n && i < MAX_ENTRIES; i++) write_entry(f, &disk[i]);
		bool ok = !ferror(f);
		ok = !fclose(f) && ok;
		if (!ok || rename(tmp, file)) remove(tmp);
	}
	for (int i = 0; i < n; i++) entry_free(&disk[i]);
	free(disk);
	plat_unlock(fd);
}
