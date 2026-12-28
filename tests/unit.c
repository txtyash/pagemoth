/* Unit tests for the parts that work without a window. */
#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
		"map H previous-tab\nunmap q\nmap <C-x> nonsense\nmap g half-down\nsearch_dir = ~/papers\n", f);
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
	CHECK(theme_find("sepia") == THEME_NAMED && theme_find("nosuch") < 0 && theme_find("") < 0);
	for (int i = 0; i < THEME_NAMED + nlooks; i++) CHECK(theme_find(theme_name(i)) == i);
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
	CHECK(edit_save(ctx, pdf, path, error, sizeof error));
	pdf_drop_document(ctx, pdf);

	pdf = open_in_memory(ctx, path); /* what was written is what comes back */
	note = edit_note(ctx, pdf, 0, &line, 1);
	CHECK(note && !strcmp(note, "why \xc3\xa9?"));
	free(note);
	CHECK(edit_mark(ctx, pdf, 0, &line, 1, MARK_HIGHLIGHT, true, NULL));
	CHECK(!edit_marked(ctx, pdf, 0, &line, 1, -1));
	CHECK(edit_save(ctx, pdf, path, error, sizeof error));
	pdf_drop_document(ctx, pdf);
	pdf = open_in_memory(ctx, path);
	CHECK(!edit_marked(ctx, pdf, 0, &line, 1, -1));
	/* a page that is not there, and a folder that cannot be written */
	CHECK(!edit_mark(ctx, pdf, 9, &line, 1, MARK_STRIKE, false, NULL));
	Field_info f;
	CHECK(!edit_field(ctx, pdf, 0, 10, 10, &f));
	CHECK(!edit_save(ctx, pdf, "/nonexistent/x.pdf", error, sizeof error) && *error);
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
	CHECK(edit_save(ctx, pdf, path, error, sizeof error));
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

int main(void)
{
	test_edit();
	test_edit_edges();
	test_fuzzy(); test_utf8(); test_text(); test_history(); test_config(); test_thumb(); test_choices();
	printf("%d passed, %d failed\n", passed, failed);
	return failed != 0;
}
