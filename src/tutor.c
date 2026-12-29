/* The tour: a handful of steps, each done by doing the thing it describes. It
 * only watches which commands run; ui.c draws the card. */
#include "pagemoth.h"
#include <string.h>

const TourStep tour[] = {
	{"Move with j and k", "j goes down and k goes up, as in the editor Vim. h and l go sideways. The arrow keys work too.",
		"scroll-down scroll-up", false},
	{"Half a screen at a time", "d goes down half a screen, u goes back up. Space turns a whole screen.",
		"half-down half-up screen-down screen-up", false},
	{"Jump to the ends", "G (Shift and g) goes to the last page. Press it now.", "last-page", false},
	{"And back to the start", "gg, two presses of g, goes to the first page.", "first-page", false},
	{"Numbers repeat and aim", "Type a number first: 3J goes three pages on, 5gg goes to page 5. Try one.",
		"next-page previous-page first-page last-page scroll-down scroll-up", true},
	{"Search", "Press /, type a word and Enter. Then n finds the next one and N the one before.",
		"next-match previous-match", false},
	{"Zoom and fit", "+ and - zoom. s fits the width, a the whole page, c just the text.",
		"zoom-in zoom-out fit-width fit-page fit-text", false},
	{"See the pages", "T shows every page as a picture. Resting the pointer on the page number does too.",
		"thumbnails", false},
	{"Every command by name", "Press : and start typing. Anything the app can do is listed there.", "commands", false},
	{"Your own bar", "Press gb, or the pencil in the menu, to choose the buttons of the bar and the menu.", "edit-toolbar", false},
	{"That is the tour", "F1 or g? shows every key. gh brings this tour back.", "", false},
};
const int ntour = COUNT(tour);

bool tour_done_by(int step, const char *command, int count)
{
	if (step < 0 || step >= ntour || (tour[step].counted && count < 1)) return false;
	size_t n = strlen(command);
	for (const char *p = tour[step].commands; (p = strstr(p, command)); p += n)
		if ((p == tour[step].commands || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return true;
	return false;
}
