/* The end of a book that was read, not leafed through: one of a few small
 * celebrations. A page counts as read when it stayed for a few seconds, in
 * order; how far that got is kept in the history. Nothing runs on a timer:
 * pages are looked at when the view moves. */
#include "pagemoth.h"
#include <math.h>

#define READ_SECONDS 4.0 /* less is leafing through */
#define LASTS 5.0

static struct { double until, start; int kind; uint32_t seed; } party;

bool cheer_on(void) { return party.until > app.now; }
void cheer_stop(void) { if (party.until) app.dirty = true; party.until = 0; }

void cheer_start(void)
{
	static int last = -1;
	int kind = (int)SDL_rand(CHEERS);
	if (kind == last) kind = (kind + 1) % CHEERS; /* not the same one twice running */
	last = party.kind = kind;
	party.seed = SDL_rand_bits();
	party.start = app.now;
	party.until = cfg.animations ? app.now + LASTS : 0;
	app.dirty = true;
}

/* Called as the view moves: `page` is the one being looked at, `end` whether the
 * last page's foot, or the page itself, has come into view. */
bool cheer_page(Reading *r, int page, int last, int npages, bool end, double now)
{
	if (page != r->page) {
		if (now - r->since >= READ_SECONDS && r->page >= 0 && r->page <= r->read + 1)
			r->read = MAX(r->read, r->last + 1);
		if (page == 0 && r->read >= npages) r->read = 0; /* starting over */
		r->page = page;
		r->since = now;
	}
	r->last = last;
	if (!end || npages < 3 || r->read >= npages || r->read < npages - 2) return false;
	r->read = npages;
	return true;
}

/* A number from 0 to 1 that is the same every frame for this piece. */
static float any(int piece, int which)
{
	uint32_t h = party.seed ^ (uint32_t)piece * 2654435761u ^ (uint32_t)which * 40503u;
	h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
	return (float)(h % 10000) / 10000;
}

static const Color bright[] = {0xe8615aff, 0xf2b134ff, 0x4caf72ff, 0x4a7dffff, 0xa06be0ff, 0x2fc4c4ff};

static void confetti(float t, float a)
{
	float u = dpi;
	for (int i = 0; i < 160; i++) {
		float x = any(i, 0) * vw + sinf(t * 2 + any(i, 1) * 6.28f) * 30 * u;
		float y = -any(i, 2) * vh * .8f + t * (170 + 190 * any(i, 3)) * u - 20 * u;
		float turn = t * (3 + 6 * any(i, 4)) + any(i, 5) * 6.28f, len = (5 + 5 * any(i, 6)) * u;
		gfx_line(x - cosf(turn) * len, y - sinf(turn) * len * .5f, x + cosf(turn) * len, y + sinf(turn) * len * .5f,
			(3 + 3 * fabsf(sinf(turn * 1.7f))) * u, with_alpha(bright[i % COUNT(bright)], a));
	}
}

static void fireworks(float t, float a)
{
	float u = dpi;
	for (int b = 0; b < 7; b++) {
		float age = t - (float)b * .55f;
		if (age < 0 || age > 1.6f) continue;
		float cx = (.15f + .7f * any(b, 0)) * vw, cy = (.15f + .4f * any(b, 1)) * vh;
		float grow = (1 - expf(-3 * age)) * (90 + 80 * any(b, 2)) * u, fade = a * (1 - age / 1.6f);
		Color c = bright[(int)(any(b, 3) * COUNT(bright)) % COUNT(bright)];
		for (int i = 0; i < 36; i++) {
			float at = (float)i / 36 * 6.2831853f, far = grow * (.7f + .3f * any(b * 64 + i, 4)), fall = age * age * 30 * u;
			gfx_line(cx + cosf(at) * far * .82f, cy + sinf(at) * far * .82f + fall * .7f, cx + cosf(at) * far, cy + sinf(at) * far + fall,
				2.5f * u, with_alpha(c, fade));
		}
	}
}

static void balloons(float t, float a)
{
	float u = dpi;
	for (int i = 0; i < 18; i++) {
		float r = (16 + 14 * any(i, 0)) * u;
		float x = (.05f + .9f * any(i, 1)) * vw + sinf(t * 1.4f + any(i, 2) * 6.28f) * 14 * u;
		float y = vh + r + any(i, 3) * vh * .5f - t * (190 + 90 * any(i, 4)) * u;
		Color c = bright[i % COUNT(bright)];
		gfx_line(x, y + r * 1.15f, x + sinf(t * 2 + (float)i) * 6 * u, y + r * 3, u, with_alpha(theme.dim, a * .7f));
		gfx_shadow((Rect){x - r, y - r * 1.15f, x + r, y + r * 1.15f}, r, 10 * u, with_alpha(0x000000ff, .18f * a));
		gfx_rect((Rect){x - r, y - r * 1.15f, x + r, y + r * 1.15f}, r, with_alpha(c, a * .92f));
		gfx_rect((Rect){x - r * .5f, y - r * .75f, x - r * .15f, y - r * .25f}, r * .18f, with_alpha(0xffffffff, a * .5f));
	}
}

/* Our own: a flight of moths, drawn as the logo is. */
static void moths(float t, float a)
{
	float u = dpi;
	for (int i = 0; i < 24; i++) {
		float speed = .18f + .14f * any(i, 0), p = t * speed + any(i, 1) * .35f - .1f;
		float x = (i % 2 ? p : 1 - p) * (vw + 120 * u) - 60 * u + sinf(t * 3 + any(i, 2) * 6.28f) * 24 * u;
		float y = (.1f + .8f * any(i, 3)) * vh - p * vh * .25f + sinf(t * 4.3f + (float)i) * 18 * u;
		float size = (20 + 22 * any(i, 4)) * u * (.82f + .18f * fabsf(sinf(t * 11 + (float)i))); /* wings beating */
		gfx_logo(x, y, size, a * .95f);
	}
}

static void petals(float t, float a)
{
	float u = dpi;
	static const Color pink[] = {0xf6b7c8ff, 0xee93aeff, 0xfbd3ddff, 0xe57f9cff};
	for (int i = 0; i < 90; i++) {
		float x = any(i, 0) * vw * 1.3f - t * 45 * u + sinf(t * 1.7f + any(i, 1) * 6.28f) * 28 * u;
		float y = -any(i, 2) * vh * .9f + t * (90 + 100 * any(i, 3)) * u;
		float turn = t * (1 + 2 * any(i, 4)) + any(i, 5) * 6.28f, len = (4 + 4 * any(i, 6)) * u;
		gfx_line(x, y, x + cosf(turn) * len, y + sinf(turn) * len, (5 + 3 * any(i, 7)) * u, with_alpha(pink[i % COUNT(pink)], a * .9f));
	}
}

void cheer_draw(double now, bool *busy)
{
	if (party.until <= now) return;
	float t = (float)(now - party.start), a = (float)CLAMP((party.until - now) / .8, 0, 1);
	static void (*const kinds[CHEERS])(float, float) = {confetti, fireworks, balloons, moths, petals};
	kinds[party.kind](t, a);
	*busy = true;
}
