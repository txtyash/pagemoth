/* record-input = yes: what the reader does is written down as it happens, as a
 * script that --script plays again, so that a crash can be shown to someone who
 * did not see it (scripts/replay.sh). It stays on this machine. Each line is
 * written before the program acts on it. Passwords and keys are not written. */
#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KEPT 5                      /* this run's file and four before it */
#define MOST (50L * 1024 * 1024)

static FILE *log_file;
static double t0;

static void line(const char *what)
{
	if (!log_file) return;
	fprintf(log_file, "at %.3f %s\n", app.now - t0, what);
	fflush(log_file); /* a crash keeps what led to it */
	if (ftell(log_file) > MOST) {
		fputs("# too long: no more is recorded\n", log_file);
		rec_stop();
	}
}

/* A macro, so that the compiler checks each format where it is written. */
#define put(...) do { \
	char what_[PATH_CAP + 64]; \
	SDL_snprintf(what_, sizeof what_, __VA_ARGS__); \
	line(what_); \
} while (0)

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* The names begin with the time, so the first are the oldest. */
static void forget_old(const char *dir)
{
	int n = 0;
	char **found = SDL_GlobDirectory(dir, "replay-*.script", 0, &n);
	if (!found) return;
	qsort(found, (size_t)n, sizeof *found, by_name);
	for (int i = 0; i + KEPT <= n; i++) {
		char path[PATH_CAP * 2];
		SDL_snprintf(path, sizeof path, "%s/%s", dir, found[i]);
		SDL_RemovePath(path);
	}
	SDL_free(found);
}

/* Once the window is there and the settings in force are known. */
void rec_start(void)
{
	char dir[PATH_CAP], path[PATH_CAP + 64], list[320];
	plat_dir("XDG_STATE_HOME", ".local/state", dir, sizeof dir);
	plat_mkdirs(dir);
	SDL_strlcat(dir, "/", sizeof dir);
	plat_mkdirs(dir);
	dir[strlen(dir) - 1] = 0;
	forget_old(dir);
	SDL_Time now = 0;
	SDL_DateTime d = {0};
	SDL_GetCurrentTime(&now);
	SDL_TimeToDateTime(now, &d, true);
	SDL_snprintf(path, sizeof path, "%s/replay-%04d%02d%02d-%02d%02d%02d-%03d.script", dir,
		d.year, d.month, d.day, d.hour, d.minute, d.second, d.nanosecond / 1000000);
	log_file = plat_create(path, "w");
	if (!log_file) return;
	t0 = app.now;
	fprintf(log_file, "# pagemoth %s, %s, %s. Play it again with scripts/replay.sh.\n", APP_VERSION, SDL_GetPlatform(), SDL_GetCurrentVideoDriver());
	int w = 0, h = 0;
	SDL_GetWindowSize(app.win, &w, &h);
	put("resize %d %d", w, h);
	put("setup theme %s", theme_name(app.theme));
	put("setup style %s", style_names[app.style]);
	put("setup bar %d", app.bar);
	put("setup sound %d", cfg.sound);
	bar_format(&app.buttons, list, sizeof list);
	put("setup buttons %s", list);
	bar_format(&app.menu_buttons, list, sizeof list);
	put("setup menu %s", list);
	for (int i = 0; i < app.ndocs; i++) rec_open(app.docs[i]->path);
	if (app.ndocs > 1) put("setup tab %d", app.cur); /* the one shown */
}

void rec_stop(void)
{
	FILE *f = log_file;
	log_file = NULL;
	if (f) fclose(f);
}

void rec_open(const char *path)
{
	if (!log_file || strpbrk(path, "\r\n")) return;
	/* where it was left last time, which is where it opens */
	const HistEntry *h = hist_find(path);
	if (h) put("place %d %.5f %.3f %.5f %d %d %d", h->page, h->yfrac, h->x, h->zoom, h->fit, h->rot, h->spread);
	put("open %s", path);
}

/* Of what is typed where a password or a key goes, only the length is kept. */
static bool telling(SDL_Keycode key)
{
	return ui_secret_field() && key != SDLK_RETURN && key != SDLK_KP_ENTER && key != SDLK_ESCAPE && key != SDLK_BACKSPACE;
}

void rec_event(const SDL_Event *e)
{
	if (!log_file) return;
	/* places are kept as fractions of the window, to fit another screen */
	double kx = app.density / MAX(vw, 1), ky = app.density / MAX(vh, 1);
	int mod = (int)SDL_GetModState();
	switch (e->type) {
	case SDL_EVENT_KEY_DOWN:
		if (!telling(e->key.key)) put("kd %d %u %d %d", (int)e->key.scancode, (unsigned)e->key.key, (int)e->key.mod, e->key.repeat);
		break;
	case SDL_EVENT_KEY_UP:
		if (!telling(e->key.key)) put("ku %d %u", (int)e->key.scancode, (unsigned)e->key.key);
		break;
	case SDL_EVENT_TEXT_INPUT: {
		if (strpbrk(e->text.text, "\r\n")) break;
		if (!ui_secret_field()) { put("text %s", e->text.text); break; }
		char hidden[64];
		size_t n = MIN(strlen(e->text.text), sizeof hidden - 1);
		memset(hidden, 'x', n);
		hidden[n] = 0;
		put("text %s", hidden);
		break;
	}
	case SDL_EVENT_MOUSE_MOTION:
		put("move %.5f %.5f %d %d", e->motion.x * kx, e->motion.y * ky, e->motion.which == SDL_TOUCH_MOUSEID, mod);
		break;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP:
		put("%s %.5f %.5f %d %d %d %d", e->button.down ? "down" : "up", e->button.x * kx, e->button.y * ky,
			e->button.button, e->button.which == SDL_TOUCH_MOUSEID, mod, e->button.clicks);
		break;
	case SDL_EVENT_MOUSE_WHEEL: put("wheel %.3f %.3f %d", e->wheel.x, e->wheel.y, mod); break;
	case SDL_EVENT_WINDOW_MOUSE_LEAVE: put("leave"); break;
	case SDL_EVENT_WINDOW_RESIZED: put("resize %d %d", (int)e->window.data1, (int)e->window.data2); break;
	}
}
