/* Fuzzes the parsers of text that pagemoth did not write itself: the config
 * file, the history file, SyncTeX files and finder queries against file names. PDF parsing is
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

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
	static char path[64];
	if (!*path) {
		SDL_snprintf(path, sizeof path, "/tmp/pagemoth-fuzz-%d", (int)getpid());
		binds_default();
	}
	if (!n) return 0;
	const uint8_t kind = data[0] % 4;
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
