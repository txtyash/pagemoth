#include "pagemoth.h"
#include <stdlib.h>
#include <string.h>

static void oom(void) { SDL_Log("pagemoth: out of memory"); abort(); }
void *xcalloc(size_t n, size_t size) { void *p = calloc(n ? n : 1, size ? size : 1); if (!p) oom(); return p; }
void *xrealloc(void *p, size_t size) { p = realloc(p, size ? size : 1); if (!p) oom(); return p; }
char *xstrdup(const char *s) { size_t n = strlen(s) + 1; char *p = xrealloc(NULL, n); memcpy(p, s, n); return p; }

char *xstrndup(const char *s, size_t max)
{
	size_t n = 0;
	while (n < max && s[n]) n++;
	while (s[n] && n && ((uint8_t)s[n] & 0xc0) == 0x80) n--;
	char *p = xrealloc(NULL, n + 1);
	memcpy(p, s, n);
	p[n] = 0;
	return p;
}

int utf8_decode(const char *str, uint32_t *cp)
{
	const uint8_t *s = (const uint8_t *)str;
	if (!s[0]) { *cp = 0; return 0; }
	if (s[0] < 0x80) { *cp = s[0]; return 1; }
	int n = s[0] >= 0xf0 && s[0] < 0xf5 ? 4 : s[0] >= 0xe0 ? 3 : s[0] >= 0xc2 ? 2 : 0;
	if (s[0] >= 0xf5) n = 0;
	uint32_t c = n == 4 ? s[0] & 7 : n == 3 ? s[0] & 15 : s[0] & 31;
	for (int i = 1; i < n; i++) {
		if ((s[i] & 0xc0) != 0x80) { n = 0; break; }
		c = c << 6 | (s[i] & 0x3f);
	}
	if (!n || (n == 3 && c < 0x800) || (n == 4 && c < 0x10000) || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) {
		*cp = 0xfffd;
		return 1;
	}
	*cp = c;
	return n;
}

int utf8_encode(uint32_t c, char out[4])
{
	if (c < 0x80) { out[0] = (char)c; return 1; }
	if (c < 0x800) { out[0] = (char)(0xc0 | c >> 6); out[1] = (char)(0x80 | (c & 63)); return 2; }
	if (c < 0x10000) {
		out[0] = (char)(0xe0 | c >> 12); out[1] = (char)(0x80 | (c >> 6 & 63)); out[2] = (char)(0x80 | (c & 63));
		return 3;
	}
	out[0] = (char)(0xf0 | c >> 18); out[1] = (char)(0x80 | (c >> 12 & 63));
	out[2] = (char)(0x80 | (c >> 6 & 63)); out[3] = (char)(0x80 | (c & 63));
	return 4;
}

uint32_t fold_char(uint32_t c)
{
	if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
	if ((c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3a9) || (c >= 0x410 && c <= 0x42f)) return c + 32;
	if (c >= 0x400 && c <= 0x40f) return c + 80;
	if ((c >= 0x100 && c <= 0x137) || (c >= 0x14a && c <= 0x177) || (c >= 0x1e00 && c <= 0x1eff)) return c | 1;
	switch (c) {
	case 0x2018: case 0x2019: case 0x02bc: return '\'';
	case 0x201c: case 0x201d: return '"';
	case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2212: case 0xad: return '-';
	case 0xa0: case 0x2002: case 0x2003: case 0x2009: case 0x202f: return ' ';
	}
	return c;
}

bool parse_color(const char *s, Color *out)
{
	if (*s == '#') s++;
	if (strlen(s) != 6 || strspn(s, "0123456789abcdefABCDEF") != 6) return false;
	*out = (Color)strtoul(s, NULL, 16) << 8 | 0xff;
	return true;
}

void path_tilde(const char *path, char *out, size_t cap)
{
	const char *home = plat_home();
	size_t n = home ? strlen(home) : 0;
	if (n > 1 && !strncmp(path, home, n) && (path[n] == '/' || !path[n])) SDL_snprintf(out, cap, "~%s", path + n);
	else SDL_snprintf(out, cap, "%s", path);
}

void path_expand(const char *path, char *out, size_t cap)
{
	const char *home = plat_home();
	if (path[0] == '~' && (path[1] == '/' || !path[1]) && home) SDL_snprintf(out, cap, "%s%s", home, path + 1);
	else SDL_snprintf(out, cap, "%s", path);
}

const char *path_base(const char *path)
{
	const char *s = strrchr(path, '/');
	return s && s[1] ? s + 1 : path;
}

const char *next_line(const char **s, size_t max, size_t *len)
{
	const char *p = *s;
	p += strspn(p, "\r\n ");
	if (!*p) { *s = p; return NULL; }
	size_t n = strcspn(p, "\r\n");
	if (n > max) {
		for (n = max; n > max / 2 && p[n] != ' ';) n--;
		while (n && (p[n] & 0xc0) == 0x80) n--;
		if (!n) n = max; /* not really text: it must still move on */
	}
	*s = p + n;
	*len = n;
	return p;
}

static bool slash(char c) { return c == '/' || c == '\\'; }

bool path_foreign_share(const char *name, const char *pdf)
{
	if (!slash(name[0]) || !slash(name[1])) return false;
	/* //host/share/ must be where the PDF is */
	int parts = 0;
	for (size_t i = 2; name[i]; i++) {
		if (slash(name[i]) ? !slash(pdf[i]) : name[i] != pdf[i]) return true;
		if (slash(name[i]) && ++parts == 2) return !slash(pdf[0]) || !slash(pdf[1]);
	}
	return true;
}

bool text_worth_keeping(size_t held, int nhits)
{
	/* pages with something to highlight get four times the room */
	return held < (nhits ? (size_t)512 << 20 : (size_t)128 << 20);
}

bool script_safe(const char *path) { return !strpbrk(path, "&|<>^%!\""); }
