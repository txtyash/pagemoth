/* The dictionary: Open English WordNet, carried inside the program and read in
 * the background when a word is first selected. Its files are plain sorted text
 * made to be searched by halving, so nothing is built from them. Looking a word
 * up sends nothing anywhere. */
#include "pagemoth.h"
#include <stdlib.h>
#include <string.h>

/* ---- the text of a selection, as a word to look for ---- */

/* Lower case, without what surrounds it. False unless it is one to three words. */
bool dict_word(const char *sel, char *out, size_t cap)
{
	size_t n = 0;
	int words = 0;
	bool gap = true, letters = false;
	for (const unsigned char *p = (const unsigned char *)sel; *p; p++) {
		unsigned char c = *p;
		if (p[0] == 0xe2 && p[1] == 0x80 && p[2]) { /* typographic quotes and dashes */
			c = p[2] == 0x99 || p[2] == 0x98 ? '\'' : p[2] == 0x90 || p[2] == 0x91 ? '-' : ' ';
			p += 2;
		}
		if (c >= 'A' && c <= 'Z') c += 32;
		bool part = (c >= 'a' && c <= 'z') || c >= 0x80 || ((c == '-' || c == '\'') && !gap);
		if (!part) {
			if (c >= '0' && c <= '9') return false;
			gap = true;
			continue;
		}
		if (gap && n) { if (n + 1 >= cap) return false; out[n++] = ' '; }
		if (gap) words++;
		gap = false;
		letters |= c != '-' && c != '\'';
		if (n + 1 >= cap) return false;
		out[n++] = (char)c;
	}
	while (n && (out[n - 1] == '-' || out[n - 1] == '\'')) n--;
	if (n > 2 && !strncmp(out + n - 2, "'s", 2)) n -= 2;
	out[n] = 0;
	return letters && n > 1 && words <= 3;
}

/* ---- searching the files ---- */

/* The line of a sorted index or exception file that begins with this word. */
const char *dict_line(const char *data, size_t len, const char *word)
{
	size_t lo = 0, hi = len, w = strlen(word);
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		while (mid > lo && data[mid - 1] != '\n') mid--;
		size_t end = mid;
		while (end < len && data[end] != '\n') end++;
		size_t k = 0;
		while (mid + k < end && data[mid + k] != ' ') k++;
		int c = memcmp(data + mid, word, MIN(k, w));
		if (!c) c = k < w ? -1 : k > w;
		if (!c) return data + mid;
		if (c < 0) lo = end + 1;
		else hi = mid;
	}
	return NULL;
}

/* strlcpy would walk to the end of the whole file to report a length. */
static void copy_piece(char *to, size_t size, const char *from, size_t n)
{
	n = MIN(n, size - 1);
	memcpy(to, from, n);
	to[n] = 0;
}

/* One line, "offset ... words | gloss", as a sense. */
bool dict_sense(const char *line, size_t len, const char *word, Sense *out)
{
	const char *end = memchr(line, '\n', len);
	if (!end) end = line + len;
	const char *bar = memchr(line, '|', (size_t)(end - line));
	if (!bar) return false;
	memset(out, 0, sizeof *out);
	/* the other words that say this */
	const char *p = line;
	for (int i = 0; i < 3 && p < bar; i++) { while (p < bar && *p != ' ') p++; p++; }
	long count = p + 2 < bar ? strtol((char[]){p[0], p[1], 0}, NULL, 16) : 0;
	p += 3;
	size_t n = 0;
	for (long i = 0; i < count && p < bar; i++) {
		const char *from = p;
		while (p < bar && *p != ' ') p++;
		size_t k = (size_t)(p - from);
		const char *mark = memchr(from, '(', k); /* "(p)": where an adjective may stand */
		if (mark) k = (size_t)(mark - from);
		bool same = k == strlen(word);
		for (size_t j = 0; same && j < k; j++) same = SDL_tolower((unsigned char)from[j]) == (word[j] == ' ' ? '_' : word[j]);
		if (!same && n + k + 3 < sizeof out->syn) {
			if (n) { out->syn[n++] = ','; out->syn[n++] = ' '; }
			for (size_t j = 0; j < k; j++) out->syn[n++] = from[j] == '_' ? ' ' : from[j];
		}
		for (p++; p < bar && *p != ' ';) p++; /* its number */
		p++;
	}
	/* the meaning, then perhaps an example in quotes */
	const char *g = bar + 1;
	while (g < end && *g == ' ') g++;
	const char *quote = g < end ? memchr(g, '"', (size_t)(end - g)) : NULL;
	const char *stop = quote ? quote : end;
	while (stop > g && (stop[-1] == ' ' || stop[-1] == ';')) stop--;
	copy_piece(out->def, sizeof out->def, g, (size_t)(stop - g));
	if (quote) {
		const char *q = memchr(quote + 1, '"', (size_t)(end - quote - 1));
		if (q) copy_piece(out->example, sizeof out->example, quote + 1, (size_t)(q - quote - 1));
	}
	return *out->def != 0;
}

/* ---- the files ---- */

enum { NOUN, VERB, ADJ, ADV, PARTS };
typedef struct { unsigned char *index, *data, *exc; size_t nindex, ndata, nexc; } Part;
static Part parts[PARTS];
static SDL_AtomicInt state; /* 0 not asked, 1 loading, 2 ready, 3 failed */
static SDL_Thread *loader;

#ifdef DICT_DATA
extern const unsigned char dict_zip[], dict_zip_end[];
#ifdef __APPLE__
__asm__(".const_data\n.globl _dict_zip\n_dict_zip:\n.incbin \"" DICT_DATA "\"\n.globl _dict_zip_end\n_dict_zip_end:\n.byte 0\n.text\n");
#elif defined(_WIN32)
__asm__(".section .rdata,\"dr\"\n.globl dict_zip\ndict_zip:\n.incbin \"" DICT_DATA "\"\n.globl dict_zip_end\ndict_zip_end:\n.byte 0\n.text\n");
#else
__asm__(".pushsection .rodata\n.globl dict_zip\ndict_zip:\n.incbin \"" DICT_DATA "\"\n.globl dict_zip_end\ndict_zip_end:\n.byte 0\n.popsection\n");
#endif

static unsigned char *entry(fz_context *ctx, fz_archive *zip, const char *kind, const char *part, bool exc, size_t *len)
{
	char name[64];
	SDL_snprintf(name, sizeof name, exc ? "oewn2024/%s.exc" : "oewn2024/%s.%s", exc ? part : kind, part);
	fz_buffer *b = fz_read_archive_entry(ctx, zip, name);
	unsigned char *bytes = NULL, *out = NULL;
	*len = fz_buffer_storage(ctx, b, &bytes);
	out = malloc(*len + 1);
	if (out) { memcpy(out, bytes, *len); out[*len] = 0; }
	fz_drop_buffer(ctx, b);
	if (!out) fz_throw(ctx, FZ_ERROR_SYSTEM, "out of memory");
	return out;
}
#endif

static int load(void *unused)
{
	(void)unused;
	bool ok = false;
#ifdef DICT_DATA
	static const char *const names[PARTS] = {"noun", "verb", "adj", "adv"};
	fz_context *ctx = fz_new_context(NULL, NULL, 1 << 20); /* its own: this thread shares nothing */
	fz_stream *in = NULL; fz_archive *zip = NULL;
	if (ctx) {
		fz_var(in); fz_var(zip);
		fz_try(ctx) {
			in = fz_open_memory(ctx, dict_zip, (size_t)(dict_zip_end - dict_zip));
			zip = fz_open_archive_with_stream(ctx, in);
			for (int i = 0; i < PARTS; i++) {
				Part *p = &parts[i];
				p->index = entry(ctx, zip, "index", names[i], false, &p->nindex);
				p->data = entry(ctx, zip, "data", names[i], false, &p->ndata);
				p->exc = entry(ctx, zip, NULL, names[i], true, &p->nexc);
			}
			ok = true;
		}
		fz_always(ctx) { fz_drop_archive(ctx, zip); fz_drop_stream(ctx, in); }
		fz_catch(ctx) fz_ignore_error(ctx);
		fz_drop_context(ctx);
	}
#endif
	SDL_SetAtomicInt(&state, ok ? 2 : 3);
	SDL_Event e = {.type = SDL_EVENT_USER};
	SDL_PushEvent(&e);
	return 0;
}

bool dict_built(void)
{
#ifdef DICT_DATA
	return true;
#else
	return false;
#endif
}

bool dict_loading(void) { return SDL_GetAtomicInt(&state) == 1; }

void dict_quit(void)
{
	if (loader) SDL_WaitThread(loader, NULL);
	loader = NULL;
	for (int i = 0; i < PARTS; i++) { free(parts[i].index); free(parts[i].data); free(parts[i].exc); parts[i] = (Part){0}; }
	SDL_SetAtomicInt(&state, 0);
}

/* ---- looking a word up ---- */

/* How an ending may be taken off to find the word the dictionary lists. */
static const struct { int part; const char *end, *put; } endings[] = {
	{NOUN, "s", ""}, {NOUN, "ses", "s"}, {NOUN, "xes", "x"}, {NOUN, "zes", "z"}, {NOUN, "ches", "ch"}, {NOUN, "shes", "sh"}, {NOUN, "men", "man"}, {NOUN, "ies", "y"},
	{VERB, "s", ""}, {VERB, "ies", "y"}, {VERB, "es", "e"}, {VERB, "es", ""}, {VERB, "ed", "e"}, {VERB, "ed", ""}, {VERB, "ing", "e"}, {VERB, "ing", ""},
	{ADJ, "er", ""}, {ADJ, "est", ""}, {ADJ, "er", "e"}, {ADJ, "est", "e"}, {ADJ, "ier", "y"}, {ADJ, "iest", "y"}};

typedef struct { int part; char word[64]; const char *line; long uses; } Found;

static void found_add(Found *f, int *n, int part, const char *word)
{
	const Part *p = &parts[part];
	const char *line = dict_line((const char *)p->index, p->nindex, word);
	if (!line) return;
	for (int i = 0; i < *n; i++) if (f[i].part == part && !strcmp(f[i].word, word)) return;
	Found *x = &f[(*n)++];
	x->part = part;
	SDL_strlcpy(x->word, word, sizeof x->word);
	x->line = line;
	/* lemma pos synsets pointers symbol... senses tagged offset... */
	const char *q = strchr(line, ' ');
	long synsets = q ? strtol(q + 3, NULL, 10) : 0;
	x->uses = synsets;
}

/* The word as it is, then what it may be a form of. */
static int find(const char *word, Found *f)
{
	char w[64];
	SDL_strlcpy(w, word, sizeof w);
	for (char *s = w; *s; s++) if (*s == ' ') *s = '_';
	int n = 0;
	for (int part = 0; part < PARTS; part++) {
		int before = n;
		found_add(f, &n, part, w);
		const char *x = dict_line((const char *)parts[part].exc, parts[part].nexc, w);
		if (x) {
			char base[64] = {0};
			x += strlen(w) + 1;
			size_t k = strcspn(x, " \r\n");
			memcpy(base, x, MIN(k, sizeof base - 1));
			found_add(f, &n, part, base);
			continue;
		}
		for (int i = 0; i < COUNT(endings) && n == before; i++) {
			size_t len = strlen(w), e = strlen(endings[i].end);
			if (endings[i].part != part || len <= e + 1 || strcmp(w + len - e, endings[i].end)) continue;
			char base[64];
			SDL_snprintf(base, sizeof base, "%.*s%s", (int)(len - e), w, endings[i].put);
			found_add(f, &n, part, base);
			/* "stopped", "running": the consonant was doubled */
			if (n == before && !*endings[i].put && len > e + 2 && w[len - e - 1] == w[len - e - 2]) {
				base[len - e - 1] = 0;
				found_add(f, &n, part, base);
			}
		}
	}
	return n;
}

static void read_entry(const char *word, Entry *out)
{
	static const char *const names[PARTS] = {"noun", "verb", "adjective", "adverb"};
	Found f[2 * PARTS];
	int n = find(word, f);
	/* the part of speech with the most meanings first */
	for (int i = 1; i < n; i++)
		for (int j = i; j && f[j].uses > f[j - 1].uses; j--) { Found t = f[j]; f[j] = f[j - 1]; f[j - 1] = t; }
	for (int i = 0; i < n; i++) {
		const Part *p = &parts[f[i].part];
		const char *end = strchr(f[i].line, '\n');
		if (!end) continue;
		/* the offsets are the eight-digit numbers at the line's end */
		const char *at = end;
		while (at > f[i].line && (at[-1] == ' ' || at[-1] == '\r')) at--;
		for (long k = 0; k < f[i].uses && at - 9 >= f[i].line && at[-9] == ' '; k++) at -= k + 1 < f[i].uses ? 9 : 8;
		int shown = 0, most = n > 1 ? 2 : 4;
		for (long k = 0; k < f[i].uses; k++, at += 9) {
			size_t off = (size_t)strtoul(at, NULL, 10);
			if (shown == most || out->n == COUNT(out->sense)) { out->more++; continue; }
			char plain[64];
			SDL_strlcpy(plain, f[i].word, sizeof plain);
			for (char *s = plain; *s; s++) if (*s == '_') *s = ' ';
			if (off >= p->ndata || !dict_sense((const char *)p->data + off, p->ndata - off, plain, &out->sense[out->n])) continue;
			out->sense[out->n].part = names[f[i].part];
			if (!out->n) SDL_strlcpy(out->word, plain, sizeof out->word);
			SDL_strlcpy(out->sense[out->n].of, plain, sizeof out->sense[out->n].of);
			out->n++;
			shown++;
		}
	}
}

/* Never waits: DICT_LOADING until the files have been read. */
int dict_ask(const char *word, Entry *out)
{
	memset(out, 0, sizeof *out);
	SDL_strlcpy(out->word, word, sizeof out->word);
	int s = SDL_GetAtomicInt(&state);
	if (!s && dict_built()) {
		SDL_SetAtomicInt(&state, 1);
		loader = SDL_CreateThread(load, "dictionary", NULL);
		if (!loader) SDL_SetAtomicInt(&state, 3);
		s = SDL_GetAtomicInt(&state);
	}
	if (s == 1) return DICT_LOADING;
	if (s != 2) return DICT_OFF;
	read_entry(word, out);
	return out->n ? DICT_FOUND : DICT_NONE;
}
