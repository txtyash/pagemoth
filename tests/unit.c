/* Unit tests for the parts that work without a window. */
#include "pagemoth.h"
#include <stdio.h>
#include <limits.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int failed, passed;
#define CHECK(x) do { if (x) passed++; else { failed++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static void temp_name(char *out, size_t cap, const char *what)
{
	const char *dir = getenv("TMPDIR");
	SDL_snprintf(out, cap, "%s/pagemoth-%s-XXXXXX", dir && *dir ? dir : "/tmp", what);
}

static int score(const char *q, const char *t) { return fuzzy_match(q, t, NULL, NULL); }

static void test_fuzzy(void)
{
	int pos[FUZZY_MAX_HITS], n;
	CHECK(score("abc", "xaybzc") >= 0);
	CHECK(score("abc", "acb") < 0);
	CHECK(score("", "anything") >= 0);
	CHECK(score("rust book", "~/books/The Rust Programming Book.pdf") >= 0);
	CHECK(score("book rust", "~/books/The Rust Programming Book.pdf") >= 0); /* any order */
	CHECK(score("Rust", "rust.pdf") < 0 && score("rust", "RUST.pdf") >= 0);  /* smart case */
	CHECK(score("net", "~/x/networking.pdf") > score("net", "~/x/kinetics.pdf"));
	CHECK(score("tcp", "~/a/tcp.pdf") > score("tcp", "~/tcp/other.pdf"));    /* file name beats folder */
	CHECK(score("ddia", "~/Designing-Data-Intensive-Applications.pdf") > score("ddia", "~/x/odd-linguistic-data.pdf"));
	CHECK(fuzzy_match("bp", "big.pdf", pos, &n) >= 0 && n == 2 && pos[0] == 0 && pos[1] == 4);
	char longer[3000];
	memset(longer, 'a', sizeof longer - 1); longer[sizeof longer - 1] = 0;
	strcpy(longer + 2990, "zebra");
	CHECK(fuzzy_match("zebra", longer, pos, &n) >= 0 && n == 5 && pos[0] == 2990);
	memset(longer, 'a', 2000); longer[2000] = 0;
	CHECK(score(longer, longer) >= 0);
}

static void test_utf8(void)
{
	uint32_t c; char b[4];
	CHECK(utf8_decode("\xe0\xa4\xae", &c) == 3 && c == 0x92e);
	CHECK(utf8_decode("\xff", &c) == 1 && c == 0xfffd);
	CHECK(utf8_decode("\xe0\xa4", &c) == 1 && c == 0xfffd);
	CHECK(utf8_decode("\xc0\x80", &c) == 1 && c == 0xfffd);
	CHECK(utf8_encode(0x1f600, b) == 4 && !memcmp(b, "\xf0\x9f\x98\x80", 4));
	CHECK(fold_char('Q') == 'q' && fold_char(0xc9) == 0xe9 && fold_char(0x2019) == '\'' && fold_char(0x416) == 0x436);
}

static PageText *make_text(const char *const *lines, int nlines, int block_every)
{
	PageText *t = xcalloc(1, sizeof *t + 4096 * sizeof(Char));
	t->unit = 1;
	for (int l = 0; l < nlines; l++) {
		for (int i = 0; lines[l][i]; i++)
			t->ch[t->n++] = (Char){(uint16_t)(i * 10), (uint16_t)(l * 20), (uint16_t)(i * 10 + 10), (uint16_t)(l * 20 + 15), (uint8_t)lines[l][i], 0, 0};
		t->ch[t->n - 1].eol = 1;
		if (l % block_every == block_every - 1) t->ch[t->n - 1].eob = 1;
	}
	return t;
}

static int find(const PageText *t, const char *q, Range *first)
{
	uint32_t u[64]; int n = 0; bool exact = false; Range *r;
	for (; *q; q++) { u[n++] = (uint8_t)*q; exact |= *q >= 'A' && *q <= 'Z'; }
	n = text_find(t, u, n, exact, &r);
	if (n && first) *first = r[0];
	free(r);
	return n;
}

static void test_text(void)
{
	static const char *const lines[] = {"Shared queues need a sched-", "uler. The scheduler picks", "work  for each Worker."};
	PageText *t = make_text(lines, 3, 3);
	Range r;
	CHECK(find(t, "scheduler", &r) == 2);                 /* one is split by a hyphen */
	CHECK(r.a == 21 && t->ch[r.b].cp == 'r');
	CHECK(find(t, "picks work for", NULL) == 1);          /* across lines, extra spaces */
	CHECK(find(t, "worker", NULL) == 1 && find(t, "WORKER", NULL) == 0);
	CHECK(find(t, "Worker", NULL) == 1);
	CHECK(find(t, "nothing", NULL) == 0);
	int a, b;
	sel_word(t, 2, &a, &b); CHECK(a == 0 && b == 5);
	sel_line(t, 30, &a, &b); CHECK(a == 27 && t->ch[b].eol);
	CHECK(text_nearest(t, 5, 22, NULL) == 27);
	Rect rects[8];
	CHECK(sel_rects(t, 0, t->n - 1, rects, 8) == 3);

	Doc d = {.npages = 1};
	Page p = {.w = 400, .h = 100, .text = t};
	d.pages = &p;
	TextPos at = {0, 0};
	CHECK(sel_motion(&d, &at, 'w', 1) && at.ch == 7);
	CHECK(sel_motion(&d, &at, 'e', 1) && at.ch == 12);
	CHECK(sel_motion(&d, &at, 'b', 2) && at.ch == 0);
	CHECK(sel_motion(&d, &at, 'j', 1) && at.ch == 27);
	CHECK(sel_motion(&d, &at, '$', 1) && t->ch[at.ch].eol);
	CHECK(sel_motion(&d, &at, 'k', 1) && at.ch < 27);
	CHECK(sel_motion(&d, &at, 'G', 1) && at.ch == t->n - 1);
	CHECK(sel_motion(&d, &at, 'l', 50) && at.ch == t->n - 1);
	d.sel_a = (TextPos){0, 0}; d.sel_b = (TextPos){0, 32}; d.has_sel = true;
	char *s = sel_copy(&d);
	CHECK(!strcmp(s, "Shared queues need a sched-\nuler. "));
	free(s); free(t);
}

static void test_history(void)
{
	char path[256], file[300];
	temp_name(path, sizeof path, "hist");
	CHECK(mkdtemp(path) != NULL);
	SDL_snprintf(file, sizeof file, "%s/history", path);
	hist_set_file(file);
	hist_load();
	HistEntry *e = hist_touch("/a/tab\there 100%.pdf");
	e->page = 41; e->npages = 300; e->yfrac = .25f; e->zoom = 1.5f; e->opened = 1000; e->fit = FIT_CONTENT;
	free(e->title); e->title = xstrdup("Title\nwith %0a breaks");
	e->marks[2].page = 7; e->marks[2].yfrac = .5f;
	hist_touch("/b.pdf")->opened = 2000;
	hist_save();

	/* another window saves a different file; neither may be lost */
	FILE *f = fopen(file, "a");
	fputs("/other.pdf\topened=3000\tpage=5\npage=9\ngarbage\n/bad.pdf\tzoom=abc\trot=99\tm.!=x\n", f);
	fclose(f);
	e = hist_touch("/b.pdf"); e->page = 12;
	hist_save();
	hist_load();
	CHECK(nhist == 4);
	CHECK(!strcmp(hist[0].path, "/other.pdf") && hist[0].page == 5);
	e = hist_find("/a/tab\there 100%.pdf");
	CHECK(e && e->page == 41 && e->npages == 300 && e->yfrac == .25f && e->zoom == 1.5f && e->fit == FIT_CONTENT);
	CHECK(e && !strcmp(e->title, "Title\nwith %0a breaks"));
	CHECK(e && e->marks[2].page == 7 && e->marks[2].yfrac == .5f && e->marks[0].page == -1);
	e = hist_find("/bad.pdf");
	CHECK(e && e->zoom == 1 && e->rot >= 0 && e->rot <= 3);
	CHECK(hist_find("/b.pdf")->page == 12);
	hist_remove("/b.pdf");
	hist_save(); hist_load();
	CHECK(!hist_find("/b.pdf") && nhist == 3);
	/* the tabs open, to be found again: what another window saves leaves them */
	const char *tabs[] = {"/a/tab\there 100%.pdf", "/other.pdf"}, **last;
	int front = -1;
	hist_note_session(tabs, 2, 1, false);
	hist_save(); hist_load();
	CHECK(hist_session(&last, &front) == 2 && front == 1 && !strcmp(last[0], tabs[0]) && !strcmp(last[1], tabs[1]));
	hist_touch("/other.pdf")->page = 6;
	hist_save(); hist_load();
	CHECK(hist_session(&last, &front) == 2);
	/* a window with only its tabs to save leaves alone what another has since
	 * written about a document it had open itself, now and at its next save */
	hist_touch("/other.pdf")->page = 2;
	hist_save();
	f = fopen(file, "a");
	fputs("/other.pdf\topened=3000\tpage=49\n", f);
	fclose(f);
	hist_note_session(tabs, 2, 0, false);
	hist_save();
	hist_save();
	static char text[4096];
	f = fopen(file, "r");
	text[fread(text, 1, sizeof text - 1, f)] = 0;
	fclose(f);
	CHECK(strstr(text, "page=49") != NULL);
	CHECK(hist_restore_begin() && !hist_restore_begin() && hist_restore_begin());
	hist_restore_done();
	hist_note_session(tabs, 0, 0, true); /* all closed */
	hist_save(); hist_load();
	CHECK(hist_session(&last, &front) == 0);
	char lock[310];
	SDL_snprintf(lock, sizeof lock, "%s.lock", file);
	CHECK(!unlink(file) && !unlink(lock) && !rmdir(path)); /* nothing else was left behind */
}

static void test_config(void)
{
	char path[256];
	temp_name(path, sizeof path, "conf");
	int fd = mkstemp(path);
	FILE *f = fdopen(fd, "w");
	fputs("# comment\ntheme = dark\nscroll_speed=2.5\ndark_bg = #102030\nkeep_images = no\nbogus = 1\nfit = sideways\n"
		"map H previous-tab\nmap m mute\nmap b style-book\nstyle = book\nsound = no\nunmap q\nmap <C-x> nonsense\nmap g half-down\nsearch_dir = ~/papers\n", f);
	fclose(f);
	binds_default();
	int before = nbinds;
	config_load(path);
	unlink(path);
	CHECK(cfg.theme == THEME_DARK && cfg.scroll_speed == 2.5f && cfg.dark_bg == 0x102030ff && !cfg.keep_images);
	CHECK(cfg.nerrors == 3);
	CHECK(cfg.nsearch == 1 && strstr(cfg.search_dirs[0], "/papers") && plat_is_absolute(cfg.search_dirs[0]));
	bool q = false, gg = false, h = false;
	for (int i = 0; i < nbinds; i++) { q |= !strcmp(binds[i].keys, "q"); gg |= !strcmp(binds[i].keys, "gg"); h |= !strcmp(binds[i].keys, "H"); }
	CHECK(!q && !gg && h && nbinds < before);
	Color c;
	CHECK(parse_color("#fff", &c) == false && parse_color("ff8000", &c) && c == 0xff8000ff);
#ifdef _WIN32
	/* as Explorer writes paths: they must match what history holds */
	FILE *w = fopen(path, "w");
	if (w) { fputs("search_dir = C:\\Users\\me\\Books\nsearch_dir = ~\\papers\n", w); fclose(w); }
	config_load(path);
	unlink(path);
	CHECK(cfg.nsearch == 3 && !strcmp(cfg.search_dirs[1], "C:/Users/me/Books"));
	CHECK(cfg.nsearch == 3 && !strchr(cfg.search_dirs[2], '~') && !strchr(cfg.search_dirs[2], '\\'));
#endif
}

/* The list's scroll thumb must stay inside the sheet's rounded corners. */
static void test_thumb(void)
{
	for (float unit = 1; unit <= 2; unit += .5f) {
		float radius = 22 * unit;
		Rect box = {100, 10, 100 + 700 * unit, 10 + (50 + 12 * 36 + 8) * unit};
		for (int total = 13; total < 400; total += 29) {
			float end = (float)(total - 12) * 36 * unit;
			Rect r = ui_find_thumb(box, unit, 12, total, end);
			float cx = box.x1 - radius, cy = box.y1 - radius;
			CHECK(r.x1 <= cx || r.y1 <= cy || (r.x1 - cx) * (r.x1 - cx) + (r.y1 - cy) * (r.y1 - cy) <= radius * radius);
			Rect top = ui_find_thumb(box, unit, 12, total, 0);
			CHECK(top.y0 >= box.y0 + 50 * unit && r.y1 > top.y1);
		}
	}
}

/* Themes by name, and what was chosen in the menu surviving a restart. */
static void test_choices(void)
{
	CHECK(theme_find("auto") == THEME_AUTO && theme_find("dark") == THEME_DARK);
	CHECK(theme_find("nosuch") < 0 && theme_find("") < 0);
	for (int i = 0; i < nfamilies * THEME_MODES; i++) CHECK(theme_find(theme_name(i)) == i);
	/* every family has a light side and a dark one, under one name */
	for (int f = 1; f < nfamilies; f++) {
		const Look *l = theme_look(f * THEME_MODES, false), *d = theme_look(f * THEME_MODES, true);
		CHECK(l && d && !l->dark && d->dark && !strcmp(l->name, d->name));
	}
	CHECK(!theme_look(THEME_DARK, true) && theme_find("gruvbox-auto") % THEME_MODES == THEME_AUTO);
	/* what older configs and histories name still works */
	CHECK(theme_find("sepia") == THEME_LIGHT && theme_find("nord") == THEME_DARK && theme_find("rose") == theme_find("rose-pine-dark"));
	char path[256], file[300];
	temp_name(path, sizeof path, "ui");
	CHECK(mkdtemp(path) != NULL);
	SDL_snprintf(file, sizeof file, "%s/history", path);
	hist_set_file(file);
	hist_load();
	CHECK(hist_ui_bar == -1 && !*hist_ui_theme);
	hist_ui_bar = BAR_LEFT;
	SDL_strlcpy(hist_ui_theme, "nord", sizeof hist_ui_theme);
	hist_save();
	hist_ui_bar = -1; *hist_ui_theme = 0;
	hist_load();
	CHECK(hist_ui_bar == BAR_LEFT && !strcmp(hist_ui_theme, "nord"));
	/* another window chooses; one that only loaded the file must not undo it */
	FILE *f = fopen(file, "w");
	fputs("#bar 1\n#theme mint\n", f);
	fclose(f);
	hist_load();
	f = fopen(file, "w");
	fputs("#bar 3\n#theme rose\n", f);
	fclose(f);
	hist_touch("/a/book.pdf")->opened = 5;
	hist_save();
	hist_load();
	CHECK(hist_ui_bar == BAR_RIGHT && !strcmp(hist_ui_theme, "rose"));
	/* the style is a choice too */
	CHECK(!*hist_ui_style);
	SDL_strlcpy(hist_ui_style, "ukiyo-e", sizeof hist_ui_style);
	hist_touch("/tmp/one.pdf");
	hist_save();
	*hist_ui_style = 0;
	hist_load();
	CHECK(!strcmp(hist_ui_style, "ukiyo-e"));
	CHECK(style_find("ukiyo-e") == STYLE_UKIYOE && style_find("marble") < 0);
	remove(file);
	SDL_strlcat(file, ".lock", sizeof file);
	remove(file);
	rmdir(path);
}

/* A page with a text field, written by MuPDF itself. */
static void make_form(fz_context *ctx, const char *path)
{
	pdf_document *pdf = pdf_create_document(ctx);
	fz_buffer *content = fz_new_buffer_from_copied_data(ctx, (const unsigned char *)" ", 1);
	pdf_obj *page = pdf_add_page(ctx, pdf, (fz_rect){0, 0, 612, 792}, 0, NULL, content);
	pdf_insert_page(ctx, pdf, -1, page);
	pdf_save_document(ctx, pdf, path, NULL);
	pdf_drop_obj(ctx, page);
	fz_drop_buffer(ctx, content);
	pdf_drop_document(ctx, pdf);
}

/* The way the app opens it: read whole, so that no handle is left on the file.
 * Windows will not replace a file that is held open. */
static pdf_document *open_in_memory(fz_context *ctx, const char *path)
{
	fz_buffer *buf = fz_read_file(ctx, path);
	fz_stream *stm = fz_open_buffer(ctx, buf);
	pdf_document *pdf = pdf_open_document_with_stream(ctx, stm);
	fz_drop_stream(ctx, stm);
	fz_drop_buffer(ctx, buf);
	return pdf;
}

static void test_edit(void)
{
	fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
	char path[PATH_CAP], error[256];
	temp_name(path, sizeof path, "edit");
	int fd = mkstemp(path);
	CHECK(fd >= 0);
	close(fd);
	make_form(ctx, path);
	const Rect line = {50, 100, 300, 112}, below = {50, 114, 300, 126}, elsewhere = {50, 400, 300, 412};

	pdf_document *pdf = open_in_memory(ctx, path);
	CHECK(!edit_marked(ctx, pdf, 0, &line, 1, -1));
	CHECK(edit_mark(ctx, pdf, 0, &line, 1, MARK_HIGHLIGHT, false, NULL));
	CHECK(edit_marked(ctx, pdf, 0, &line, 1, MARK_HIGHLIGHT));
	CHECK(!edit_marked(ctx, pdf, 0, &line, 1, MARK_UNDERLINE));
	CHECK(!edit_marked(ctx, pdf, 0, &below, 1, -1)); /* the next line is not marked */
	CHECK(!edit_marked(ctx, pdf, 0, &elsewhere, 1, -1));
	/* a note goes onto the mark that is there */
	CHECK(edit_mark(ctx, pdf, 0, &line, 1, MARK_HIGHLIGHT, false, "why \xc3\xa9?"));
	char *note = edit_note(ctx, pdf, 0, &line, 1);
	CHECK(note && !strcmp(note, "why \xc3\xa9?"));
	free(note);
	CHECK(edit_save(ctx, pdf, path, false, error, sizeof error));
	pdf_drop_document(ctx, pdf);

	pdf = open_in_memory(ctx, path); /* what was written is what comes back */
	note = edit_note(ctx, pdf, 0, &line, 1);
	CHECK(note && !strcmp(note, "why \xc3\xa9?"));
	free(note);
	CHECK(edit_mark(ctx, pdf, 0, &line, 1, MARK_HIGHLIGHT, true, NULL));
	CHECK(!edit_marked(ctx, pdf, 0, &line, 1, -1));
	CHECK(edit_save(ctx, pdf, path, false, error, sizeof error));
	pdf_drop_document(ctx, pdf);
	pdf = open_in_memory(ctx, path);
	CHECK(!edit_marked(ctx, pdf, 0, &line, 1, -1));
	/* a page that is not there, and a folder that cannot be written */
	CHECK(!edit_mark(ctx, pdf, 9, &line, 1, MARK_STRIKE, false, NULL));
	Field_info f;
	CHECK(!edit_field(ctx, pdf, 0, 10, 10, &f));
	CHECK(!edit_save(ctx, pdf, "/nonexistent/x.pdf", false, error, sizeof error) && *error);
	pdf_drop_document(ctx, pdf);
	remove(path);
	fz_drop_context(ctx);
}

/* Written by hand: MuPDF reads it without a cross-reference table. */
static void make_choices(const char *path)
{
	FILE *f = fopen(path, "wb");
	fputs("%PDF-1.7\n1 0 obj << /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [4 0 R] >> >> endobj\n"
		"2 0 obj << /Type /Pages /Count 1 /Kids [3 0 R] >> endobj\n"
		"3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >> endobj\n"
		"4 0 obj << /Type /Annot /Subtype /Widget /FT /Ch /Ff 131072 /T (c) /Rect [100 600 300 630] /P 3 0 R /DA (/Helv 12 Tf 0 g) /Opt [[(us) (United States)]", f);
	for (int i = 1; i < 3000; i++) fprintf(f, " (option %d)", i);
	fputs("] >> endobj\ntrailer << /Root 1 0 R >>\n", f);
	fclose(f);
}

static void test_edit_edges(void)
{
	fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
	char path[PATH_CAP], error[256];
	temp_name(path, sizeof path, "choice");
	int fd = mkstemp(path);
	CHECK(fd >= 0);
	close(fd);
	make_choices(path);
	pdf_document *pdf = open_in_memory(ctx, path);
	/* more options than are listed must not overrun; the export value is kept */
	Field_info f;
	CHECK(edit_field(ctx, pdf, 0, 200, 792 - 615, &f) && f.kind == FIELD_CHOICE && f.noptions == 2000);
	CHECK(f.noptions && !strcmp(f.options[0], "United States") && !strcmp(f.exports[0], "us") && !strcmp(f.exports[1], "option 1"));
	edit_field_free(&f);
	/* a mark over part of a line does not count as the line being marked */
	const Rect line = {50, 100, 300, 112}, word = {120, 100, 160, 112};
	CHECK(edit_mark(ctx, pdf, 0, &word, 1, MARK_HIGHLIGHT, false, NULL));
	CHECK(!edit_marked(ctx, pdf, 0, &line, 1, MARK_HIGHLIGHT));
	CHECK(edit_marked(ctx, pdf, 0, &word, 1, MARK_HIGHLIGHT));
#ifndef _WIN32
	/* a link lying where the new file would be written is left alone */
	char trap[PATH_CAP + 32], other[PATH_CAP + 32];
	SDL_snprintf(trap, sizeof trap, "%s.pagemoth-new", path);
	SDL_snprintf(other, sizeof other, "%s.other", path);
	FILE *o = fopen(other, "wb"); fputs("mine", o); fclose(o);
	CHECK(!symlink(other, trap));
	CHECK(edit_save(ctx, pdf, path, false, error, sizeof error));
	char got[8] = "";
	o = fopen(other, "rb"); CHECK(fread(got, 1, 7, o) == 4 && !strcmp(got, "mine")); fclose(o);
	remove(trap); remove(other);
#else
	(void)error;
#endif
	pdf_drop_document(ctx, pdf);
	remove(path);
	fz_drop_context(ctx);
}

static void write_text(const char *path, const char *text)
{
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (f) { fputs(text, f); fclose(f); }
}

/* Pages told apart by their width: 100, 200, 300. */
static void make_pages(fz_context *ctx, const char *path, int n, int first)
{
	pdf_document *pdf = pdf_create_document(ctx);
	for (int i = 0; i < n; i++) {
		pdf_obj *page = pdf_add_page(ctx, pdf, (fz_rect){0, 0, (float)(first + 100 * i), 500}, 0, NULL, NULL);
		pdf_insert_page(ctx, pdf, -1, page);
		pdf_drop_obj(ctx, page);
	}
	pdf_save_document(ctx, pdf, path, NULL);
	pdf_drop_document(ctx, pdf);
}

static float width_of(fz_context *ctx, pdf_document *pdf, int page)
{
	fz_page *pg = fz_load_page(ctx, (fz_document *)pdf, page);
	fz_rect r = fz_bound_page(ctx, pg);
	fz_drop_page(ctx, pg);
	return r.x1 - r.x0;
}

static void test_edit_pages(void)
{
	fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
	char dir[PATH_CAP], path[PATH_CAP + 16], more[PATH_CAP + 16], error[256];
	temp_name(dir, sizeof dir, "pages");
	CHECK(mkdtemp(dir) != NULL);
	SDL_snprintf(path, sizeof path, "%s/a.pdf", dir);
	SDL_snprintf(more, sizeof more, "%s/b.pdf", dir);
	make_pages(ctx, path, 3, 100);
	make_pages(ctx, more, 2, 700);

	pdf_document *pdf = open_in_memory(ctx, path);
	CHECK(edit_page_move(ctx, pdf, 2, 0));
	CHECK(width_of(ctx, pdf, 0) == 300 && width_of(ctx, pdf, 1) == 100 && width_of(ctx, pdf, 2) == 200);
	CHECK(edit_page_turn(ctx, pdf, 0, 90) && width_of(ctx, pdf, 0) == 500);
	CHECK(edit_page_turn(ctx, pdf, 0, -90) && width_of(ctx, pdf, 0) == 300);
	CHECK(edit_insert(ctx, pdf, 1, more, error, sizeof error) == 2);
	CHECK(pdf_count_pages(ctx, pdf) == 5 && width_of(ctx, pdf, 1) == 700 && width_of(ctx, pdf, 2) == 800 && width_of(ctx, pdf, 3) == 100);
	CHECK(edit_insert(ctx, pdf, 0, "/nonexistent.pdf", error, sizeof error) == -1 && *error);
	CHECK(edit_page_delete(ctx, pdf, 0) && !edit_page_delete(ctx, pdf, 9));
	CHECK(edit_save(ctx, pdf, path, true, error, sizeof error));
	pdf_drop_document(ctx, pdf);
	pdf = open_in_memory(ctx, path);
	CHECK(pdf_count_pages(ctx, pdf) == 4 && width_of(ctx, pdf, 0) == 700 && width_of(ctx, pdf, 3) == 200);
	while (pdf_count_pages(ctx, pdf) > 1) CHECK(edit_page_delete(ctx, pdf, 0));
	CHECK(!edit_page_delete(ctx, pdf, 0)); /* never the last one */
	pdf_drop_document(ctx, pdf);
	remove(path); remove(more); rmdir(dir);
	fz_drop_context(ctx);
}

static bool file_holds(const char *path, const char *word)
{
	FILE *f = fopen(path, "rb");
	static char buf[1 << 16];
	size_t n = f ? fread(buf, 1, sizeof buf, f) : 0, m = strlen(word);
	if (f) fclose(f);
	for (size_t i = 0; i + m <= n; i++) if (!memcmp(buf + i, word, m)) return true;
	return false;
}

/* A bookmark, a link and a form field all point at the page that goes. */
static void test_delete_leaves_nothing(void)
{
	fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
	char path[PATH_CAP], error[256];
	temp_name(path, sizeof path, "secret");
	int fd = mkstemp(path);
	CHECK(fd >= 0);
	close(fd);
	write_text(path, "%PDF-1.7\n1 0 obj << /Type /Catalog /Pages 2 0 R /Outlines 6 0 R /AcroForm << /Fields [8 0 R] >> >> endobj\n"
		"2 0 obj << /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >> endobj\n"
		"3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Annots [9 0 R] >> endobj\n"
		"4 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 5 0 R /Annots [8 0 R] >> endobj\n"
		"5 0 obj << /Length 24 >>\nstream\nBT (TOPSECRET) Tj ET    \nendstream endobj\n"
		"6 0 obj << /Type /Outlines /First 7 0 R /Last 7 0 R /Count 1 >> endobj\n"
		"7 0 obj << /Title (there) /Parent 6 0 R /Dest [4 0 R /Fit] >> endobj\n"
		"8 0 obj << /Type /Annot /Subtype /Widget /FT /Tx /T (n) /V (PRIVATEVALUE) /Rect [1 1 50 20] /P 4 0 R >> endobj\n"
		"9 0 obj << /Type /Annot /Subtype /Link /Rect [1 1 50 20] /Dest [4 0 R /Fit] >> endobj\n"
		"trailer << /Root 1 0 R >>\n");
	pdf_document *pdf = open_in_memory(ctx, path);
	CHECK(file_holds(path, "TOPSECRET") && file_holds(path, "PRIVATEVALUE"));
	CHECK(edit_page_delete(ctx, pdf, 1));
	CHECK(edit_save(ctx, pdf, path, true, error, sizeof error));
	CHECK(!file_holds(path, "TOPSECRET") && !file_holds(path, "PRIVATEVALUE"));
	pdf_drop_document(ctx, pdf);
	remove(path);
	fz_drop_context(ctx);
}

static void test_synctex_is_quick(void)
{
	fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
	char dir[PATH_CAP], pdf[PATH_CAP + 16], sync[PATH_CAP + 16], file[PATH_CAP];
	temp_name(dir, sizeof dir, "bigtex");
	CHECK(mkdtemp(dir) != NULL);
	SDL_snprintf(pdf, sizeof pdf, "%s/doc.pdf", dir);
	SDL_snprintf(sync, sizeof sync, "%s/doc.synctex", dir);
	FILE *f = fopen(sync, "wb");
	fputs("SyncTeX Version:1\nInput:1:main.tex\nUnit:1\nContent:\n{1\n", f);
	for (int i = 0; i < 200000; i++) fprintf(f, "x1,%d:6578176,%d\n", i + 1, i);
	fputs("}1\n", f);
	fclose(f);
	int line = 0;
	Uint64 t0 = SDL_GetTicks();
	CHECK(synctex_inverse(ctx, pdf, 0, 100, 1, file, sizeof file, &line));
	CHECK(SDL_GetTicks() - t0 < 5000); /* reading it all once per record takes minutes */
	remove(sync); rmdir(dir);
	fz_drop_context(ctx);
}

static void test_synctex(void)
{
	fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
	char dir[PATH_CAP], pdf[PATH_CAP + 16], sync[PATH_CAP + 16], file[PATH_CAP];
	temp_name(dir, sizeof dir, "tex");
	CHECK(mkdtemp(dir) != NULL);
	SDL_snprintf(pdf, sizeof pdf, "%s/doc.pdf", dir);
	SDL_snprintf(sync, sizeof sync, "%s/doc.synctex", dir);
	int line = 0, page = -1;
	Rect r;
	CHECK(!synctex_inverse(ctx, pdf, 0, 1, 1, file, sizeof file, &line)); /* nothing beside it */
	/* 65781.76 of TeX's units to the point */
	write_text(sync, "SyncTeX Version:1\nInput:1:/src/main.tex\nInput:2:chap.tex\nUnit:1\nContent:\n"
		"{1\n[1,1:0,0:39469056,52625408,0\n(1,7:6578176,6578176:13156352,657818,0\nx1,7:6578176,6578176\n)\n]\n}1\n"
		"{2\n(2,3,4:6578176,13156352:13156352,657818,0\n)\n}2\n");
	CHECK(synctex_inverse(ctx, pdf, 0, 150, 96, file, sizeof file, &line) && line == 7 && !strcmp(file, "/src/main.tex"));
	CHECK(synctex_inverse(ctx, pdf, 1, 150, 195, file, sizeof file, &line) && line == 3 && !strcmp(file, "chap.tex"));
	CHECK(!synctex_inverse(ctx, pdf, 5, 1, 1, file, sizeof file, &line));
	CHECK(synctex_forward(ctx, pdf, "/src/main.tex", 2, &page, &r) && page == 0); /* the next line that made something */
	CHECK(r.x0 > 99 && r.x0 < 101 && r.x1 > 299 && r.x1 < 301 && r.y1 > 99 && r.y1 < 103);
	CHECK(synctex_forward(ctx, pdf, "chap.tex", 3, &page, &r) && page == 1);
	CHECK(!synctex_forward(ctx, pdf, "other.tex", 3, &page, &r));
	remove(sync); rmdir(dir);
	fz_drop_context(ctx);
}

static void test_hostile_names(void)
{
	/* a share of someone else's is not even looked at */
	CHECK(path_foreign_share("//attacker.example/share/a.tex", "/home/me/x.pdf"));
	CHECK(path_foreign_share("\\\\attacker.example\\share\\a.tex", "C:/Users/me/x.pdf"));
	CHECK(path_foreign_share("//server/other/a.tex", "//server/papers/x.pdf"));
	CHECK(path_foreign_share("//server/papers", "//server/papers/x.pdf"));
	CHECK(!path_foreign_share("//server/papers/tex/a.tex", "//server/papers/x.pdf"));
	CHECK(!path_foreign_share("\\\\server\\papers\\a.tex", "//server/papers/x.pdf"));
	CHECK(!path_foreign_share("/home/me/a.tex", "/home/me/x.pdf"));
	CHECK(!path_foreign_share("a.tex", "/home/me/x.pdf"));
	CHECK(script_safe("C:/Users/me/paper/main.tex") && !script_safe("C:/a&calc.tex") && !script_safe("C:/%PATH%.tex"));
	CHECK(text_worth_keeping(0, 0));
	CHECK(!text_worth_keeping((size_t)200 << 20, 0));
	CHECK(text_worth_keeping((size_t)200 << 20, 1));
	CHECK(!text_worth_keeping((size_t)600 << 20, 1));
#ifndef _WIN32
	char dir[PATH_CAP], out[PATH_CAP], fifo[PATH_CAP + 16];
	temp_name(dir, sizeof dir, "nohome");
	CHECK(mkdtemp(dir) != NULL);
	SDL_snprintf(fifo, sizeof fifo, "%s/x.synctex", dir);
	CHECK(!mkfifo(fifo, 0600) && !plat_is_file(fifo) && !plat_is_file(dir));
	remove(fifo); rmdir(dir);
	const char *home = getenv("HOME");
	char *was = home ? xstrdup(home) : NULL;
	unsetenv("HOME");
	plat_dir("PAGEMOTH_UNSET", ".config", out, sizeof out);
	CHECK(strncmp(out, "/tmp", 4));
	if (was) setenv("HOME", was, 1);
	free(was);
#endif
}

static void test_reading(void)
{
	/* five pages, each looked at for five seconds */
	Reading r = {0};
	bool done = false;
	for (int i = 0; i < 4; i++) CHECK(!cheer_page(&r, i, i, 5, false, i * 5.0));
	CHECK(cheer_page(&r, 4, 4, 5, true, 20) && r.read == 5);
	CHECK(!cheer_page(&r, 4, 4, 5, true, 30)); /* once */
	cheer_page(&r, 0, 0, 5, false, 40);
	CHECK(r.read == 0); /* from the start again */
	/* leafed through, or jumped to: nothing to celebrate */
	for (int i = 0; i < 5; i++) done |= cheer_page(&r, i, i, 5, i == 4, 50 + i);
	CHECK(!done && r.read < 3);
	Reading jump = {0};
	CHECK(!cheer_page(&jump, 0, 0, 100, false, 0) && !cheer_page(&jump, 99, 99, 100, true, 60) && jump.read == 1);
	Reading two = {0};
	CHECK(!cheer_page(&two, 0, 0, 2, false, 0) && !cheer_page(&two, 1, 1, 2, true, 10)); /* too short to be a book */
	/* two pages side by side, odd and even books, all reach the end */
	for (int spread = 1; spread <= 2; spread++)
		for (int n = 10; n <= 13; n++) {
			Reading wide = {0};
			bool cheered = false;
			double now = 0;
			for (int page = 0; page < n; now += 10) {
				int last = page == 0 && spread == 2 ? 0 : MIN(page + 1, n - 1);
				cheered |= cheer_page(&wide, page, last, n, last == n - 1, now);
				page = last + 1;
			}
			CHECK(cheered);
		}
}

static void test_dict(void)
{
	char w[64];
	CHECK(dict_word("  Queues, ", w, sizeof w) && !strcmp(w, "queues"));
	CHECK(dict_word("Reader\xe2\x80\x99s", w, sizeof w) && !strcmp(w, "reader"));
	CHECK(dict_word("\xe2\x80\x9cwell-known\xe2\x80\x9d", w, sizeof w) && !strcmp(w, "well-known"));
	CHECK(dict_word("New York", w, sizeof w) && !strcmp(w, "new york"));
	CHECK(!dict_word("a", w, sizeof w) && !dict_word("1984", w, sizeof w) && !dict_word("...", w, sizeof w));
	CHECK(!dict_word("four words are too many", w, sizeof w) && !dict_word("abcdefgh", w, 4));

	static const char index[] = "  1 a header line\napple n 1\nbee n 2\nbee_hive n 3\ncat n 4\n";
	size_t n = sizeof index - 1;
	CHECK(dict_line(index, n, "apple") && !strncmp(dict_line(index, n, "bee"), "bee n", 5));
	CHECK(dict_line(index, n, "bee_hive") && dict_line(index, n, "cat"));
	CHECK(!dict_line(index, n, "be") && !dict_line(index, n, "dog") && !dict_line(index, n, "a") && !dict_line("", 0, "a"));

	static const char line[] = "00000001 08 n 02 braid 0 plait(a) 0 001 @ 00000002 n 0000 | hair woven; \"she wore a braid\"  \nnext";
	Sense s;
	CHECK(dict_sense(line, sizeof line - 1, "braid", &s) && !strcmp(s.def, "hair woven"));
	CHECK(!strcmp(s.example, "she wore a braid") && !strcmp(s.syn, "plait"));
	CHECK(!dict_sense("no bar here\n", 12, "x", &s) && !dict_sense("| \n", 3, "x", &s));

	if (!dict_built()) return;
	Entry e;
	CHECK(dict_ask("queue", &e) == DICT_LOADING);
	while (dict_loading()) SDL_Delay(5);
	static const char *const forms[][2] = {{"queues", "queue"}, {"mice", "mouse"}, {"ran", "run"}, {"happier", "happy"},
		{"stopped", "stop"}, {"studies", "study"}, {"making", "make"}, {"quickly", "quickly"}};
	for (int i = 0; i < COUNT(forms); i++) {
		bool found = dict_ask(forms[i][0], &e) == DICT_FOUND, has = false;
		for (int k = 0; k < e.n; k++) has |= !strcmp(e.sense[k].of, forms[i][1]) && *e.sense[k].def;
		CHECK(found && has);
	}
	CHECK(dict_ask("new york", &e) == DICT_FOUND && dict_ask("qwxzv", &e) == DICT_NONE && !e.n);
	dict_quit();
}

static void test_webster(void)
{
	static Webster w;
	fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
	static const char reply[] = "[{\"hwi\":{\"hw\":\"ser*en*dip*i*ty\",\"prs\":[{\"mw\":\"ser-en\"}]},\"fl\":\"noun\","
		"\"shortdef\":[\"a {it}lucky{/it} find {dx}see {dxt|luck||}{/dx}\",\"{sx|chance||} {a_link|fortune}\"],"
		"\"et\":[[\"text\",\"from {it}Serendip{/it}{ma}{mat|zemblanity|}{/ma}\"]]},"
		"{\"hwi\":{\"hw\":\"serendipity berry\"},\"fl\":\"noun\",\"shortdef\":[\"another word\"]},"
		"{\"hwi\":{\"hw\":\"serendipity\"},\"fl\":\"verb\",\"shortdef\":[\"to chance on\"]}]";
	CHECK(mw_parse(ctx, reply, &w) == MW_FOUND && w.n == 2);
	CHECK(!strcmp(w.word, "serendipity") && !strcmp(w.say, "ser-en") && !strcmp(w.origin, "from Serendip"));
	CHECK(!strcmp(w.use[0].part, "noun") && w.use[0].n == 2 && !strcmp(w.use[1].part, "verb"));
	CHECK(!strcmp(w.use[0].def[0], "a lucky find") && !strcmp(w.use[0].def[1], "chance fortune"));
	CHECK(mw_parse(ctx, "[\"serendipitous\"]", &w) == MW_NONE && mw_parse(ctx, "[]", &w) == MW_NONE);
	CHECK(mw_parse(ctx, "Invalid API key. Not subscribed for this reference.", &w) == MW_BADKEY);
	CHECK(mw_parse(ctx, "<html>", &w) == MW_FAILED && mw_parse(ctx, "[{\"hwi\":", &w) == MW_FAILED);
	static char deep[100001];
	memset(deep, '[', sizeof deep - 1);
	CHECK(mw_parse(ctx, deep, &w) == MW_FAILED);

	char path[256], file[300];
	temp_name(path, sizeof path, "key");
	CHECK(mkdtemp(path) != NULL);
	SDL_snprintf(file, sizeof file, "%s/key", path);
	mw_set_file(file);
	CHECK(!mw_has_key() && mw_set_key("short") == MW_KEY_BAD && mw_set_key("has\"quote-1234") == MW_KEY_BAD && mw_set_key("a&b=c-12345") == MW_KEY_BAD);
	CHECK(mw_set_key("  0f3a-77bc-12  \n") == MW_KEY_KEPT && mw_has_key());
	struct stat st;
	CHECK(!stat(file, &st));
#ifndef _WIN32
	CHECK((st.st_mode & 0777) == 0600); /* nobody else may read it */
#endif
	mw_set_file(file); /* read again */
	CHECK(mw_has_key());

	/* answers are kept for thirty days, and come back without a request */
	static Webster got;
	long long now = (long long)time(NULL), day = 86400;
	CHECK(mw_parse(ctx, reply, &w) == MW_FOUND);
	mw_remember("serendipity", MW_FOUND, &w, now);
	mw_remember("qwxzv", MW_NONE, &got, now);
	mw_remember("unreachable", MW_FAILED, &got, now);
	mw_set_file(file);
	CHECK(mw_ask("serendipity", &got, true) == MW_FOUND && !mw_pending() && !strcmp(got.use[0].def[0], "a lucky find"));
	/* with no person behind it, nothing is asked: only what is kept answers */
	CHECK(mw_ask("notaskedfor", &got, false) == MW_OFF && !mw_pending());
	CHECK(mw_ask("serendipity", &got, false) == MW_FOUND);
	CHECK(mw_recall("qwxzv", &got, now) == MW_NONE && mw_recall("unreachable", &got, now) == MW_OFF);
	CHECK(mw_recall("serendipity", &got, now + 29 * day) == MW_FOUND);
	CHECK(mw_recall("serendipity", &got, now + 31 * day) == MW_OFF && mw_recall("serendipity", &got, now - 2 * day) == MW_OFF);
	char answers[320];
	SDL_snprintf(answers, sizeof answers, "%s.cache", file);
	CHECK(!stat(answers, &st));
#ifndef _WIN32
	CHECK((st.st_mode & 0777) == 0600);
#endif
	/* no more than five hundred: the oldest asked makes room */
	for (int i = 0; i < 500; i++) {
		char word[16];
		SDL_snprintf(word, sizeof word, "w%d", i);
		mw_remember(word, MW_NONE, &got, now);
	}
	CHECK(mw_recall("w0", &got, now) == MW_NONE && mw_recall("serendipity", &got, now) == MW_OFF);
	/* a damaged file is nothing kept */
	FILE *f = fopen(answers, "wb");
	CHECK(f && fputs("not answers at all", f) >= 0 && !fclose(f));
	CHECK(mw_recall("w0", &got, now) == MW_OFF);
	mw_remember("serendipity", MW_FOUND, &w, now);
	CHECK(mw_recall("serendipity", &got, now) == MW_FOUND);
	/* a time no clock gave does not overflow */
	mw_remember("ancient", MW_NONE, &got, LLONG_MIN);
	CHECK(mw_recall("ancient", &got, now) == MW_OFF);
	/* what is too old leaves the disk when the key is next read */
	mw_remember("stale", MW_NONE, &got, now - 31 * day);
	struct stat with;
	CHECK(!stat(answers, &with));
	mw_set_file(file);
	CHECK(mw_has_key() && !stat(answers, &st) && st.st_size < with.st_size);
	/* another window removed the key: this one writes nothing back */
	CHECK(!remove(file) && !remove(answers));
	mw_remember("serendipity", MW_FOUND, &w, now);
	CHECK(stat(answers, &st));
	CHECK(mw_set_key("0f3a-77bc-12") == MW_KEY_KEPT);
	mw_remember("serendipity", MW_FOUND, &w, now);
	CHECK(mw_set_key("") == MW_KEY_KEPT && !mw_has_key() && stat(file, &st) && stat(answers, &st));
	char nowhere[320];
	SDL_snprintf(nowhere, sizeof nowhere, "%s/missing/key", path);
	mw_set_file(nowhere);
	CHECK(mw_set_key("0f3a-77bc-12") == MW_KEY_UNSAVED && mw_has_key());
	mw_set_file(file);
#ifdef _WIN32
	/* never by its name alone: that would look in the current folder */
	SDL_PropertiesID props = SDL_CreateProperties();
	char curl[PATH_CAP];
	CHECK(plat_curl(props, curl, sizeof curl) && plat_is_absolute(curl));
	SDL_DestroyProperties(props);
#endif
	rmdir(path);
	fz_drop_context(ctx);
}

static char asked[4][REMOTE_LINE];
static int nasked;
static char *fake_window(const char *request)
{
	if (nasked < 4) SDL_strlcpy(asked[nasked], request, sizeof asked[0]);
	nasked++;
	return xstrdup("{\"ok\":true,\"state\":\"ready\"}");
}
static char *no_window(const char *request) { (void)request; return NULL; }

/* Answers with three megabytes: more than any buffer first guesses. */
static void long_answer(intptr_t conn, const char *line)
{
	size_t n = 3 << 20;
	char *s = xcalloc(1, n + 1);
	memset(s, line[0], n);
	plat_reply(conn, s);
	free(s);
}

static void test_socket(void)
{
	char path[256];
	temp_name(path, sizeof path, "sock");
	CHECK(mkdtemp(path) != NULL);
	char file[300];
	SDL_snprintf(file, sizeof file, "%s/s", path);
	SDL_setenv_unsafe("PAGEMOTH_SOCKET", file, 1);
	CHECK(!plat_ask("state"));
	CHECK(plat_serve(long_answer));
	CHECK(!plat_serve(long_answer)); /* it is taken */
	char *r = plat_ask("x");
	CHECK(r && strlen(r) == 3 << 20 && r[0] == 'x');
	free(r);
	remove(file); /* gone from under it: stopping must still return */
	plat_serve_stop();
	CHECK(plat_serve(long_answer));
	plat_serve_stop();
	CHECK(!plat_ask("state") && remove(file)); /* and it takes its socket with it */
	SDL_snprintf(file, sizeof file, "%s/s.lock", path);
	remove(file);
	rmdir(path);
	SDL_unsetenv_unsafe("PAGEMOTH_SOCKET");
}

static char *tricky_window(const char *request)
{
	(void)request;
	nasked++;
	return xstrdup("{\"text\":\"\\\"error\\\":\\\"the page's text is not ready yet\\\"\",\"ok\":true}");
}

static void test_remote(void)
{
	CHECK(remote_refuses("delete-page") && remote_refuses("print") && remote_refuses("webster-key") && !remote_refuses("next-page") && !remote_refuses("quit"));

	static const char *const words = "Shared queues need a";
	PageText *t = xcalloc(1, sizeof *t + 64 * sizeof(Char));
	for (const char *p = words; *p; p++) t->ch[t->n++].cp = (uint32_t)*p;
	t->ch[12].eol = 1; /* "queues" ends its line, with no space after it */
	for (int i = 13; i < t->n - 1; i++) t->ch[i] = t->ch[i + 1];
	t->n--;
	int a, b;
	CHECK(remote_find(t, "QUEUES", &a, &b) && a == 7 && b == 12);
	CHECK(remote_find(t, "queues need", &a, &b) && a == 7 && b == 16);
	CHECK(!remote_find(t, "queux", &a, &b) && !remote_find(t, "queuesneed x", &a, &b) && !remote_find(t, "absent", &a, &b) && !remote_find(t, "", &a, &b));
	free(t);

	fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
	char *r = mcp_answer(ctx, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-03-26\"}}", fake_window);
	CHECK(r && strstr(r, "\"id\":1") && strstr(r, "2025-03-26") && strstr(r, "\"pagemoth\""));
	free(r);
	CHECK(!mcp_answer(ctx, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", fake_window));
	r = mcp_answer(ctx, "{\"id\":\"a\",\"method\":\"tools/list\"}", fake_window);
	CHECK(r && strstr(r, "open_file") && strstr(r, "go_to_page") && strstr(r, "select_text") && strstr(r, "read_state") && strstr(r, "read_page"));
	free(r);
	r = mcp_answer(ctx, "{\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"select_text\",\"arguments\":{\"text\":\"a\\nquit\"}}}", fake_window);
	CHECK(r && strstr(r, "\"isError\":false") && nasked == 1 && !strcmp(asked[0], "select a quit")); /* one line, one request */
	free(r);
	r = mcp_answer(ctx, "{\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"go_to_page\",\"arguments\":{\"page\":4}}}", fake_window);
	CHECK(r && nasked == 2 && !strcmp(asked[1], "goto 4"));
	free(r);
	r = mcp_answer(ctx, "{\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"read_state\"}}", no_window);
	CHECK(r && strstr(r, "\"isError\":true") && strstr(r, "--remote"));
	free(r);
	r = mcp_answer(ctx, "{\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"delete_page\"}}", fake_window);
	CHECK(r && strstr(r, "-32602") && nasked == 2);
	free(r);
	r = mcp_answer(ctx, "{\"id\":6,\"method\":\"nonsense\"}", fake_window);
	CHECK(r && strstr(r, "-32601"));
	free(r);
	CHECK(!mcp_answer(ctx, "not json", fake_window) && !mcp_answer(ctx, "[1,2", fake_window) && !mcp_answer(ctx, "7", fake_window));
	/* what a page holds is not the window saying that it is still reading */
	nasked = 0;
	r = mcp_answer(ctx, "{\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"read_page\"}}", tricky_window);
	CHECK(r && nasked == 1);
	free(r);
	/* control characters stay escaped, and what lies beyond U+FFFF stays itself */
	r = mcp_answer(ctx, "{\"id\":\"a\\u001fb\xf0\x9d\x91\xa5\",\"method\":\"ping\"}", fake_window);
	CHECK(r && strstr(r, "\"a\\u001fb\xf0\x9d\x91\xa5\""));
	free(r);
	fz_drop_context(ctx);
}

static void test_tour(void)
{
	CHECK(tour_done_by(0, "scroll-down", 0, true) && !tour_done_by(0, "scroll", 0, true) && !tour_done_by(0, "down", 0, true));
	CHECK(!tour_done_by(ntour - 1, "help", 0, true) && !tour_done_by(-1, "help", 0, true) && !tour_done_by(ntour, "help", 0, true));
	for (int i = 0; i < ntour; i++) {
		CHECK(tour[i].counted == !strncmp(tour[i].title, "Numbers", 7));
		if (tour[i].counted) CHECK(!tour_done_by(i, "next-page", 0, true) && tour_done_by(i, "next-page", 3, true));
		/* a step that points at a button says what to do without it */
		CHECK(!tour[i].needs == !tour[i].without && !tour[i].needs == !tour[i].instead);
		/* every command a step waits for exists; names with @ are the pointer's */
		const char *lists[2] = {tour[i].commands, tour[i].instead ? tour[i].instead : ""};
		for (int k = 0; k < 2; k++)
			for (const char *p = lists[k]; *p;) {
				char name[32] = {0};
				size_t n = strcspn(p, " ");
				memcpy(name, p, MIN(n, sizeof name - 1));
				CHECK(*name == '@' || cmd_find(name) != NULL);
				p += n;
				p += strspn(p, " ");
			}
	}
	Bar b;
	char list[320];
	CHECK(bar_parse(&b, BAR_DEFAULT) && b.n == 2);
	bar_add(&b, tool_find("search"), ZONE_START, 0);
	bar_add(&b, tool_find("search"), ZONE_START, 1); /* moves, never doubles */
	bar_add(&b, tool_find("open"), ZONE_MIDDLE, -1);
	bar_add(&b, tool_find("print"), ZONE_END, 0);
	bar_format(&b, list, sizeof list);
	CHECK(!strcmp(list, "zoom,search|open|print,page"));
	CHECK(bar_place(&b, tool_find("page")) == 1 && bar_place(&b, tool_find("open")) == 0 && bar_place(&b, tool_find("fit")) < 0);
	Bar again;
	char same[320];
	CHECK(bar_parse(&again, list));
	bar_format(&again, same, sizeof same);
	CHECK(!strcmp(list, same));
	/* a list from before there were pills: three zoom buttons become the one,
	 * and the page number stays at the far end */
	CHECK(bar_parse(&b, "zoom-out,zoom,zoom-in,page,open"));
	bar_format(&b, list, sizeof list);
	CHECK(!strcmp(list, "zoom,open||page"));
	/* minus and plus are no components of their own, wherever a list names them */
	CHECK(bar_parse(&b, "zoom-in,open,zoom-out||") && b.n == 2);
	bar_format(&b, list, sizeof list);
	CHECK(!strcmp(list, "zoom,open||"));
	CHECK(tool_find("zoom-in") < 0 && tool_find("zoom-out") < 0);
	CHECK(!bar_parse(&b, "open, nonsense,open") && b.n == 1);
	bar_remove(&b, tool_find("open"));
	bar_format(&b, list, sizeof list);
	CHECK(!strcmp(list, "none") && bar_parse(&b, list) && !b.n);
	/* everything in the menu is a component, and it holds what it is told to */
	CHECK(menu_parse(&b, MENU_DEFAULT) && b.n == 16);
	CHECK(menu_parse(&b, "open,zoom-out,zoom,zoom-in,page") && b.n == 3);
	/* lists saved before that get the parts that were always there */
	char old[320] = "search,open";
	menu_upgrade(old, sizeof old);
	CHECK(!strcmp(old, "search,open,colours,move-bar,style,help,tutorial,about||"));
	SDL_strlcpy(old, "none", sizeof old);
	menu_upgrade(old, sizeof old);
	CHECK(menu_parse(&b, old) && b.n == 6);
	/* the mute button went with the style it was for: lists that name it still read */
	CHECK(bar_parse(&b, "zoom||mute,page") && b.n == 2 && tool_find("mute") < 0);
	CHECK(style_find("book") < 0 && !cmd_find("style-book") && !cmd_find("mute"));
	for (int i = 0; i < ntools; i++) CHECK(cmd_find(tools[i].command) && tool_find(tools[i].name) == i);
	/* names from before still say what they meant */
	CHECK(theme_find("gruvbox") == theme_find("gruvbox-dark") && theme_find("gruvbox-auto") % THEME_MODES == THEME_AUTO);
	for (int i = 0; i < nfamilies * THEME_MODES; i++) CHECK(theme_find(theme_name(i)) == i);
	CHECK(cmd_find("theme-sepia") == cmd_find("theme-light") && cmd_find("theme-rose") == cmd_find("theme-rose-pine"));
}

static void test_lines(void)
{
	const char *p = "  one two three four\r\nfive";
	size_t len;
	const char *l = next_line(&p, 10, &len);
	CHECK(l && len == 7 && !strncmp(l, "one two", len));
	l = next_line(&p, 10, &len);
	CHECK(l && len == 10 && !strncmp(l, "three four", len));
	l = next_line(&p, 10, &len);
	CHECK(l && len == 4 && !strncmp(l, "five", len));
	CHECK(!next_line(&p, 10, &len));
	/* a note that is not really text must not stop the reader for ever */
	char junk[301];
	memset(junk, 0x80, 300);
	junk[300] = 0;
	p = junk;
	int lines = 0;
	while (lines < 100 && next_line(&p, 72, &len)) lines++;
	CHECK(lines == 5);
}

int main(void)
{
	test_edit();
	test_edit_edges();
	test_edit_pages();
	test_synctex();
	test_lines();
	test_tour();
	test_dict();
	test_webster();
	test_remote();
	test_socket();
	test_reading();
	test_hostile_names();
	test_synctex_is_quick();
	test_delete_leaves_nothing();
	test_fuzzy(); test_utf8(); test_text(); test_history(); test_config(); test_thumb(); test_choices();
	printf("%d passed, %d failed\n", passed, failed);
	return failed != 0;
}
