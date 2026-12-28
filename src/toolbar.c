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

void bar_remove(Bar *b, int tool)
{
	int i = bar_index(b, tool);
	if (i < 0) return;
	memmove(b->item + i, b->item + i + 1, (size_t)(--b->n - i) * sizeof *b->item);
}

void bar_add(Bar *b, int tool, int at)
{
	if (tool < 0 || tool >= ntools) return;
	bar_remove(b, tool);
	if (b->n >= BAR_MAX) return;
	at = at < 0 || at > b->n ? b->n : at;
	memmove(b->item + at + 1, b->item + at, (size_t)(b->n++ - at) * sizeof *b->item);
	b->item[at] = tool;
}

/* "open,zoom-in,page"; "none" is an empty bar. Names that are not known, as
 * from a newer version, are passed over. */
bool bar_parse(Bar *b, const char *list)
{
	bool all = true;
	b->n = 0;
	if (!strcmp(list, "none")) return true;
	for (const char *p = list; *p;) {
		p += strspn(p, ", \t");
		size_t n = strcspn(p, ", \t");
		if (!n) break;
		char name[24] = {0};
		memcpy(name, p, MIN(n, sizeof name - 1));
		int t = n < sizeof name ? tool_find(name) : -1;
		if (t < 0) all = false;
		else if (bar_index(b, t) < 0) bar_add(b, t, -1);
		p += n;
	}
	return all;
}

void bar_format(const Bar *b, char *out, size_t cap)
{
	SDL_strlcpy(out, b->n ? "" : "none", cap);
	for (int i = 0; i < b->n; i++) {
		if (i) SDL_strlcat(out, ",", cap);
		SDL_strlcat(out, tools[b->item[i]].name, cap);
	}
}
