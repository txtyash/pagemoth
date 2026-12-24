/* Text selection and the motions of visual mode. */
#include "pagemoth.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

int text_nearest(const PageText *t, float x, float y, float *dist)
{
	int best = -1;
	float bd = FLT_MAX;
	for (int i = 0; i < t->n; i++) {
		Rect r = char_rect(t, i);
		float dx = x < r.x0 ? r.x0 - x : x > r.x1 ? x - r.x1 : 0, dy = y < r.y0 ? r.y0 - y : y > r.y1 ? y - r.y1 : 0;
		float d = dx * dx + dy * dy * 9; /* prefer the same line */
		if (d < bd) { bd = d; best = i; }
	}
	if (dist) *dist = sqrtf(bd);
	return best;
}

static int kind(uint32_t c) /* 0 space, 1 punctuation, 2 word */
{
	if (c == ' ' || c == 0xa0) return 0;
	if (c >= 0x80) return c >= 0x2010 && c <= 0x206f ? 1 : 2;
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ? 2 : 1;
}

static int kind_at(const PageText *t, int i) { return kind(t->ch[i].cp); }

void sel_word(const PageText *t, int i, int *a, int *b)
{
	int k = kind_at(t, i);
	*a = *b = i;
	while (*a > 0 && !t->ch[*a - 1].eol && kind_at(t, *a - 1) == k) --*a;
	while (*b + 1 < t->n && !t->ch[*b].eol && kind_at(t, *b + 1) == k) ++*b;
}

void sel_line(const PageText *t, int i, int *a, int *b)
{
	*a = *b = i;
	while (*a > 0 && !t->ch[*a - 1].eol) --*a;
	while (*b + 1 < t->n && !t->ch[*b].eol) ++*b;
}

int sel_rects(const PageText *t, int a, int b, Rect *out, int cap)
{
	int n = 0;
	bool open = false;
	for (int i = MAX(a, 0); i <= b && i < t->n; i++) {
		Rect r = char_rect(t, i);
		if (!open) {
			if (n == cap) return n;
			out[n++] = r;
			open = true;
		} else {
			Rect *o = &out[n - 1];
			*o = (Rect){MIN(o->x0, r.x0), MIN(o->y0, r.y0), MAX(o->x1, r.x1), MAX(o->y1, r.y1)};
		}
		if (t->ch[i].eol) open = false;
	}
	return n;
}

void sel_range(const Doc *d, TextPos *lo, TextPos *hi)
{
	bool swap = d->sel_a.page > d->sel_b.page || (d->sel_a.page == d->sel_b.page && d->sel_a.ch > d->sel_b.ch);
	*lo = swap ? d->sel_b : d->sel_a;
	*hi = swap ? d->sel_a : d->sel_b;
	if (app.mode != MODE_VISUAL || !app.visual_line) return;
	int a, b;
	const PageText *t = d->pages[lo->page].text;
	if (t && lo->ch < t->n) { sel_line(t, lo->ch, &a, &b); lo->ch = a; }
	t = d->pages[hi->page].text;
	if (t && hi->ch < t->n) { sel_line(t, hi->ch, &a, &b); hi->ch = b; }
}

char *sel_copy(Doc *d)
{
	TextPos lo, hi;
	size_t n = 0, cap = 256;
	char *s = xrealloc(NULL, cap);
	sel_range(d, &lo, &hi);
	for (int p = lo.page; p <= hi.page; p++) {
		const PageText *t = d->pages[p].text;
		if (!t) continue;
		int a = p == lo.page ? lo.ch : 0, b = p == hi.page ? MIN(hi.ch, t->n - 1) : t->n - 1;
		for (int i = a; i <= b; i++) {
			if (n + 8 > cap) s = xrealloc(s, cap *= 2);
			Char c = t->ch[i];
			bool end = i == b && p == hi.page;
			if (c.eol && (c.cp == 0xad || c.cp == 0x2010) && !end) continue; /* soft hyphen: rejoin the word */
			n += (size_t)utf8_encode(c.cp, s + n);
			if (c.eol && !end) { while (n && s[n - 1] == ' ') n--; s[n++] = '\n'; }
			if (c.eob && !end) s[n++] = '\n';
		}
	}
	s[n] = 0;
	return s;
}

/* Steps to the neighbouring page's text. 1 moved, 0 document edge, -1 not loaded. */
static int cross(const Doc *d, TextPos *p, int dir)
{
	for (int q = p->page + dir; q >= 0 && q < d->npages; q += dir) {
		const PageText *t = d->pages[q].text;
		if (!t) return -1;
		if (!t->n) continue;
		*p = (TextPos){q, dir > 0 ? 0 : t->n - 1};
		return 1;
	}
	return 0;
}

static int step(const Doc *d, TextPos *p, int dir)
{
	const PageText *t = d->pages[p->page].text;
	if (p->ch + dir >= 0 && p->ch + dir < t->n) { p->ch += dir; return 1; }
	return cross(d, p, dir);
}

static bool line_edge(const Doc *d, TextPos p) { return d->pages[p.page].text->ch[p.ch].eol; }
static int at(const Doc *d, TextPos p) { return kind_at(d->pages[p.page].text, p.ch); }

static int word_motion(const Doc *d, TextPos *p, char m)
{
	int r = 1;
	if (m == 'w') {
		int k = at(d, *p);
		bool broke = false;
		while (!broke && at(d, *p) == k && k) { broke = line_edge(d, *p); if ((r = step(d, p, 1)) < 1) return r; }
		while (!at(d, *p)) if ((r = step(d, p, 1)) < 1) return r;
	} else {
		int dir = m == 'e' ? 1 : -1;
		if ((r = step(d, p, dir)) < 1) return r;
		while (!at(d, *p)) if ((r = step(d, p, dir)) < 1) return r;
		int k = at(d, *p);
		for (;;) {
			TextPos q = *p;
			if (dir > 0 && line_edge(d, q)) break;
			if (step(d, &q, dir) < 1 || at(d, q) != k || (dir < 0 && line_edge(d, q))) break;
			*p = q;
		}
	}
	return r;
}

static int line_motion(const Doc *d, TextPos *p, int dir)
{
	const PageText *t = d->pages[p->page].text;
	int a, b;
	Rect here = char_rect(t, p->ch);
	float x = (here.x0 + here.x1) / 2, w = d->pages[p->page].w;
	sel_line(t, p->ch, &a, &b);
	TextPos q = {p->page, dir > 0 ? b : a};
	int r = step(d, &q, dir);
	if (r < 1) return r;
	t = d->pages[q.page].text;
	x *= d->pages[q.page].w / w;
	sel_line(t, q.ch, &a, &b);
	float best = FLT_MAX;
	for (int i = a; i <= b; i++) {
		Rect c = char_rect(t, i);
		float dx = fabsf((c.x0 + c.x1) / 2 - x);
		if (dx < best) { best = dx; q.ch = i; }
	}
	*p = q;
	return 1;
}

bool sel_motion(Doc *d, TextPos *p, char m, int count)
{
	int a, b, r = 1;
	const PageText *t = d->pages[p->page].text;
	if (!t || !t->n) return false;
	switch (m) {
	case '0': case '^': sel_line(t, p->ch, &a, &b); p->ch = a; return true;
	case '$': sel_line(t, p->ch, &a, &b); p->ch = b; return true;
	case 'g': p->ch = 0; return true;
	case 'G': p->ch = t->n - 1; return true;
	}
	for (int i = 0; i < count && r > 0; i++) {
		switch (m) {
		case 'h': r = step(d, p, -1); break;
		case 'l': r = step(d, p, 1); break;
		case 'j': r = line_motion(d, p, 1); break;
		case 'k': r = line_motion(d, p, -1); break;
		case 'w': case 'b': case 'e': r = word_motion(d, p, m); break;
		case '}': case '{': {
			int dir = m == '}' ? 1 : -1;
			do r = step(d, p, dir); while (r > 0 && !d->pages[p->page].text->ch[p->ch].eob);
			break;
		}
		default: return true;
		}
	}
	return r >= 0;
}
