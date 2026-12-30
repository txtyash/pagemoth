/* Which components the bar and the menu hold, and in what order. Only the list lives here:
 * ui.c draws it and lets it be rearranged. */
#include "pagemoth.h"
#include <string.h>

const Tool tools[] = {
	{"open", "Open", "open", ICON_OPEN, 2},
	{"contents", "Contents", "contents", ICON_CONTENTS, 2},
	{"search", "Search", "search", ICON_SEARCH, 2},
	{"back", "Back", "back", ICON_BACK, 2},
	{"more", "All commands", "commands", ICON_MORE, 2},
	{"previous-page", "Previous page", "previous-page", ICON_PREV, 2},
	{"next-page", "Next page", "next-page", ICON_NEXT, 2},
	{"fit", "Fit", "fit-width", ICON_FIT, 2},
	{"theme", "Light, dark or automatic", "theme-cycle", ICON_THEME, 2},
	{"fullscreen", "Fullscreen", "fullscreen", ICON_FULLSCREEN, 2},
	{"zoom", "Zoom", "zoom-reset", -1, 4},
	{"thumbnails", "Page pictures", "thumbnails", ICON_PAGES, 2},
	{"present", "Present", "present", ICON_PRESENT, 2},
	{"print", "Print", "print", ICON_PRINT, 2},
	{"rotate", "Rotate", "rotate", ICON_ROTATE, 2},
	{"mute", "Page sounds (book style)", "mute", ICON_SOUND, 2},
	{"colours", "Theme colours", "next-colours", ICON_COLOURS, 10},
	{"move-bar", "Move the bar", "move-bar", ICON_DOCK, 10},
	{"style", "Style", "next-style", ICON_BRUSH, 10},
	{"help", "All keys", "help", ICON_HELP, 5},
	{"tutorial", "Tour", "tutorial", ICON_TOUR, 5},
	{"about", "About pagemoth", "about", ICON_ABOUT, 10},
	{"page", "Page number", "commands", -1, 4}, /* on the bar it sits at the far end */
};
const int ntools = COUNT(tools);

int tool_find(const char *name)
{
	for (int i = 0; i < ntools; i++) if (!strcmp(tools[i].name, name)) return i;
	return -1;
}

int bar_index(const Bar *b, int tool)
{
	for (int i = 0; i < b->n; i++) if (b->item[i] == tool) return i;
	return -1;
}

int bar_place(const Bar *b, int tool)
{
	int i = bar_index(b, tool), n = 0;
	if (i < 0) return -1;
	for (int j = 0; j < i; j++) n += b->zone[j] == b->zone[i];
	return n;
}

void bar_remove(Bar *b, int tool)
{
	int i = bar_index(b, tool);
	if (i < 0) return;
	size_t after = (size_t)(--b->n - i);
	memmove(b->item + i, b->item + i + 1, after * sizeof *b->item);
	memmove(b->zone + i, b->zone + i + 1, after);
}

void bar_add(Bar *b, int tool, int zone, int at)
{
	if (tool < 0 || tool >= ntools || zone < 0 || zone >= ZONES) return;
	bar_remove(b, tool);
	if (b->n >= BAR_MAX) return;
	int i = 0;
	while (i < b->n && b->zone[i] < zone) i++;
	/* the page number is listed last in its pill: an added button goes before it */
	int page = tool_find("page");
	for (int k = 0; i < b->n && b->zone[i] == zone && (at < 0 ? tool == page || b->item[i] != page : k < at); k++) i++;
	size_t after = (size_t)(b->n++ - i);
	memmove(b->item + i + 1, b->item + i, after * sizeof *b->item);
	memmove(b->zone + i + 1, b->zone + i, after);
	b->item[i] = tool;
	b->zone[i] = (unsigned char)zone;
}

/* A list from before there were zones: the page number stays at the far end. */
static void modernise(Bar *b)
{
	int page = tool_find("page");
	if (bar_index(b, page) >= 0) bar_add(b, page, ZONE_END, -1);
}

/* "open|zoom|page": the three zones, names separated by commas. Without a bar
 * in it the list is one from before; "none" is an empty bar. Names that are not
 * known, as from a newer version, are passed over. */
static bool parse(Bar *b, const char *list, bool bar)
{
	bool all = true, zoned = strchr(list, '|') != NULL;
	int zone = ZONE_START;
	b->n = 0;
	if (!strcmp(list, "none")) return true;
	for (const char *p = list; *p;) {
		p += strspn(p, ", \t");
		if (*p == '|') { if (zone < ZONE_END) zone++; p++; continue; }
		size_t n = strcspn(p, ",| \t");
		if (!n) break;
		char name[24] = {0};
		memcpy(name, p, MIN(n, sizeof name - 1));
		/* minus and plus were buttons of their own once: they are the zoom button */
		if (!strcmp(name, "zoom-out") || !strcmp(name, "zoom-in")) SDL_strlcpy(name, "zoom", sizeof name);
		int t = n < sizeof name ? tool_find(name) : -1;
		if (t < 0) all = false;
		else if (bar_index(b, t) < 0) bar_add(b, t, zone, -1);
		p += n;
	}
	if (!zoned && bar) modernise(b);
	return all;
}

bool bar_parse(Bar *b, const char *list) { return parse(b, list, true); }

/* The menu is one list. */
bool menu_parse(Bar *b, const char *list)
{
	bool all = parse(b, list, false);
	for (int i = 0; i < b->n; i++) b->zone[i] = ZONE_START;
	return all;
}

void bar_format(const Bar *b, char *out, size_t cap)
{
	SDL_strlcpy(out, b->n ? "" : "none", cap);
	if (!b->n) return;
	int i = 0;
	for (int zone = 0; zone < ZONES; zone++) {
		if (zone) SDL_strlcat(out, "|", cap);
		for (int first = 1; i < b->n && b->zone[i] == zone; i++, first = 0) {
			if (!first) SDL_strlcat(out, ",", cap);
			SDL_strlcat(out, tools[b->item[i]].name, cap);
		}
	}
}

void bar_upgrade(char *list, size_t cap, bool menu)
{
	Bar b;
	if (menu) {
		static const char *const parts[] = {"colours", "move-bar", "style", "help", "tutorial", "about"};
		menu_parse(&b, list);
		for (int i = 0; i < COUNT(parts); i++)
			if (bar_index(&b, tool_find(parts[i])) < 0) bar_add(&b, tool_find(parts[i]), ZONE_START, -1);
	} else {
		/* the mute button stood by the far end of its own accord */
		bar_parse(&b, list);
		if (bar_index(&b, tool_find("mute")) < 0) bar_add(&b, tool_find("mute"), ZONE_END, -1);
	}
	bar_format(&b, list, cap);
}
