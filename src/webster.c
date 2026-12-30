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
#include <time.h>

#define API "https://www.dictionaryapi.com/api/v3/references/collegiate/json/"
#define REPLY_MAX (1 << 20)
#define CACHE 16
/* Answers are kept on this machine for a while, so that a word asked before
 * comes at once, also offline, and is not counted against the day's limit. */
#define KEPT_DAYS 30
#define KEPT_MAX 500
#define KEPT_MAGIC "pagemoth-mw1"

static char key[80], key_file[PATH_CAP];
static bool key_loaded;

/* The one request under way. */
static struct { SDL_Process *proc; char word[64]; char *reply; size_t len; double until; } ask;
static struct { char word[64]; int state; Webster entry; } cache[CACHE];
static int next_slot;

/* One answer as it lies in the file. */
typedef struct { char word[64]; long long when; int state; Webster entry; } Kept;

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
	memset(cache, 0, sizeof cache);
}

static void read_key(char *to, size_t cap)
{
	*to = 0;
	FILE *f = fopen(file_of_key(), "r");
	if (!f) return;
	if (!fgets(to, (int)cap, f)) *to = 0;
	to[strcspn(to, "\r\n")] = 0;
	fclose(f);
}

static void drop_old_answers(void);

bool mw_has_key(void)
{
	if (!key_loaded) {
		key_loaded = true;
		read_key(key, sizeof key);
		if (!key_ok(key)) memset(key, 0, sizeof key);
		else drop_old_answers();
	}
	return *key != 0;
}

/* "merriam-webster.cache", beside the key. */
static void file_of_answers(char *to, size_t cap)
{
	SDL_strlcpy(to, file_of_key(), cap);
	size_t n = strlen(to);
	if (n > 4 && !strcmp(to + n - 4, ".key")) to[n - 4] = 0;
	SDL_strlcat(to, ".cache", cap);
}

/* Held while the key or the answers change, also against other windows. */
static int lock_answers(void)
{
	char path[PATH_CAP], lock[PATH_CAP + 8];
	file_of_answers(path, sizeof path);
	SDL_snprintf(lock, sizeof lock, "%s.lock", path);
	return plat_lock(lock);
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
	int fd = lock_answers();
	remove(file_of_key()); /* so that a file made anew is the user's alone */
	memcpy(key, k, sizeof key);
	key_loaded = true;
	int kept = MW_KEY_KEPT;
	if (!*k) {
		/* without a key nothing of theirs is held on to */
		char answers[PATH_CAP];
		file_of_answers(answers, sizeof answers);
		remove(answers);
	} else {
		FILE *f = plat_create(file_of_key(), "w");
		bool ok = f && fprintf(f, "%s\n", k) > 0;
		if (f) ok = !fclose(f) && ok;
		if (!ok) kept = MW_KEY_UNSAVED;
	}
	plat_unlock(fd);
	return kept;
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

/* ---- answers kept from before ---- */

/* The next record that can still be used; a damaged file must not be able to
 * send a reader past the end of anything. */
static bool read_kept(FILE *f, Kept *k, long long now)
{
	while (fread(k, sizeof *k, 1, f) == 1) {
		if (k->state != MW_FOUND && k->state != MW_NONE) continue;
		/* too old, or from a clock that was far ahead */
		if (k->when < now - KEPT_DAYS * 86400LL || k->when > now + 86400) continue;
		Webster *e = &k->entry;
		k->word[sizeof k->word - 1] = e->word[sizeof e->word - 1] = 0;
		e->say[sizeof e->say - 1] = e->origin[sizeof e->origin - 1] = 0;
		e->n = e->n < 0 ? 0 : e->n > COUNT(e->use) ? COUNT(e->use) : e->n;
		for (int i = 0; i < COUNT(e->use); i++) {
			WebsterUse *u = &e->use[i];
			u->part[sizeof u->part - 1] = 0;
			u->n = u->n < 0 ? 0 : u->n > COUNT(u->def) ? COUNT(u->def) : u->n;
			for (int j = 0; j < COUNT(u->def); j++) u->def[j][sizeof u->def[0] - 1] = 0;
		}
		return true;
	}
	return false;
}

static FILE *open_answers(const char *path)
{
	FILE *f = fopen(path, "rb");
	char magic[sizeof KEPT_MAGIC];
	if (f && (fread(magic, sizeof magic, 1, f) != 1 || memcmp(magic, KEPT_MAGIC, sizeof magic))) {
		fclose(f);
		f = NULL;
	}
	return f;
}

/* The answer kept for a word: MW_FOUND or MW_NONE, or MW_OFF if there is none. */
int mw_recall(const char *word, Webster *out, long long now)
{
	char path[PATH_CAP];
	file_of_answers(path, sizeof path);
	FILE *f = open_answers(path);
	if (!f) return MW_OFF;
	static Kept k;
	int state = MW_OFF;
	while (state == MW_OFF && read_kept(f, &k, now))
		if (!strcmp(k.word, word)) { *out = k.entry; state = k.state; }
	fclose(f);
	return state;
}

/* Writes the file anew, with a new answer first if there is one: what is too
 * old, or past the most that is kept, is dropped on the way. Nothing is written
 * once the key is gone, as another window may have removed it. */
static void rewrite(const Kept *first)
{
	char path[PATH_CAP], tmp[PATH_CAP + 8], held[sizeof key];
	file_of_answers(path, sizeof path);
	SDL_snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = lock_answers();
	read_key(held, sizeof held);
	FILE *from = open_answers(path);
	FILE *to = *held && !strcmp(held, key) && (first || from) ? plat_create(tmp, "wb") : NULL;
	if (to) {
		static Kept k;
		long long now = (long long)time(NULL);
		int n = 0;
		bool ok = fwrite(KEPT_MAGIC, sizeof KEPT_MAGIC, 1, to) == 1;
		if (first) { ok = ok && fwrite(first, sizeof *first, 1, to) == 1; n++; }
		while (from && ok && n < KEPT_MAX && read_kept(from, &k, now)) {
			if (first && !strcmp(k.word, first->word)) continue;
			ok = fwrite(&k, sizeof k, 1, to) == 1;
			n++;
		}
		if (from) fclose(from); /* Windows replaces no open file */
		from = NULL;
		ok = !fclose(to) && ok;
		if (!ok || !plat_replace(tmp, path)) remove(tmp);
	}
	if (from) fclose(from);
	memset(held, 0, sizeof held);
	plat_unlock(fd);
}

static void drop_old_answers(void) { rewrite(NULL); }

void mw_remember(const char *word, int state, const Webster *entry, long long when)
{
	if ((state != MW_FOUND && state != MW_NONE) || !mw_has_key()) return;
	static Kept k;
	memset(&k, 0, sizeof k);
	SDL_strlcpy(k.word, word, sizeof k.word);
	k.when = when;
	k.state = state;
	k.entry = *entry;
	rewrite(&k);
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
	mw_remember(ask.word, state, &entry, (long long)time(NULL));
	end();
	app.dirty = true;
}

bool mw_pending(void) { return ask.proc != NULL; }

/* Never waits. */
int mw_ask(const char *word, Webster *out, bool may)
{
	memset(out, 0, sizeof *out);
	if (!mw_has_key()) return MW_OFF;
	mw_step();
	for (int i = 0; i < CACHE; i++)
		if (*cache[i].word && !strcmp(cache[i].word, word)) { *out = cache[i].entry; return cache[i].state; }
	/* asked at every frame while it loads: the file is not read for that */
	if (ask.proc && !strcmp(ask.word, word)) return MW_LOADING;
	int kept = mw_recall(word, out, (long long)time(NULL));
	if (kept != MW_OFF) { keep(word, kept, out); return kept; }
	if (!may) return MW_OFF;
	if (ask.proc) end(); /* another word is wanted now */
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
