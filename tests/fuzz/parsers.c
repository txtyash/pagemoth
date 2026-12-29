/* Fuzzes the parsers of text that pagemoth did not write itself: the config
 * file, the history file, SyncTeX files and finder queries against file names, and
 * selected text on its way into the dictionary, Merriam-Webster's replies and messages to the MCP server. PDF parsing is
 * MuPDF's job and is fuzzed upstream. The first byte picks the target.
 *
 *   make BUNDLED=1 fuzz FUZZ_SECONDS=60
 */
#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void write_file(const char *path, const uint8_t *data, size_t n)
{
	FILE *f = fopen(path, "wb");
	if (!f) abort();
	fwrite(data, 1, n, f);
	fclose(f);
}

static void forget_config(void)
{
	for (int i = 0; i < cfg.nerrors; i++) free(cfg.errors[i]);
	for (int i = 0; i < cfg.nsearch; i++) free(cfg.search_dirs[i]);
	cfg.nerrors = cfg.nsearch = 0;
}

static char *nobody(const char *request) { (void)request; return NULL; }
static void quiet(void *user, const char *message) { (void)user; (void)message; }

/* Marking, filling in and rearranging, on whatever MuPDF makes of the bytes. */
static void edit_pdf(const uint8_t *data, size_t n)
{
	static fz_context *ctx;
	if (!ctx) {
		ctx = fz_new_context(NULL, NULL, 8 << 20);
		fz_set_warning_callback(ctx, quiet, NULL);
		fz_set_error_callback(ctx, quiet, NULL);
	}
	fz_buffer *buf = NULL; fz_stream *stm = NULL; pdf_document *pdf = NULL;
	fz_var(buf); fz_var(stm); fz_var(pdf);
	fz_try(ctx) {
		buf = fz_new_buffer_from_copied_data(ctx, data, n);
		stm = fz_open_buffer(ctx, buf);
		pdf = pdf_open_document_with_stream(ctx, stm);
		int pages = pdf_count_pages(ctx, pdf);
		const Rect r = {10, 10, 300, 40};
		if (pages > 0 && pages < 50) {
			edit_mark(ctx, pdf, 0, &r, 1, MARK_HIGHLIGHT, false, "note");
			free(edit_note(ctx, pdf, 0, &r, 1));
			edit_marked(ctx, pdf, 0, &r, 1, -1);
			for (float y = 0; y < 800; y += 97) {
				Field_info f;
				if (!edit_field(ctx, pdf, 0, 100, y, &f)) continue;
				edit_field_set(ctx, pdf, 0, 100, y, f.noptions ? f.exports[0] : "x");
				edit_field_free(&f);
			}
			edit_page_turn(ctx, pdf, 0, 90);
			edit_page_move(ctx, pdf, 0, pages - 1);
			edit_page_delete(ctx, pdf, 0);
		}
	}
	fz_always(ctx) { pdf_drop_document(ctx, pdf); fz_drop_stream(ctx, stm); fz_drop_buffer(ctx, buf); }
	fz_catch(ctx) fz_ignore_error(ctx);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
	static char path[64];
	if (!*path) {
		SDL_snprintf(path, sizeof path, "/tmp/pagemoth-fuzz-%d", (int)getpid());
		binds_default();
	}
	if (!n) return 0;
	const uint8_t kind = data[0] % 9;
	data++, n--;
	if (kind == 0) {
		write_file(path, data, n);
		config_load(path);
		forget_config();
	} else if (kind == 1) {
		write_file(path, data, n);
		hist_set_file(path);
		hist_load();
	} else if (kind == 3) {
		char sync[80], file[PATH_CAP];
		static fz_context *ctx;
		if (!ctx) ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
		SDL_snprintf(sync, sizeof sync, "%s.synctex", path);
		write_file(sync, data, n);
		int line, page;
		Rect r;
		synctex_inverse(ctx, path, 0, 100, 100, file, sizeof file, &line);
		synctex_forward(ctx, path, "main.tex", 5, &page, &r);
	} else if (kind == 4) {
		char *s = xrealloc(NULL, n + 1);
		memcpy(s, data, n);
		s[n] = 0;
		const char *p = s;
		size_t len, left = strlen(s) + 1;
		while (next_line(&p, 72, &len)) if (!len || !--left) abort(); /* it must end */
		free(s);
	} else if (kind == 6) {
		/* "selection\0dictionary text" */
		char *s = xcalloc(n + 2, 1), word[64];
		memcpy(s, data, n);
		const char *text = s + strlen(s) + 1;
		if (text > s + n) text = s;
		if (dict_word(s, word, sizeof word)) {
			Sense sense;
			dict_line(text, (size_t)(s + n - text), word);
			dict_sense(text, (size_t)(s + n - text), word, &sense);
		}
		free(s);
	} else if (kind == 8) {
		static fz_context *ctx;
		if (!ctx) { ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT); fz_set_warning_callback(ctx, quiet, NULL); }
		char *s = xcalloc(n + 1, 1);
		memcpy(s, data, n);
		free(mcp_answer(ctx, s, nobody));
		free(s);
	} else if (kind == 7) {
		static fz_context *ctx;
		static Webster entry;
		if (!ctx) { ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT); fz_set_warning_callback(ctx, quiet, NULL); }
		char *s = xcalloc(n + 1, 1);
		memcpy(s, data, n);
		mw_parse(ctx, s, &entry);
		free(s);
	} else if (kind == 5) {
		edit_pdf(data, n);
	} else {
		/* "query\0text" */
		char *s = xcalloc(n + 2, 1);
		memcpy(s, data, n);
		const char *text = s + strlen(s) + 1;
		int pos[FUZZY_MAX_HITS], npos;
		if (text > s + n) text = s;
		fuzzy_match(s, text, pos, &npos);
		free(s);
	}
	return 0;
}
