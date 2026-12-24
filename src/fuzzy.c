/* Fuzzy matching in the spirit of fzf: every query character must appear in
 * order; matches at word starts, after separators and in runs score higher. */
#include "pagemoth.h"
#include <string.h>

#define MAX_TERM 48
#define MAX_TEXT 512
enum { S_MATCH = 16, S_CONSEC = 12, S_START = 14, S_BASE = 6, GAP_OPEN = -3, GAP_EXT = -1, GAP_MAX = -8, NEG = -100000 };

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static int bonus(const char *t, int i, int base)
{
	int b = i >= base ? S_BASE : 0;
	if (i == 0 || i == base) return b + S_START;
	char p = t[i - 1], c = t[i];
	if (strchr("/ _-.,()[]", p)) return b + S_START;
	if (p >= 'a' && p <= 'z' && c >= 'A' && c <= 'Z') return b + S_START - 2;
	if ((p < '0' || p > '9') && c >= '0' && c <= '9') return b + S_START - 4;
	return b;
}

static int term(const char *q, int nq, const char *full, int *pos)
{
	static _Thread_local int16_t from[MAX_TERM][MAX_TEXT];
	int len = (int)strlen(full), off = len > MAX_TEXT ? len - MAX_TEXT : 0;
	const char *t = full + off;
	int nt = len - off, base = 0;
	for (int i = 0; i < nt - 1; i++) if (t[i] == '/') base = i + 1;

	bool cased = false; /* smart case */
	for (int i = 0; i < nq; i++) cased |= q[i] >= 'A' && q[i] <= 'Z';
	for (int i = 0, j = 0;; i++) { /* cheap rejection */
		if (j == nq) break;
		if (i == nt) return -1;
		if (cased ? t[i] == q[j] : lower(t[i]) == q[j]) j++;
	}

	/* best[j]: best score with q[k] matched exactly at j */
	int prev[MAX_TEXT], cur[MAX_TEXT];
	for (int k = 0; k < nq; k++) {
		int run = NEG, run_at = -1;   /* best prev[i] for i < j-1, less the gap so far */
		int far = NEG, far_at = -1;   /* the same without a gap cost: long gaps stop at GAP_MAX */
		for (int j = 0; j < nt; j++) {
			if (j >= 2 && k) {
				int open = prev[j - 2] + GAP_OPEN;
				run += GAP_EXT;
				if (open > run) { run = open; run_at = j - 2; }
				if (prev[j - 2] > far) { far = prev[j - 2]; far_at = j - 2; }
				if (far + GAP_MAX > run) { run = far + GAP_MAX; run_at = far_at; }
			}
			cur[j] = NEG;
			if (!(cased ? t[j] == q[k] : lower(t[j]) == q[k])) continue;
			int s = S_MATCH + bonus(t, j, base), best, at = -1;
			if (!k) {
				best = 0;
			} else {
				best = run; at = run_at;
				if (j >= 1 && prev[j - 1] > NEG / 2 && prev[j - 1] + S_CONSEC >= best) { best = prev[j - 1] + S_CONSEC; at = j - 1; }
				if (best < NEG / 2) continue;
			}
			cur[j] = best + s;
			from[k][j] = (int16_t)at;
		}
		memcpy(prev, cur, (size_t)nt * sizeof *cur);
	}
	int best = NEG, at = -1;
	for (int j = 0; j < nt; j++) if (prev[j] > best) { best = prev[j]; at = j; }
	if (best < NEG / 2) return -1;
	if (pos) for (int k = nq - 1; k >= 0; k--) { pos[k] = at + off; at = from[k][at]; }
	return MAX(best, 0);
}

int fuzzy_match(const char *query, const char *text, int *pos, int *npos)
{
	int total = 0, n = 0;
	if (npos) *npos = 0;
	while (*query) {
		while (*query == ' ') query++;
		int len = (int)strcspn(query, " ");
		if (!len) break;
		int use = MIN(len, MAX_TERM), tmp[MAX_TERM];
		int s = term(query, use, text, pos ? tmp : NULL);
		if (s < 0) return -1;
		total += s;
		if (pos) for (int i = 0; i < use && n < FUZZY_MAX_HITS; i++) pos[n++] = tmp[i];
		query += len;
	}
	if (npos) *npos = n;
	size_t len = strlen(text);
	return total * 8 + (len < 200 ? (int)(200 - len) / 8 : 0); /* shorter wins ties */
}
