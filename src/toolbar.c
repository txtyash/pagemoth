/* Which buttons the bar holds, and in what order. Only the list lives here:
 * ui.c draws it and lets it be rearranged. */
#include "pagemoth.h"
#include <string.h>

const Tool tools[] = {
	{"open", "Open", "open", ICON_OPEN},
	{"contents", "Contents", "contents", ICON_CONTENTS},
	{"search", "Search", "search", ICON_SEARCH},
	{"back", "Back", "back", ICON_BACK},
	{"more", "All commands", "commands", ICON_MORE},
	{"previous-page", "Previous page", "previous-page", ICON_PREV},
	{"next-page", "Next page", "next-page", ICON_NEXT},
	{"fit", "Fit", "fit-width", ICON_FIT},
	{"theme", "Light or dark", "invert", ICON_THEME},
	{"fullscreen", "Fullscreen", "fullscreen", ICON_FULLSCREEN},
	{"zoom-out", "Zoom out", "zoom-out", ICON_MINUS},
	{"zoom", "Zoom level", "zoom-reset", -1},
	{"zoom-in", "Zoom in", "zoom-in", ICON_PLUS},
	{"thumbnails", "Page pictures", "thumbnails", ICON_PAGES},
	{"present", "Present", "present", ICON_PRESENT},
	{"print", "Print", "print", ICON_PRINT},
	{"rotate", "Rotate", "rotate", ICON_ROTATE},
	{"page", "Page number", "commands", -1}, /* sits at the far end; resting on it shows the pages */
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

/* A list from before there were zones: minus, level and plus side by side are
 * the one zoom button now, and the page number stays at the far end. */
static void modernise(Bar *b)
{
	int out = tool_find("zoom-out"), level = tool_find("zoom"), in = tool_find("zoom-in"), page = tool_find("page");
	int i = bar_index(b, level);
	if (i > 0 && i + 1 < b->n && b->item[i - 1] == out && b->item[i + 1] == in) {
		bar_remove(b, out);
		bar_remove(b, in);
	}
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
		int t = n < sizeof name ? tool_find(name) : -1;
		if (t < 0) all = false;
		else if (bar_index(b, t) < 0) bar_add(b, t, zone, -1);
		p += n;
	}
	if (!zoned && bar) modernise(b);
	return all;
}

bool bar_parse(Bar *b, const char *list) { return parse(b, list, true); }

/* The menu is one list, and has no use for the page number. */
bool menu_parse(Bar *b, const char *list)
{
	bool all = parse(b, list, false);
	bar_remove(b, tool_find("page"));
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
