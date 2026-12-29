/* The tour: a handful of steps, each done by doing the thing it describes. It
 * only watches which commands run and what the pointer brings up (the names
 * with an @); ui.c draws the card. */
#include "pagemoth.h"
#include <string.h>

const TourStep tour[] = {
	{"Move with j and k", "j goes down and k goes up, as in the editor Vim. h and l go sideways. The arrow keys work too.",
		"scroll-down scroll-up", false, 0, 0, 0},
	{"Half a screen at a time", "d goes down half a screen, u goes back up. Space turns a whole screen.",
		"half-down half-up screen-down screen-up", false, 0, 0, 0},
	{"Jump to the ends", "G (Shift and g) goes to the last page. Press it now.", "last-page", false, 0, 0, 0},
	{"And back to the start", "gg, two presses of g, goes to the first page.", "first-page", false, 0, 0, 0},
	{"Numbers repeat and aim", "Type a number first: 3J goes three pages on, 5gg goes to page 5. Try one.",
		"next-page previous-page first-page last-page scroll-down scroll-up", true, 0, 0, 0},
	{"Search", "Press /, type a word and Enter. Then n finds the next one and N the one before.",
		"next-match previous-match", false, 0, 0, 0},
	{"Zoom and fit", "+ and - zoom. s fits the width, a the whole page, c just the text.",
		"zoom-in zoom-out fit-width fit-page fit-text", false, 0, 0, 0},
	{"See the pages", "T shows every page as a picture, and Enter goes to one. Escape closes them.",
		"thumbnails", false, 0, 0, 0},
	{"Every command by name", "Press : and start typing. Anything the app can do is listed there.", "commands", false, 0, 0, 0},
	/* from here on, the pointer: each says what to do when what it points at is not there */
	{"The menu", "Rest the pointer on the menu button, the three lines on the bar, or tap it: every button, the themes, the styles and where the bar sits.",
		"@menu", false, "menu", "The bar is turned off, and the menu with it. Press : and every command is listed there.", "commands"},
	{"Pages from the page number", "Rest the pointer on the page number: pictures of the pages come up beside it. Move away and they go.",
		"@page", false, "page", "The page number is not on your bar, so there is nothing to rest on. gb puts it back; for now, press T for the page pictures.", "thumbnails"},
	{"Zoom under the pointer", "Rest on the zoom level, or tap it, and minus and plus come out. Clicking the level itself goes back to 100%.",
		"@zoom", false, "zoom", "The zoom button is not on your bar. gb puts it back; for now, zoom with + and -.", "zoom-in zoom-out"},
	{"Select with the mouse", "Drag over some words, or double-click one: copy, highlight and the dictionary appear beside them.",
		"@select", false, 0, 0, 0},
	{"Your own bar", "Press gb, or the pencil in the menu, to choose the buttons of the bar and the menu.", "edit-toolbar", false, 0, 0, 0},
	{"That is the tour", "F1 or g? shows every key. gh brings this tour back.", "", false, 0, 0, 0},
};
const int ntour = COUNT(tour);

bool tour_done_by(int step, const char *command, int count, bool there)
{
	if (step < 0 || step >= ntour || (tour[step].counted && count < 1)) return false;
	const char *list = there || !tour[step].needs ? tour[step].commands : tour[step].instead;
	size_t n = strlen(command);
	for (const char *p = list; (p = strstr(p, command)); p += n)
		if ((p == list || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return true;
	return false;
}
