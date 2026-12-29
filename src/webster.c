/* Merriam-Webster, for those who bring a key of their own. The built-in
 * dictionary always answers first; this asks dictionaryapi.com and, when an
 * answer comes, shows it in its place. The request is made by the system's
 * curl, so that nothing is linked in for it. The key goes to curl through a
 * pipe: not on its command line, where others could read it, and never into a
 * message or a log. */
#include "pagemoth.h"
#include <mupdf/fitz/json.h>
#include <stdlib.h>
#include <string.h>

#define API "https://www.dictionaryapi.com/api/v3/references/collegiate/json/"
#define REPLY_MAX (1 << 20)
#define CACHE 16

static char key[80], key_file[PATH_CAP];
static bool key_loaded;

/* The one request under way. */
static struct { SDL_Process *proc; char word[64]; char *reply; size_t len; double until; } ask;
static struct { char word[64]; int state; Webster entry; } cache[CACHE];
static int next_slot;

/* ---- the key ---- */

/* Letters, digits and dashes: nothing that could say more than "this is a key". */
static bool key_ok(const char *s)
{
	size_t n = strlen(s);
	if (n < 8 || n >= sizeof key) return false;
	for (; *s; s++) if (!SDL_isalnum((unsigned char)*s) && *s != '-') return false;
	return true;
}

static const char *file_of_key(void)
{
	if (!*key_file) {
		plat_dir("XDG_STATE_HOME", ".local/state", key_file, sizeof key_file);
		plat_mkdirs(key_file);
		SDL_strlcat(key_file, "/merriam-webster.key", sizeof key_file);
	}
	return key_file;
}

void mw_set_file(const char *path)
{
	SDL_strlcpy(key_file, path, sizeof key_file);
	key_loaded = false;
	memset(key, 0, sizeof key);
}

bool mw_has_key(void)
{
	if (!key_loaded) {
		key_loaded = true;
		FILE *f = fopen(file_of_key(), "r");
		if (f) {
			if (!fgets(key, sizeof key, f)) *key = 0;
			key[strcspn(key, "\r\n")] = 0;
			if (!key_ok(key)) memset(key, 0, sizeof key);
			fclose(f);
		}
	}
	return *key != 0;
}

static void forget_answers(void)
{
	memset(cache, 0, sizeof cache);
	mw_quit();
}

/* Keeps a key, or with "" removes the one kept. MW_KEY_UNSAVED: it is a key and
 * serves until the program ends, but could not be written down. */
int mw_set_key(const char *value)
{
	while (*value == ' ') value++;
	char k[sizeof key];
	size_t n = strcspn(value, " \r\n\t");
	if (n >= sizeof k) return MW_KEY_BAD;
	memcpy(k, value, n);
	k[n] = 0;
	if (*k && !key_ok(k)) return MW_KEY_BAD;
	forget_answers();
	remove(file_of_key()); /* so that a file made anew is the user's alone */
	memcpy(key, k, sizeof key);
	key_loaded = true;
	if (!*k) return MW_KEY_KEPT;
	FILE *f = plat_create(file_of_key(), "w");
	if (!f) return MW_KEY_UNSAVED;
	bool ok = fprintf(f, "%s\n", k) > 0;
	return fclose(f) == 0 && ok ? MW_KEY_KEPT : MW_KEY_UNSAVED;
}

/* ---- the answer ---- */

/* Merriam-Webster marks its text up in braces. Links keep their word, cross
 * references go with what they enclose, the rest goes. */
static void plain(char *to, size_t cap, const char *s)
{
	size_t n = strlen(to);
	int drop = 0;
	while (*s && n + 1 < cap) {
		if (*s != '{') { if (!drop) to[n++] = *s; s++; continue; }
		const char *end = strchr(s, '}');
		if (!end) break;
		const char *tag = s + 1;
		if (!strncmp(tag, "dx", 2) || !strncmp(tag, "ma}", 3)) drop++;
		else if (!strncmp(tag, "/dx", 3) || !strncmp(tag, "/ma}", 4)) drop -= drop > 0;
		else if (!drop) {
			const char *bar = memchr(tag, '|', (size_t)(end - tag));
			if (bar) for (const char *p = bar + 1; p < end && *p != '|' && n + 1 < cap; p++) to[n++] = *p;
		}
		s = end + 1;
	}
	while (n && to[n - 1] == ' ') n--;
	to[n] = 0;
}

static const char *text_of(fz_context *ctx, fz_json *j)
{
	return j && fz_json_is_string(ctx, j) ? fz_json_to_string(ctx, j) : "";
}
static fz_json *member(fz_context *ctx, fz_json *j, const char *name)
{
	return j && fz_json_is_object(ctx, j) ? fz_json_object_get(ctx, j, name) : NULL;
}
static fz_json *item(fz_context *ctx, fz_json *j, int i)
{
	return j && fz_json_is_array(ctx, j) && i < fz_json_array_length(ctx, j) ? fz_json_array_get(ctx, j, i) : NULL;
}

/* A headword without the dots that show where it breaks. */
static void headword(char *to, size_t cap, const char *s)
{
	size_t n = 0;
	for (; *s && n + 1 < cap; s++) if (*s != '*') to[n++] = *s;
	to[n] = 0;
}

/* The parser calls itself for every level, so a reply may not nest at will. */
bool json_shallow(const char *s)
{
	int depth = 0;
	bool quoted = false;
	for (; *s; s++) {
		if (quoted) { if (*s == '\\' && s[1]) s++; else if (*s == '"') quoted = false; }
		else if (*s == '"') quoted = true;
		else if (*s == '[' || *s == '{') { if (++depth > 40) return false; }
		else if (*s == ']' || *s == '}') depth--;
	}
	return true;
}

/* Reads a reply: an array of entries, or of other spellings when there is none. */
int mw_parse(fz_context *ctx, const char *reply, Webster *out)
{
	memset(out, 0, sizeof *out);
	while (SDL_isspace((unsigned char)*reply)) reply++;
	if (!SDL_strncasecmp(reply, "invalid api key", 15)) return MW_BADKEY;
	if (*reply != '[' || !json_shallow(reply)) return MW_FAILED;
	int state = MW_FAILED;
	fz_pool *pool = NULL;
	fz_var(pool);
	fz_var(state);
	fz_try(ctx) {
		pool = fz_new_pool(ctx);
		fz_json *all = fz_parse_json(ctx, pool, reply);
		for (int i = 0; i < 20 && out->n < COUNT(out->use); i++) {
			fz_json *e = item(ctx, all, i), *hwi = member(ctx, e, "hwi"), *defs = member(ctx, e, "shortdef");
			char word[64];
			headword(word, sizeof word, text_of(ctx, member(ctx, hwi, "hw")));
			if (!*word || !item(ctx, defs, 0)) continue;
			/* the first entry says which word this is; idioms that follow are not it */
			if (out->n && SDL_strcasecmp(word, out->word)) continue;
			if (!out->n) {
				SDL_strlcpy(out->word, word, sizeof out->word);
				SDL_strlcpy(out->say, text_of(ctx, member(ctx, item(ctx, member(ctx, hwi, "prs"), 0), "mw")), sizeof out->say);
			}
			WebsterUse *u = &out->use[out->n++];
			SDL_strlcpy(u->part, text_of(ctx, member(ctx, e, "fl")), sizeof u->part);
			for (int k = 0; k < 12 && u->n < COUNT(u->def) && item(ctx, defs, k); k++) {
				plain(u->def[u->n], sizeof u->def[0], text_of(ctx, item(ctx, defs, k)));
				if (*u->def[u->n]) u->n++;
			}
			fz_json *et = member(ctx, e, "et");
			for (int k = 0; k < 12 && !*out->origin && item(ctx, et, k); k++)
				if (!strcmp(text_of(ctx, item(ctx, item(ctx, et, k), 0)), "text"))
					plain(out->origin, sizeof out->origin, text_of(ctx, item(ctx, item(ctx, et, k), 1)));
		}
		state = out->n ? MW_FOUND : MW_NONE;
	}
	fz_always(ctx) fz_drop_pool(ctx, pool);
	fz_catch(ctx) { fz_ignore_error(ctx); state = MW_FAILED; }
	return state;
}

/* ---- the request ---- */

/* curl's configuration, on its input. */
static void request(char *to, size_t cap, const char *word)
{
	char path[200];
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)word; *p && n + 4 < sizeof path; p++) {
		if (SDL_isalnum(*p) || *p == '-') path[n++] = (char)*p;
		else { SDL_snprintf(path + n, 4, "%%%02X", *p); n += 3; }
	}
	path[n] = 0;
	SDL_snprintf(to, cap, "url = \"" API "%s?key=%s\"\n", path, key);
}

static int start(const char *word)
{
	/* -q first: a .curlrc could ask for a trace, which would hold the key */
	char curl[PATH_CAP];
	const char *const args[] = {curl, "-q", "--silent", "--max-time", "8", "--max-filesize", "1048576",
		"--proto", "=https", "--write-out", "\n%{http_code}", "--config", "-", NULL};
	SDL_PropertiesID p = SDL_CreateProperties();
	SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
	SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
	SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
	SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
	ask.proc = plat_curl(p, curl, sizeof curl) ? SDL_CreateProcessWithProperties(p) : NULL;
	SDL_DestroyProperties(p);
	if (!ask.proc) return MW_NOCURL;
	char config[512];
	request(config, sizeof config, word);
	SDL_IOStream *in = SDL_GetProcessInput(ask.proc);
	if (in) { SDL_WriteIO(in, config, strlen(config)); SDL_CloseIO(in); }
	memset(config, 0, sizeof config);
	SDL_strlcpy(ask.word, word, sizeof ask.word);
	ask.reply = xcalloc(1, REPLY_MAX);
	ask.len = 0;
	ask.until = app.now + 10;
	return MW_LOADING;
}

static void end(void)
{
	if (ask.proc) { SDL_KillProcess(ask.proc, true); SDL_WaitProcess(ask.proc, true, NULL); SDL_DestroyProcess(ask.proc); }
	free(ask.reply);
	ask.proc = NULL;
	ask.reply = NULL;
}

static void keep(const char *word, int state, const Webster *entry)
{
	SDL_strlcpy(cache[next_slot].word, word, sizeof cache[0].word);
	cache[next_slot].state = state;
	cache[next_slot].entry = *entry;
	next_slot = (next_slot + 1) % CACHE;
}

/* Takes what has arrived, without waiting. */
void mw_step(void)
{
	if (!ask.proc) return;
	SDL_IOStream *out = SDL_GetProcessOutput(ask.proc);
	size_t got;
	while (out && ask.len + 1 < REPLY_MAX && (got = SDL_ReadIO(out, ask.reply + ask.len, REPLY_MAX - 1 - ask.len)) > 0) ask.len += got;
	int code = 0;
	bool exited = SDL_WaitProcess(ask.proc, false, &code);
	if (!exited && app.now < ask.until && ask.len + 1 < REPLY_MAX) return;
	/* it has ended: what is left in the pipe is all there will be */
	while (exited && out && ask.len + 1 < REPLY_MAX && (got = SDL_ReadIO(out, ask.reply + ask.len, REPLY_MAX - 1 - ask.len)) > 0) ask.len += got;
	ask.reply[ask.len] = 0;
	static Webster entry;
	memset(&entry, 0, sizeof entry);
	int state = MW_FAILED;
	char *status = strrchr(ask.reply, '\n');
	if (exited && !code && status) {
		long http = strtol(status + 1, NULL, 10);
		*status = 0;
		if (http == 200) state = mw_parse(main_ctx, ask.reply, &entry);
		else if (http == 401 || http == 403) state = MW_BADKEY;
		else if (http == 429) state = MW_LIMIT;
	}
	keep(ask.word, state, &entry);
	end();
	app.dirty = true;
}

bool mw_pending(void) { return ask.proc != NULL; }

/* Never waits. */
int mw_ask(const char *word, Webster *out)
{
	memset(out, 0, sizeof *out);
	if (!mw_has_key()) return MW_OFF;
	mw_step();
	for (int i = 0; i < CACHE; i++)
		if (*cache[i].word && !strcmp(cache[i].word, word)) { *out = cache[i].entry; return cache[i].state; }
	if (ask.proc) {
		if (!strcmp(ask.word, word)) return MW_LOADING;
		end(); /* another word is wanted now */
	}
	int state = start(word);
	if (state != MW_LOADING) keep(word, state, out);
	return state;
}

/* Forgets what went wrong, so that asking again tries again. */
void mw_retry(void)
{
	for (int i = 0; i < CACHE; i++)
		if (cache[i].state != MW_FOUND && cache[i].state != MW_NONE) *cache[i].word = 0;
}

void mw_quit(void) { end(); }
