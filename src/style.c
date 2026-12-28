/* The looks beside glass. "ukiyo-e" dresses the chrome as a woodblock print;
 * "book" lays the pages on a desk as an open book, whose leaves turn over with
 * the sound of paper, under a lamp by day and the moon by night. */
#include "pagemoth.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TURN .55 /* seconds a leaf takes */

const char *const style_names[STYLES] = {"glass", "ukiyo-e", "book"};

int style_find(const char *name)
{
	for (int i = 0; i < STYLES; i++) if (!strcmp(name, style_names[i])) return i;
	return -1;
}

/* ---- the turn of a leaf ---- */

static struct {
	const Doc *doc; /* only compared */
	double since, from_y, to_y;
	int dir, from_row;
	unsigned old_tex, new_tex; int ow, oh, nw, nh;
	Rect old_box[2], new_box[2]; int old_n, new_n; /* the pages of each spread */
	bool have_old;
} leaf;

static void drop_pictures(void)
{
	if (leaf.old_tex) gfx_tex_free(leaf.old_tex);
	if (leaf.new_tex) gfx_tex_free(leaf.new_tex);
	leaf.old_tex = leaf.new_tex = 0;
	leaf.doc = NULL;
}

bool book_turns(const Doc *d) { return app.style == STYLE_BOOK && !app.present && d && d->placed && d->fit == FIT_PAGE; }

void book_turn(Doc *d, int by)
{
	if (!book_turns(d) || !d->nrows) return;
	int row = d->pages[view_page(d)].row, to = CLAMP(row + by, 0, d->nrows - 1);
	if (to == row) return;
	int from_row = d->at_row;
	double from = d->y = d->ty;
	view_goto_y(d, view_row_top(d, to));
	d->y = d->ty; /* there is no sliding between the pages of a book */
	sound_turn();
	app.dirty = true;
	leaf.doc = NULL;
	if (!cfg.animations) return;
	leaf.doc = d;
	leaf.since = app.now;
	leaf.from_y = from;
	leaf.from_row = from_row;
	leaf.to_y = d->y;
	leaf.dir = by > 0 ? 1 : -1;
	leaf.have_old = false;
}

bool book_fit_untouched(const Doc *d) { return d->dressed && d->fit == FIT_PAGE; }
bool book_spread_untouched(const Doc *d) { return d->dressed && d->spread == d->book_spread; }

/* Two pages across where the window is wide enough for a book to lie open. */
static int spread_for(const Doc *d) { return vw > vh * 1.1 && d->npages > 2 ? 2 : 0; }

void book_refit(Doc *d)
{
	/* a presentation has its own layout, one page at a time */
	if (app.present || !book_spread_untouched(d) || d->spread == spread_for(d)) return;
	d->spread = d->book_spread = spread_for(d);
	view_layout(d, false);
}

/* Into the book and out of it. */
void book_dress(Doc *d, bool on)
{
	if (!d || !d->placed) return;
	if (on && !d->dressed) {
		d->dressed = true;
		d->plain_fit = d->fit; d->plain_spread = d->spread; d->plain_ts = d->ts;
		Pos at = view_pos(d);
		d->spread = d->book_spread = spread_for(d);
		view_layout(d, false);
		view_goto(d, (Pos){at.page, 0}, false);
		view_fit(d, FIT_PAGE);
		view_goto_y(d, view_row_top(d, d->pages[at.page].row));
		d->y = d->ty; d->x = d->tx; d->s = d->ts;
	} else if (!on && d->dressed) {
		bool fit = d->fit == FIT_PAGE, spread = d->spread == d->book_spread;
		d->dressed = false;
		drop_pictures();
		/* each goes back unless the reader has since chosen it */
		if (!fit && !spread) return;
		int page = view_page(d);
		if (spread) { d->spread = d->plain_spread; view_layout(d, false); view_goto(d, (Pos){page, 0}, false); }
		if (fit) {
			view_fit(d, d->plain_fit);
			if (d->plain_fit == FIT_NONE) d->ts = d->s = d->plain_ts;
		} else if (spread) view_fit(d, d->fit);
	}
}

/* ---- the book on the desk ---- */

/* The pages of the row at d->y, left to right. */
static int spread_boxes(const Doc *d, Rect box[2])
{
	int row = d->pages[view_page(d)].row, n = 0;
	for (int i = d->rows[row]; i < d->rows[row + 1] && n < 2; i++) box[n++] = view_page_rect(d, i);
	return n;
}

/* What shows that this is a book: the boards, the leaves stacked beneath, more
 * on the side with more still to read, and the gutter. */
static void binding(const Doc *d, const Rect *box, int n)
{
	float u = dpi;
	Rect all = box[0];
	for (int i = 1; i < n; i++) all = (Rect){MIN(all.x0, box[i].x0), MIN(all.y0, box[i].y0), MAX(all.x1, box[i].x1), MAX(all.y1, box[i].y1)};
	float done = d->npages > 1 ? (float)view_page(d) / (float)(d->npages - 1) : 0;
	int left = (int)(2 + 6 * done), right = (int)(2 + 6 * (1 - done));
	bool two = n == 2;
	Rect board = {all.x0 - (left * 2 + 6) * u, all.y0 - 6 * u, all.x1 + (right * 2 + 6) * u, all.y1 + 14 * u};
	gfx_shadow((Rect){board.x0, board.y0 + 16 * u, board.x1 + 8 * u, board.y1 + 16 * u}, 8 * u, 46 * u, with_alpha(0x000000ff, .55f));
	gfx_rect(board, 7 * u, mix_color(0x5a2320ff, 0x24110fff, app.dark));
	Color paper = mix_color(0xede2c6ff, 0x3b3a40ff, app.dark), edge = mix_color(0xb9a983ff, 0x1c1b20ff, app.dark);
	for (int side = two ? 0 : 1; side < 2; side++)
		for (int k = side ? right : left; k > 0; k--) {
			float dx = (float)k * 2 * u * (side ? 1 : -1), dy = (float)k * 1.1f * u;
			Rect r = {all.x0 + dx, all.y0 + dy, all.x1 + dx, all.y1 + dy};
			if (two) { float mid = (box[0].x1 + box[1].x0) / 2; if (side) r.x0 = mid; else r.x1 = mid; }
			gfx_rect(r, 2 * u, edge);
			gfx_rect((Rect){r.x0 + (side ? 0 : u), r.y0, r.x1 - (side ? u : 0), r.y1 - u}, 2 * u, paper);
		}
}

static void gutter(const Rect *box, int n)
{
	float u = dpi;
	for (int i = 0; i < n; i++) {
		bool on_left = n == 1 || i == 1; /* which edge of this page is at the spine */
		for (int k = 0; k < 14; k++) {
			float w = 2.5f * u, x = on_left ? box[i].x0 + (float)k * w : box[i].x1 - (float)(k + 1) * w;
			float a = .20f * powf(1 - (float)k / 14, 2);
			gfx_rect((Rect){x, box[i].y0, x + w, box[i].y1}, 0, with_alpha(0x000000ff, a));
		}
	}
}

/* The desk, the book and the light on them, as they are at d->y. */
static int still(Doc *d, double now, bool *busy, Rect box[2])
{
	gfx_scene(1, vw, vh);
	int n = 0;
	if (book_turns(d)) {
		n = spread_boxes(d, box);
		binding(d, box, n);
		view_only_row = d->pages[view_page(d)].row;
	}
	view_draw(d, now, busy);
	view_only_row = -1;
	if (n) gutter(box, n);
	gfx_light(vw, vh);
	return n;
}

#define STRIPS 24

/* A leaf hinged at `spine`, `w` wide, turned through `angle`: its front is what
 * was at `front`, its back what will be at `back` on the other side. */
static void draw_leaf(float spine, float w, Rect page, float angle, unsigned front_tex, Rect front, unsigned back_tex, Rect back, bool two)
{
	float x = spine, lift = 0, strip = w / STRIPS, h = page.y1 - page.y0;
	for (int i = 0; i < STRIPS; i++) {
		float s = ((float)i + .5f) / STRIPS;
		/* paper is supple: the outer edge lags the hand that turns it */
		float a = CLAMP(angle - .7f * sinf(angle) * s, 0.f, 3.14159265f), c = cosf(a);
		float next = x + strip * c, rise = lift + sinf(a) * h * .05f / STRIPS;
		float shade = .55f + .45f * fabsf(c) + .1f * (1 - s) * sinf(angle);
		float xy[8] = {x, page.y0 - lift, next, page.y0 - rise, x, page.y1 + lift, next, page.y1 + rise};
		float u0 = (float)i * strip, u1 = (float)(i + 1) * strip;
		if (c >= 0) {
			Rect from = {front.x0 + u0, front.y0, front.x0 + u1, front.y1};
			gfx_piece(front_tex, from, xy, shade, shade);
		} else { /* seen from behind: left and right change places */
			float flipped[8] = {next, page.y0 - rise, x, page.y0 - lift, next, page.y1 + rise, x, page.y1 + lift};
			Rect from = two ? (Rect){back.x1 - u1, back.y0, back.x1 - u0, back.y1} : (Rect){front.x0 + u0, front.y0, front.x0 + u1, front.y1};
			gfx_piece(back_tex, from, flipped, shade, shade);
			if (!two) gfx_rect((Rect){next, page.y0, x, page.y1}, 0, with_alpha(mix_color(0xede2c6ff, 0x3b3a40ff, app.dark), .9f));
		}
		x = next; lift = rise;
	}
	/* what the raised edge casts on the page below */
	gfx_shadow((Rect){MIN(x, x + 6 * dpi), page.y0, MAX(x, x + 6 * dpi), page.y1}, 4 * dpi, 28 * dpi, with_alpha(0x000000ff, .35f * sinf(angle)));
}

bool book_turning(void) { return leaf.doc && app.now - leaf.since < TURN; }

void book_draw(Doc *d, double now, bool *busy)
{
	Rect box[2];
	bool turning = leaf.doc == d && now - leaf.since < TURN && book_turns(d) && fabs(d->y - leaf.to_y) < 1;
	if (!turning) {
		drop_pictures();
		if (book_turns(d)) { d->y = d->ty; d->x = d->tx; }
		still(d, now, busy, box);
		return;
	}
	*busy = true;
	if (!leaf.have_old) { /* once: the spread being left, as a picture */
		double y = d->y, ty = d->ty;
		int row = d->at_row;
		d->y = d->ty = leaf.from_y;
		d->at_row = leaf.from_row;
		leaf.old_n = still(d, now, busy, leaf.old_box);
		gfx_snapshot(&leaf.old_tex, &leaf.ow, &leaf.oh);
		d->y = y; d->ty = ty; d->at_row = row;
		leaf.have_old = true;
	}
	leaf.new_n = still(d, now, busy, leaf.new_box);
	gfx_snapshot(&leaf.new_tex, &leaf.nw, &leaf.nh);
	if (leaf.nw != leaf.ow || leaf.nh != leaf.oh || !leaf.old_n || !leaf.new_n) { leaf.doc = NULL; return; }

	float t = (float)((now - leaf.since) / TURN);
	t = t * t * (3 - 2 * t);
	/* turning back is turning forward, played from the end */
	bool back = leaf.dir < 0;
	unsigned a_tex = back ? leaf.new_tex : leaf.old_tex, b_tex = back ? leaf.old_tex : leaf.new_tex;
	const Rect *a = back ? leaf.new_box : leaf.old_box, *b = back ? leaf.old_box : leaf.new_box;
	int an = back ? leaf.new_n : leaf.old_n, bn = back ? leaf.old_n : leaf.new_n;
	Rect screen = {0, 0, (float)vw, (float)vh};
	float whole[8] = {0, 0, (float)vw, 0, 0, (float)vh, (float)vw, (float)vh};
	gfx_piece(b_tex, screen, whole, 1, 1);
	bool two = an == 2 && bn >= 1;
	if (an == 2) { /* the left page stays until the leaf comes down on it */
		float xy[8] = {a[0].x0, a[0].y0, a[0].x1, a[0].y0, a[0].x0, a[0].y1, a[0].x1, a[0].y1};
		gfx_piece(a_tex, a[0], xy, 1, 1);
	}
	Rect front = a[an - 1], behind = b[0];
	float spine = an == 2 ? (a[0].x1 + a[1].x0) / 2 : front.x0;
	draw_leaf(spine, front.x1 - front.x0, front, (back ? 1 - t : t) * 3.14159265f, a_tex, front, b_tex, behind, two && bn == 2);
}

/* ---- the sound of a page ---- */

#define RATE 44100
static SDL_AudioStream *audio;
static double heard; /* when the device can be let go */
static float rustle[RATE * 2 / 5];

/* Paper is a burst of filtered noise: a soft lift, the slide, the settle. */
static void make_rustle(void)
{
	uint32_t seed = 2463534242u;
	float low = 0, lower = 0;
	for (int i = 0; i < COUNT(rustle); i++) {
		seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
		float white = (float)(seed >> 8) / (float)(1 << 23) - 1;
		low += (white - low) * .45f;
		lower += (low - lower) * .08f;
		float t = (float)i / COUNT(rustle);
		float slide = powf(sinf(3.14159265f * MIN(t / .8f, 1.f)), 2);
		float settle = t > .72f ? expf(-(t - .72f) * 26) : 0;
		float crackle = .7f + .3f * sinf(t * 190) * sinf(t * 47);
		rustle[i] = (low - lower) * (slide * .35f * crackle + settle * .5f);
	}
}

static const SDL_AudioSpec spec = {SDL_AUDIO_F32, 1, RATE};
static SDL_Thread *opener; /* opening a device can take a while: not on the way to a turn */
static SDL_AudioStream *opened;

static void play(SDL_AudioStream *to)
{
	SDL_ClearAudioStream(to);
	SDL_PutAudioStreamData(to, rustle, sizeof rustle);
}

static int open_and_play(void *unused)
{
	(void)unused;
	opened = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
	if (opened) { play(opened); SDL_ResumeAudioStreamDevice(opened); }
	return 0;
}

static void joined(void)
{
	SDL_WaitThread(opener, NULL);
	opener = NULL;
	audio = opened;
}

void sound_turn(void)
{
	if (!cfg.sound || script_active()) return;
	heard = app.now + 1.5;
	if (audio) { play(audio); return; }
	if (opener || !SDL_InitSubSystem(SDL_INIT_AUDIO)) return;
	if (!rustle[COUNT(rustle) / 2]) make_rustle();
	opener = SDL_CreateThread(open_and_play, "sound", NULL);
}

double sound_until(void) { return opener ? app.now + .05 : audio ? heard : 0; }

/* An open device keeps a thread awake mixing silence. */
void sound_step(void)
{
	if (opener) {
		if (SDL_GetThreadState(opener) != SDL_THREAD_COMPLETE) return;
		joined();
		heard = app.now + 1.5;
	}
	if (audio && (app.now >= heard || !cfg.sound || app.style != STYLE_BOOK)) book_quit();
}

void book_quit(void)
{
	if (opener) joined();
	if (audio) SDL_DestroyAudioStream(audio);
	audio = NULL;
}
