#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Config cfg = {
	.theme = THEME_AUTO, .default_fit = FIT_WIDTH,
	.keep_images = true, .animations = true, .kinetic = true, .watch = true, .transparency = true,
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

static bool to_float(const char *v, float lo, float hi, float *out)
{
	char *end;
	double f = SDL_strtod(v, &end);
	if (end == v || *end || !(f >= lo && f <= hi)) return false;
	*out = (float)f;
	return true;
}

static bool set(const char *k, char *v)
{
	if (!strcmp(k, "theme")) {
		if (!strcmp(v, "auto")) cfg.theme = THEME_AUTO;
		else if (!strcmp(v, "light")) cfg.theme = THEME_LIGHT;
		else if (!strcmp(v, "dark")) cfg.theme = THEME_DARK;
		else return false;
		return true;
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
	static const char *const known[] = {"theme", "fit", "toolbar", "transparency", "keep_images", "animations", "kinetic", "watch", "scroll_speed",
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
			if (err) complain(line, err, *cmd ? cmd : keys);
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
