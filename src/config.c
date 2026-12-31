#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Config cfg = {
	.theme = THEME_AUTO, .restore = true, .default_fit = FIT_WIDTH, .bar = BAR_BOTTOM,
	.keep_images = true, .dictionary = true, .celebrations = true, .animations = true, .kinetic = true, .watch = true, .transparency = true,
	.scroll_speed = 1, .ui_scale = 1,
	.paper = 0xffffffff, .dark_bg = 0x1a1b1eff, .dark_fg = 0xdcdad5ff, .accent = 0xe2583eff,
};

static void complain(int line, const char *what, const char *detail)
{
	if (cfg.nerrors == COUNT(cfg.errors)) return;
	char buf[256];
	SDL_snprintf(buf, sizeof buf, "config line %d: %s%s%s", line, what, detail ? " " : "", detail ? detail : "");
	cfg.errors[cfg.nerrors++] = xstrdup(buf);
}

static char *trim(char *s)
{
	while (*s == ' ' || *s == '\t') s++;
	size_t n = strlen(s);
	while (n && strchr(" \t\r\n", s[n - 1])) s[--n] = 0;
	return s;
}

static bool to_bool(const char *v, bool *out)
{
	if (!strcmp(v, "yes") || !strcmp(v, "true") || !strcmp(v, "on") || !strcmp(v, "1")) { *out = true; return true; }
	if (!strcmp(v, "no") || !strcmp(v, "false") || !strcmp(v, "off") || !strcmp(v, "0")) { *out = false; return true; }
	return false;
}

/* Only themes that come in both: the light and dark switch picks the side. */
const Look looks[] = {
	{"solarized", false, 0xfdf6e3ff, 0x44565cff, 0xe3dcc5ff, 0xfdf6e3ff, 0xcb4b16ff},
	{"solarized", true, 0x002b36ff, 0xa9b7b7ff, 0x001f27ff, 0x073642ff, 0x2aa198ff},
	{"gruvbox", false, 0xfbf1c7ff, 0x3c3836ff, 0xebdbb2ff, 0xf9f5d7ff, 0xaf3a03ff},
	{"gruvbox", true, 0x282828ff, 0xebdbb2ff, 0x1b1d1eff, 0x3c3836ff, 0xfe8019ff},
	{"kanagawa", false, 0xf2ecbcff, 0x545464ff, 0xd5cea3ff, 0xe7dba0ff, 0x4d699bff},
	{"kanagawa", true, 0x1f1f28ff, 0xdcd7baff, 0x16161dff, 0x2a2a37ff, 0x7e9cd8ff},
	{"rose-pine", false, 0xfaf4edff, 0x575279ff, 0xf2e9e1ff, 0xfffaf3ff, 0xb4637aff},
	{"rose-pine", true, 0x232136ff, 0xe0def4ff, 0x17151fff, 0x2a273fff, 0xea9a97ff},
};
const int nfamilies = 1 + COUNT(looks) / 2;

const Look *theme_look(int t, bool dark)
{
	int family = t / THEME_MODES;
	return family > 0 && family < nfamilies ? &looks[(family - 1) * 2 + dark] : NULL;
}

/* "auto", "light" and "dark" for the plain family; "gruvbox", "gruvbox-light"
 * and "gruvbox-dark" for another. */
const char *theme_name(int t)
{
	static const char *const plain[] = {"auto", "light", "dark"};
	static char named[COUNT(looks) / 2][THEME_MODES][24];
	int family = t / THEME_MODES, mode = t % THEME_MODES;
	if (family <= 0 || family >= nfamilies) return plain[CLAMP(t, 0, THEME_DARK)];
	/* "gruvbox" alone was the dark one before there were sides */
	if (mode == THEME_AUTO && !strcmp(looks[(family - 1) * 2].name, "gruvbox")) return "gruvbox-auto";
	char *out = named[family - 1][mode];
	if (!*out) SDL_snprintf(out, 24, "%s%s%s", looks[(family - 1) * 2].name, mode ? "-" : "", mode ? plain[mode] : "");
	return out;
}

int theme_find(const char *name)
{
	for (int t = 0; t < nfamilies * THEME_MODES; t++) if (!strcmp(name, theme_name(t))) return t;
	/* themes of before, which had one side only: that side, in a near colour */
	if (!strcmp(name, "sepia") || !strcmp(name, "mint")) return THEME_LIGHT;
	if (!strcmp(name, "nord") || !strcmp(name, "black")) return THEME_DARK;
	if (!strcmp(name, "rose")) return theme_find("rose-pine-dark");
	if (!strcmp(name, "gruvbox")) return theme_find("gruvbox-dark");
	return -1;
}

static bool to_float(const char *v, float lo, float hi, float *out)
{
	char *end;
	double f = SDL_strtod(v, &end);
	if (end == v || *end || !(f >= lo && f <= hi)) return false;
	*out = (float)f;
	return true;
}

/* A list that names none of the components that came after it was written for
 * a menu that always had them, and gets them. */
static char *old_list(const char *v)
{
	static const char *const newer[] = {"colours", "move-bar", "style", "help", "tutorial", "about"};
	Bar b;
	menu_parse(&b, v);
	for (int i = 0; i < COUNT(newer); i++) if (bar_index(&b, tool_find(newer[i])) >= 0) return xstrdup(v);
	char list[320];
	SDL_strlcpy(list, v, sizeof list);
	menu_upgrade(list, sizeof list);
	return xstrdup(list);
}

static bool set(const char *k, char *v)
{
	if (!strcmp(k, "theme")) {
		if (theme_find(v) < 0) return false;
		cfg.theme = theme_find(v);
		return true;
	}
	if (!strcmp(k, "bar")) {
		static const char *const names[] = {"bottom", "top", "left", "right"};
		for (int i = 0; i < COUNT(names); i++) if (!strcmp(v, names[i])) { cfg.bar = i; return true; }
		return false;
	}
	if (!strcmp(k, "fit")) {
		if (!strcmp(v, "width")) cfg.default_fit = FIT_WIDTH;
		else if (!strcmp(v, "page")) cfg.default_fit = FIT_PAGE;
		else if (!strcmp(v, "content")) cfg.default_fit = FIT_CONTENT;
		else return false;
		return true;
	}
	if (!strcmp(k, "toolbar")) {
		if (!strcmp(v, "auto")) cfg.toolbar = TOOLBAR_AUTO;
		else if (!strcmp(v, "always")) cfg.toolbar = TOOLBAR_ALWAYS;
		else if (!strcmp(v, "never")) cfg.toolbar = TOOLBAR_NEVER;
		else return false;
		return true;
	}
	if (!strcmp(k, "transparency")) return to_bool(v, &cfg.transparency);
	if (!strcmp(k, "keep_images")) return to_bool(v, &cfg.keep_images);
	if (!strcmp(k, "animations")) return to_bool(v, &cfg.animations);
	if (!strcmp(k, "kinetic")) return to_bool(v, &cfg.kinetic);
	if (!strcmp(k, "watch")) return to_bool(v, &cfg.watch);
	if (!strcmp(k, "titlebar")) return to_bool(v, &cfg.titlebar);
	if (!strcmp(k, "ocr")) return to_bool(v, &cfg.ocr);
	if (!strcmp(k, "dictionary")) return to_bool(v, &cfg.dictionary);
	if (!strcmp(k, "remote-control")) return to_bool(v, &cfg.remote);
	if (!strcmp(k, "record-input")) return to_bool(v, &cfg.record);
	if (!strcmp(k, "restore")) return to_bool(v, &cfg.restore);
	if (!strcmp(k, "celebrations")) return to_bool(v, &cfg.celebrations);
	if (!strcmp(k, "sound")) return true; /* of the book style, which is gone */
	if (!strcmp(k, "style")) {
		if (!strcmp(v, "book")) return true; /* a style that is gone: glass */
		if (style_find(v) < 0) return false;
		cfg.style = style_find(v);
		return true;
	}
	if (!strcmp(k, "buttons")) {
		Bar b;
		if (!bar_parse(&b, v)) return false;
		free(cfg.buttons); cfg.buttons = xstrdup(v);
		return true;
	}
	if (!strcmp(k, "menu")) {
		Bar b;
		if (!menu_parse(&b, v)) return false;
		free(cfg.menu); cfg.menu = old_list(v);
		return true;
	}
	if (!strcmp(k, "print-paper")) { /* a name lp knows: A4, Letter, ... */
		if (strlen(v) > 31 || v[strspn(v, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")]) return false;
		free(cfg.print_paper); cfg.print_paper = *v ? xstrdup(v) : NULL;
		return true;
	}
	if (!strcmp(k, "editor")) { free(cfg.editor); cfg.editor = *v ? xstrdup(v) : NULL; return true; }
	if (!strcmp(k, "scroll_speed")) return to_float(v, .1f, 10, &cfg.scroll_speed);
	if (!strcmp(k, "ui_scale")) return to_float(v, .5f, 4, &cfg.ui_scale);
	if (!strcmp(k, "paper")) return parse_color(v, &cfg.paper);
	if (!strcmp(k, "dark_bg")) return parse_color(v, &cfg.dark_bg);
	if (!strcmp(k, "dark_fg")) return parse_color(v, &cfg.dark_fg);
	if (!strcmp(k, "accent")) return parse_color(v, &cfg.accent);
	if (!strcmp(k, "search_dir")) {
		char p[PATH_CAP];
		char raw[2048];
		SDL_strlcpy(raw, v, sizeof raw);
		plat_slashes(raw);
		path_expand(raw, p, sizeof p);
		VEC_PUSH(cfg.search_dirs, cfg.nsearch, cfg.csearch, xstrdup(p));
		return true;
	}
	return false;
}

void config_load(const char *path)
{
	static const char *const known[] = {"theme", "fit", "toolbar", "bar", "titlebar", "ocr", "dictionary", "remote-control", "record-input", "restore", "celebrations", "sound", "style", "editor", "buttons", "menu", "print-paper", "transparency", "keep_images", "animations", "kinetic", "watch", "scroll_speed",
		"ui_scale", "paper", "dark_bg", "dark_fg", "accent", "search_dir"};
	char def[PATH_CAP], buf[2048];
	if (!path) {
		plat_dir("XDG_CONFIG_HOME", ".config", def, sizeof def);
		SDL_strlcat(def, "/config", sizeof def);
	}
	FILE *f = fopen(path ? path : def, "r");
	if (!f) {
		if (path) complain(0, "cannot read", path);
		return;
	}
	for (int line = 1; fgets(buf, sizeof buf, f); line++) {
		char *s = trim(buf);
		if (!*s || *s == '#') continue;
		if (!strncmp(s, "map ", 4) || !strncmp(s, "unmap ", 6)) {
			bool un = *s == 'u';
			char *keys = trim(s + (un ? 6 : 4)), *cmd = keys + strcspn(keys, " \t");
			if (*cmd) *cmd++ = 0;
			cmd = trim(cmd);
			if (un) { if (!bind_remove(keys)) complain(line, "nothing is mapped to", keys); continue; }
			const char *err = bind_error(keys, cmd);
			/* a key bound to what went with the book style is left unbound, quietly */
			if (err && strcmp(cmd, "mute") && strcmp(cmd, "style-book")) complain(line, err, *cmd ? cmd : keys);
			continue;
		}
		char *eq = strchr(s, '=');
		if (!eq) { complain(line, "expected key = value", NULL); continue; }
		*eq = 0;
		char *k = trim(s), *v = trim(eq + 1);
		if (set(k, v)) continue;
		bool is_known = false;
		for (int i = 0; i < COUNT(known); i++) is_known |= !strcmp(known[i], k);
		complain(line, is_known ? "bad value for" : "unknown setting", k);
	}
	fclose(f);
}
