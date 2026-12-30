/* Reading history: one tab-separated line per file, newest first. */
#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ENTRIES 2000
HistEntry *hist;
int nhist, hist_win_w, hist_win_h;
int hist_ui_bar = -1;
char hist_ui_theme[24];
char hist_ui_toolbar[320], hist_ui_menu[320];
char hist_ui_style[24];
char hist_ui_printer[128];
static char printer_was[128];
int hist_ui_sound = -1;
int hist_ui_webster = -1;
/* what the file said when last read or written: anything else was chosen here */
static int bar_was = -1;
static char theme_was[24];
static char toolbar_was[320], menu_was[320];
static char style_was[24];
static int sound_was = -1;
static int webster_was = -1;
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

/* getline is not available everywhere. */
static bool read_line(FILE *f, char **line, size_t *cap)
{
	size_t n = 0;
	for (;;) {
		if (*cap - n < 256) *line = xrealloc(*line, *cap = *cap * 2 + 512);
		if (!fgets(*line + n, (int)(*cap - n), f)) return n > 0;
		n += strlen(*line + n);
		if (n && (*line)[n - 1] == '\n') { (*line)[--n] = 0; return true; }
		if (n + 1 < *cap) return true; /* the last line has no newline */
	}
}

typedef struct { char **path; int n, cap, front; } Session;
typedef struct { int bar; char theme[24], toolbar[320], menu[320], style[24]; int sound, webster; char printer[128]; Session open; } Choices;

#define MAX_SESSION 64
/* as loaded; this window's own; and whether it is waiting to be written */
static Session loaded, mine;
static bool session_changed, session_claimed;

static void session_clear(Session *s)
{
	for (int i = 0; i < s->n; i++) free(s->path[i]);
	free(s->path);
	*s = (Session){0};
}

static void session_add(Session *s, const char *path)
{
	if (s->n < MAX_SESSION) VEC_PUSH(s->path, s->n, s->cap, xstrdup(path));
}

void hist_note_session(const char *const *paths, int n, int front, bool claim)
{
	bool same = n == mine.n && front == mine.front;
	for (int i = 0; same && i < n; i++) same = !strcmp(paths[i], mine.path[i]);
	if (claim) session_claimed = true;
	if (same) return;
	session_clear(&mine);
	for (int i = 0; i < n; i++) session_add(&mine, paths[i]);
	mine.front = front;
	session_changed = true;
}

int hist_session(const char ***paths, int *front)
{
	*paths = (const char **)loaded.path;
	*front = loaded.front;
	return loaded.n;
}

static int load(HistEntry **out, int *ww, int *wh, Choices *ui)
{
	HistEntry *v = NULL; int n = 0, cap = 0;
	FILE *f = fopen(file, "r");
	if (!f) { *out = NULL; return 0; }
	char *line = NULL; size_t lcap = 0;
	while (read_line(f, &line, &lcap)) {
		if (!strncmp(line, "#window ", 8)) { if (ww) sscanf(line + 8, "%d %d", ww, wh); continue; }
		if (ui && !strncmp(line, "#bar ", 5)) { ui->bar = CLAMP(atoi(line + 5), BAR_BOTTOM, BAR_RIGHT); continue; }
		if (ui && !strncmp(line, "#menu2 ", 7)) { SDL_strlcpy(ui->menu, line + 7, sizeof ui->menu); continue; }
		if (ui && !strncmp(line, "#menu ", 6)) { SDL_strlcpy(ui->menu, line + 6, sizeof ui->menu); bar_upgrade(ui->menu, sizeof ui->menu, true); continue; }
		if (ui && !strncmp(line, "#toolbar2 ", 10)) { SDL_strlcpy(ui->toolbar, line + 10, sizeof ui->toolbar); continue; }
		if (ui && !strncmp(line, "#toolbar ", 9)) { SDL_strlcpy(ui->toolbar, line + 9, sizeof ui->toolbar); bar_upgrade(ui->toolbar, sizeof ui->toolbar, false); continue; }
		if (ui && !strncmp(line, "#printer ", 9)) { SDL_strlcpy(ui->printer, line + 9, sizeof ui->printer); continue; }
		if (ui && !strncmp(line, "#style ", 7)) { SDL_strlcpy(ui->style, line + 7, sizeof ui->style); continue; }
		if (ui && !strncmp(line, "#webster ", 9)) { ui->webster = atoi(line + 9) != 0; continue; }
		if (ui && !strncmp(line, "#sound ", 7)) { ui->sound = atoi(line + 7) != 0; continue; }
		if (ui && !strncmp(line, "#theme ", 7)) { SDL_strlcpy(ui->theme, line + 7, sizeof ui->theme); continue; }
		if (ui && !strncmp(line, "#open ", 6)) { char *p = unescape(line + 6); if (plat_is_absolute(p)) session_add(&ui->open, p); continue; }
		if (ui && !strncmp(line, "#front ", 7)) { ui->open.front = CLAMP(atoi(line + 7), 0, MAX_SESSION - 1); continue; }
		if (*line == '#' || !*line) continue;
		char *save = NULL, *tok = SDL_strtok_r(line, "\t", &save);
		if (!tok || !plat_is_absolute(tok)) continue;
		HistEntry e;
		entry_init(&e, unescape(tok));
		while ((tok = SDL_strtok_r(NULL, "\t", &save))) {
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
			else if (!strcmp(tok, "read")) e.read = CLAMP(atoi(val), 0, 1 << 30);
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
	Choices ui = {.bar = -1, .sound = -1, .webster = -1};
	nhist = chist = load(&hist, &hist_win_w, &hist_win_h, &ui);
	hist_ui_bar = ui.bar;
	SDL_strlcpy(hist_ui_theme, ui.theme, sizeof hist_ui_theme);
	bar_was = ui.bar;
	SDL_strlcpy(theme_was, ui.theme, sizeof theme_was);
	SDL_strlcpy(hist_ui_toolbar, ui.toolbar, sizeof hist_ui_toolbar);
	SDL_strlcpy(toolbar_was, ui.toolbar, sizeof toolbar_was);
	SDL_strlcpy(hist_ui_menu, ui.menu, sizeof hist_ui_menu);
	SDL_strlcpy(menu_was, ui.menu, sizeof menu_was);
	SDL_strlcpy(hist_ui_style, ui.style, sizeof hist_ui_style);
	SDL_strlcpy(style_was, ui.style, sizeof style_was);
	SDL_strlcpy(hist_ui_printer, ui.printer, sizeof hist_ui_printer);
	SDL_strlcpy(printer_was, ui.printer, sizeof printer_was);
	hist_ui_sound = sound_was = ui.sound;
	hist_ui_webster = webster_was = ui.webster;
	session_clear(&loaded);
	loaded = ui.open;
	if (nhist) qsort(hist, (size_t)nhist, sizeof *hist, newest);
}

static void restore_mark(char *out, size_t cap) { SDL_snprintf(out, cap, "%s.restoring", file); }

bool hist_restore_begin(void)
{
	char mark[PATH_CAP + 16];
	restore_mark(mark, sizeof mark);
	if (!remove(mark)) return false; /* left by a start that never got through */
	FILE *f = plat_create(mark, "w");
	if (f) fclose(f);
	return true;
}

void hist_restore_done(void)
{
	char mark[PATH_CAP + 16];
	restore_mark(mark, sizeof mark);
	remove(mark);
}

void hist_sort(void) { if (nhist) qsort(hist, (size_t)nhist, sizeof *hist, newest); }
void hist_release(const char *path) { unlist(touched, &ntouched, path); }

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
	if (e->read) { SDL_snprintf(num_buf, sizeof num_buf, "\tread=%d", e->read); fputs(num_buf, f); }
	if (*e->title) { fputs("\ttitle=", f); put(f, e->title); }
	for (int i = 0; i < 26; i++) if (e->marks[i].page >= 0) {
		SDL_snprintf(num_buf, sizeof num_buf, "\tm.%c=%d:%.4f", 'a' + i, e->marks[i].page, e->marks[i].yfrac);
		fputs(num_buf, f);
	}
	fputc('\n', f);
}

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
	/* every byte of what is passed in is initialised: see entry_init */
	for (const uint8_t *b = p; n--; b++) h = (h ^ *b) * 1099511628211u; /* NOLINT(clang-analyzer-core.UndefinedBinaryOperatorResult) */
	return h;
}

/* What this window would add to the file: an idle one need not rewrite it. */
static uint64_t ours(void)
{
	uint64_t h = 14695981039346656037u;
	for (int i = 0; i < ntouched; i++) {
		const HistEntry *e = hist_find(touched[i]);
		if (!e) continue;
		h = fnv(h, e->path, strlen(e->path) + 1);
		h = fnv(h, e->title, strlen(e->title) + 1);
		const double v[] = {(double)e->opened, e->page, e->npages, e->yfrac, e->x, e->zoom, e->fit, e->rot, e->spread, e->read};
		h = fnv(h, v, sizeof v);
		h = fnv(h, e->marks, sizeof e->marks);
	}
	for (int i = 0; i < nremoved; i++) h = fnv(h, removed[i], strlen(removed[i]) + 1);
	h = fnv(h, &hist_ui_bar, sizeof hist_ui_bar);
	h = fnv(h, hist_ui_theme, strlen(hist_ui_theme) + 1);
	h = fnv(h, hist_ui_toolbar, strlen(hist_ui_toolbar) + 1);
	h = fnv(h, hist_ui_menu, strlen(hist_ui_menu) + 1);
	h = fnv(h, hist_ui_style, strlen(hist_ui_style) + 1);
	h = fnv(h, &hist_ui_sound, sizeof hist_ui_sound);
	h = fnv(h, &hist_ui_webster, sizeof hist_ui_webster);
	h = fnv(h, hist_ui_printer, strlen(hist_ui_printer) + 1);
	h = fnv(h, &hist_win_w, sizeof hist_win_w);
	return fnv(h, &hist_win_h, sizeof hist_win_h);
}

void hist_save(void)
{
	static uint64_t saved;
	if (!*file) return;
	uint64_t now = ours();
	/* A window that only has other tabs to tell of must not write what it
	 * remembers of documents over what another has saved since. */
	bool entries = now != saved;
	if (!entries && !session_changed && !session_claimed) return;
	char lock[PATH_CAP], tmp[PATH_CAP];
	SDL_snprintf(lock, sizeof lock, "%s.lock", file);
	SDL_snprintf(tmp, sizeof tmp, "%s.tmp", file);
	int fd = plat_lock(lock);

	/* Other windows may have saved since: keep their entries, ours win only
	 * for files this window actually had open. */
	HistEntry *disk;
	Choices ui = {.bar = -1, .sound = -1, .webster = -1};
	int n = load(&disk, NULL, NULL, &ui), cap = n;
	/* A choice made here wins; otherwise keep what another window chose. */
	if (hist_ui_bar != bar_was) ui.bar = bar_was = hist_ui_bar;
	if (strcmp(hist_ui_menu, menu_was)) { SDL_strlcpy(ui.menu, hist_ui_menu, sizeof ui.menu); SDL_strlcpy(menu_was, hist_ui_menu, sizeof menu_was); }
	if (strcmp(hist_ui_toolbar, toolbar_was)) { SDL_strlcpy(ui.toolbar, hist_ui_toolbar, sizeof ui.toolbar); SDL_strlcpy(toolbar_was, hist_ui_toolbar, sizeof toolbar_was); }
	if (strcmp(hist_ui_style, style_was)) { SDL_strlcpy(ui.style, hist_ui_style, sizeof ui.style); SDL_strlcpy(style_was, hist_ui_style, sizeof style_was); }
	if (hist_ui_sound != sound_was) ui.sound = sound_was = hist_ui_sound;
	if (hist_ui_webster != webster_was) ui.webster = webster_was = hist_ui_webster;
	if (strcmp(hist_ui_printer, printer_was)) { SDL_strlcpy(ui.printer, hist_ui_printer, sizeof ui.printer); SDL_strlcpy(printer_was, hist_ui_printer, sizeof printer_was); }
	if (strcmp(hist_ui_theme, theme_was)) { SDL_strlcpy(ui.theme, hist_ui_theme, sizeof ui.theme); SDL_strlcpy(theme_was, hist_ui_theme, sizeof theme_was); }
	for (int i = 0; entries && i < n; i++) {
		if (listed(touched, ntouched, disk[i].path) || listed(removed, nremoved, disk[i].path)) {
			entry_free(&disk[i]);
			disk[i--] = disk[--n];
		}
	}
	for (int i = 0; entries && i < ntouched; i++) {
		HistEntry *e = hist_find(touched[i]);
		if (!e) continue;
		HistEntry c = *e;
		c.path = xstrdup(e->path);
		c.title = xstrdup(e->title);
		VEC_PUSH(disk, n, cap, c);
	}
	if (n) qsort(disk, (size_t)n, sizeof *disk, newest);

	FILE *f = plat_create(tmp, "w");
	if (f) {
		if (hist_win_w > 0) fprintf(f, "#window %d %d\n", hist_win_w, hist_win_h);
		if (ui.bar >= 0) fprintf(f, "#bar %d\n", ui.bar);
		if (*ui.theme) fprintf(f, "#theme %s\n", ui.theme);
		if (*ui.toolbar) fprintf(f, "#toolbar2 %s\n", ui.toolbar);
		if (*ui.menu) fprintf(f, "#menu2 %s\n", ui.menu);
		if (*ui.style) fprintf(f, "#style %s\n", ui.style);
		if (*ui.printer) fprintf(f, "#printer %s\n", ui.printer);
		if (ui.sound >= 0) fprintf(f, "#sound %d\n", ui.sound);
		if (ui.webster >= 0) fprintf(f, "#webster %d\n", ui.webster);
		const Session *open = session_changed || session_claimed ? &mine : &ui.open;
		for (int i = 0; i < open->n; i++) { fputs("#open ", f); put(f, open->path[i]); fputc('\n', f); }
		if (open->front) fprintf(f, "#front %d\n", open->front);
		for (int i = 0; i < n && i < MAX_ENTRIES; i++) write_entry(f, &disk[i]);
		bool ok = !ferror(f);
		ok = !fclose(f) && ok;
		if (!ok || !plat_replace(tmp, file)) remove(tmp);
		else {
			saved = now;
			session_changed = session_claimed = false;
		}
	}
	for (int i = 0; i < n; i++) entry_free(&disk[i]);
	free(disk);
	session_clear(&ui.open);
	plat_unlock(fd);
}
