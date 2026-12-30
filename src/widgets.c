/* The pieces every part of the interface is built from: one glass material,
 * a handful of line icons, and buttons. Buttons are immediate-mode: drawing one
 * also records where it is, and clicks are matched against the last frame. */
#include "pagemoth.h"
#include <math.h>
#include <string.h>

#define MAX_HOT 384

typedef struct { Rect r; Action fn; int arg; char name[32]; } Hot;
static Hot hot[MAX_HOT], pressed;
static int nhot, first_hot; /* hot[first_hot..] are reachable: a sheet hides what is under it */
static bool is_pressed;

void w_begin(void) { nhot = first_hot = 0; }
void w_layer(void) { first_hot = nhot; }

static void add(Rect r, Action fn, int arg, const char *name)
{
	if (nhot == MAX_HOT) return;
	Hot *h = &hot[nhot++];
	*h = (Hot){.r = r, .fn = fn, .arg = arg};
	SDL_strlcpy(h->name, name, sizeof h->name);
}

void w_block(Rect r) { add(r, NULL, 0, ""); }

static const Hot *at(float x, float y)
{
	for (int i = nhot - 1; i >= first_hot; i--) if (rect_has(hot[i].r, x, y)) return &hot[i];
	return NULL;
}

int w_hover(float x, float y)
{
	const Hot *h = at(x, y);
	return !h ? -1 : h->fn ? (int)(h - hot) + 1 : 0;
}

bool w_press(float x, float y)
{
	const Hot *h = at(x, y);
	if (!h) return false;
	pressed = *h;
	is_pressed = true;
	app.dirty = true;
	return true;
}

bool w_release(float x, float y)
{
	if (!is_pressed) return false;
	is_pressed = false;
	app.dirty = true;
	const Hot *h = at(x, y);
	if (h && h->fn && h->fn == pressed.fn && h->arg == pressed.arg) h->fn(h->arg);
	return true;
}

bool w_top(float x, float y, Rect *out)
{
	const Hot *h = at(x, y);
	if (h) *out = h->r;
	return h != NULL;
}

bool w_find(const char *name, Rect *out)
{
	for (int i = nhot - 1; i >= first_hot; i--)
		if (hot[i].fn && !strcmp(hot[i].name, name)) { *out = hot[i].r; return true; }
	return false;
}

void w_glass(Rect r, float radius, float a, int kind)
{
	float u = dpi;
	bool dark = app.dark > .5f;
	if (a <= 0) return;
	if (app.style == STYLE_UKIYOE) { /* a slip of paper, squarer, with its ink rules */
		radius = MIN(radius, 7 * u);
		gfx_shadow((Rect){r.x0 + 3 * u, r.y0 + 4 * u, r.x1 + 3 * u, r.y1 + 4 * u}, radius, 6 * u, with_alpha(0x000000ff, (dark ? .5f : .25f) * a));
		gfx_washi(r, radius, kind == GLASS_ACCENT ? theme.accent : theme.panel, a);
		return;
	}
	gfx_shadow((Rect){r.x0, r.y0 + 5 * u, r.x1, r.y1 + 5 * u}, radius, (kind == GLASS_SHEET ? 30 : 16) * u,
		with_alpha(0x000000ff, (dark ? .42f : .18f) * a));
	Color tint = kind == GLASS_ACCENT ? with_alpha(theme.accent, .82f)
		: with_alpha(theme.panel, kind == GLASS_SHEET ? (dark ? .72f : .68f) : (dark ? .44f : .32f));
	if (!cfg.transparency) tint = kind == GLASS_ACCENT ? theme.accent : theme.panel;
	gfx_glass(r, radius, tint, a);
}

/* Icons are line drawings on a 24 by 24 grid. Each run of points is a stroke;
 * -1 lifts the pen and -2 ends the icon. */
static const float icons[ICON_COUNT][40] = {
	[ICON_OPEN] = {3, 7, 3, 18, 21, 18, 21, 9, 12, 9, 10, 6, 4, 6, 3, 7, -2},
	[ICON_CONTENTS] = {9, 7, 20, 7, -1, 9, 12, 20, 12, -1, 9, 17, 20, 17, -1, 4, 7, 5, 7, -1, 4, 12, 5, 12, -1, 4, 17, 5, 17, -2},
	[ICON_BACK] = {10, 7, 5, 12, 10, 17, -1, 5, 12, 19, 12, -2},
	[ICON_PREV] = {15, 5, 8, 12, 15, 19, -2},
	[ICON_NEXT] = {9, 5, 16, 12, 9, 19, -2},
	[ICON_UP] = {5, 15, 12, 8, 19, 15, -2},
	[ICON_DOWN] = {5, 9, 12, 16, 19, 9, -2},
	[ICON_MINUS] = {5, 12, 19, 12, -2},
	[ICON_PLUS] = {5, 12, 19, 12, -1, 12, 5, 12, 19, -2},
	[ICON_FIT] = {3, 5, 3, 19, -1, 21, 5, 21, 19, -1, 7, 12, 17, 12, -1, 10, 9, 7, 12, 10, 15, -1, 14, 9, 17, 12, 14, 15, -2},
	[ICON_SEARCH] = {15.5f, 10, 14.5f, 13, 12.5f, 15, 10, 15.8f, 7.5f, 15, 5.5f, 13, 4.5f, 10, 5.5f, 7, 7.5f, 5, 10, 4.2f, 12.5f, 5, 14.5f, 7, 15.5f, 10, -1, 14.5f, 14.5f, 20, 20, -2},
	[ICON_THEME] = {12, 4, 16, 5, 19, 8, 20, 12, 19, 16, 16, 19, 12, 20, 8, 19, 5, 16, 4, 12, 5, 8, 8, 5, 12, 4, 12, 20, -1, 15, 6, 15, 18, -1, 18, 8, 18, 16, -2},
	[ICON_FULLSCREEN] = {4, 9, 4, 4, 9, 4, -1, 15, 4, 20, 4, 20, 9, -1, 20, 15, 20, 20, 15, 20, -1, 9, 20, 4, 20, 4, 15, -2},
	[ICON_MORE] = {5, 12, 5.1f, 12, -1, 12, 12, 12.1f, 12, -1, 19, 12, 19.1f, 12, -2},
	[ICON_CLOSE] = {6, 6, 18, 18, -1, 18, 6, 6, 18, -2},
	[ICON_MENU] = {4, 7, 20, 7, -1, 4, 12, 20, 12, -1, 4, 17, 20, 17, -2},
	[ICON_MAXIMIZE] = {6, 6, 18, 6, 18, 18, 6, 18, 6, 6, -2},
	[ICON_PENCIL] = {4, 20, 5, 15, 16, 4, 20, 8, 9, 19, 4, 20, -1, 14, 6, 18, 10, -2},
	[ICON_PAGES] = {4, 4, 10, 4, 10, 11, 4, 11, 4, 4, -1, 14, 4, 20, 4, 20, 11, 14, 11, 14, 4, -1, 4, 14, 10, 14, 10, 20, 4, 20, 4, 14, -2},
	[ICON_PRESENT] = {3, 5, 21, 5, 21, 16, 3, 16, 3, 5, -1, 12, 16, 12, 20, -1, 8, 20, 16, 20, -2},
	[ICON_PRINT] = {7, 8, 7, 3, 17, 3, 17, 8, -1, 7, 17, 4, 17, 4, 9, 20, 9, 20, 17, 17, 17, -1, 7, 14, 17, 14, 17, 21, 7, 21, 7, 14, -2},
	[ICON_SOUND] = {4, 9, 8, 9, 13, 5, 13, 19, 8, 15, 4, 15, 4, 9, -1, 16, 9, 17.5f, 12, 16, 15, -1, 18.5f, 6.5f, 21, 12, 18.5f, 17.5f, -2},
	[ICON_MUTE] = {4, 9, 8, 9, 13, 5, 13, 19, 8, 15, 4, 15, 4, 9, -1, 16, 9, 21, 15, -1, 21, 9, 16, 15, -2},
	[ICON_SUN] = {12, 8, 15, 9, 16, 12, 15, 15, 12, 16, 9, 15, 8, 12, 9, 9, 12, 8, -1, 12, 3, 12, 5, -1, 12, 19, 12, 21, -1, 3, 12, 5, 12, -1, 19, 12, 21, 12, -2},
	[ICON_MOON] = {14, 4, 9, 5, 5, 9, 4, 13, 7, 18, 12, 20, 17, 19, 20, 15, 15, 15, 11, 12, 11, 8, 14, 4, -2},
	[ICON_COLOURS] = {12, 4, 19, 8, 20, 13, 17, 16, 13, 15, 12, 17, 13, 20, 8, 19, 4, 14, 5, 8, 12, 4, -1, 8, 11, 8.1f, 11, -1, 12, 8, 12.1f, 8, -1, 16, 11, 16.1f, 11, -2},
	[ICON_DOCK] = {4, 5, 20, 5, 20, 19, 4, 19, 4, 5, -1, 4, 15, 20, 15, -2},
	[ICON_BRUSH] = {20, 4, 11, 13, -1, 9, 14, 11, 16, 9, 19, 4, 20, 6, 17, 7, 15, 9, 14, -2},
	[ICON_HELP] = {8, 9, 10, 6, 14, 6, 16, 9, 12, 13, 12, 15, -1, 12, 19, 12.1f, 19, -2},
	[ICON_TOUR] = {6, 21, 6, 4, 18, 4, 15, 8, 18, 12, 6, 12, -2},
	[ICON_ABOUT] = {12, 11, 12, 18, -1, 12, 6, 12.1f, 6, -2},
	[ICON_ROTATE] = {19, 8, 16, 5, 12, 4, 8, 5, 5, 8, 4, 12, 5, 16, 8, 19, 12, 20, 16, 19, 19, 16, -1, 19, 3, 19, 8, 14, 8, -2},
};

void w_icon(int icon, float cx, float cy, float size, Color c) { w_icon_turned(icon, cx, cy, size, 0, c); }

void w_icon_turned(int icon, float cx, float cy, float size, float angle, Color c)
{
	const float sn = sinf(angle), cs = cosf(angle);
	const float *p = icons[icon], k = size / 24, width = (icon == ICON_MORE ? 3 : 1.8f) * k;
	for (int i = 0; p[i] != -2;) {
		if (p[i] == -1) { i++; continue; }
		if (p[i + 2] >= 0) {
			float ax = (p[i] - 12) * k, ay = (p[i + 1] - 12) * k, bx = (p[i + 2] - 12) * k, by = (p[i + 3] - 12) * k;
			gfx_line(cx + ax * cs - ay * sn, cy + ax * sn + ay * cs, cx + bx * cs - by * sn, cy + bx * sn + by * cs, width, c);
		}
		i += 2;
	}
}

void w_area(const char *name, Rect r, Action fn, int arg) { add(r, fn, arg, name); }

void w_button(const char *name, Rect r, int icon, const char *label, bool on, float a, Action fn, int arg)
{
	float u = dpi, radius = (r.y1 - r.y0) / 2;
	if (a <= 0) return;
	bool over = app.mouse_in && rect_has(r, app.mouse_x, app.mouse_y);
	bool down = is_pressed && pressed.fn == fn && pressed.arg == arg && over;
	float fill = down ? .20f : on ? .14f : over ? .09f : 0;
	if (fill > 0) gfx_rect(r, radius, with_alpha(theme.text, fill * a));
	/* pressed glass lights up from under the finger, and what is on has a rim */
	if (app.style == STYLE_GLASS && down) gfx_shadow(rect_grow(r, -radius * .45f), radius * .55f, radius * .9f, with_alpha(0xffffffff, (app.dark > .5f ? .16f : .75f) * a));
	if (app.style == STYLE_GLASS && on) gfx_border(r, radius, u, with_alpha(0xffffffff, (app.dark > .5f ? .16f : .8f) * a));
	if (icon >= 0 && !label) {
		w_icon(icon, (r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2, 20 * u, with_alpha(theme.text, a));
	} else if (label) {
		float size = 13 * u, w = gfx_text_width(FONT_BOLD, size, label) + (icon >= 0 ? 24 * u : 0);
		float x = floorf((r.x0 + r.x1 - w) / 2), y = floorf((r.y0 + r.y1) / 2 + size * .36f);
		if (icon >= 0) { w_icon(icon, x + 8 * u, (r.y0 + r.y1) / 2, 17 * u, with_alpha(theme.text, a)); x += 24 * u; }
		gfx_text(FONT_BOLD, size, x, y, with_alpha(theme.text, a), label);
	}
	if (a > .5f) add(r, fn, arg, name);
}
