#include "pagemoth.h"
#include <SDL3/SDL_main.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char usage[] =
	"Usage: pagemoth [options] [file...]\n\n"
	"Opens each file in a tab and returns to the shell at once. Without files,\n"
	"the finder opens with what you read last.\n\n"
	"  -p, --page N       start at page N\n"
	"  -w, --windows      one window per file instead of tabs\n"
	"      --forward L:F  show where line L of TeX source F is in the PDF\n"
	"  -f, --foreground   stay attached to the terminal\n"
	"      --remote       let --command and --mcp drive this window\n"
	"      --command C    send C to that window, print its answer, and exit\n"
	"      --mcp          serve it to an assistant as MCP tools, on stdin and stdout\n"
	"  -c, --config FILE  use another config file\n"
	"      --theme T      auto, light, dark, gruvbox, solarized-dark, ...\n"
	"      --script FILE  run a test script (see tests/ui)\n"
	"      --replay FILE  play your own recording (another's: scripts/replay.sh)\n"
	"  -h, --help         show this help\n"
	"  -V, --version      show the version\n\n"
	"Press F1 inside pagemoth for all keys.\n";

static void fail(const char *msg) { plat_ready(msg); exit(1); }

static void measure_window(void)
{
	int w = 1, h = 1;
	SDL_GetWindowSizeInPixels(app.win, &w, &h);
	float density = SDL_GetWindowPixelDensity(app.win), scale = SDL_GetWindowDisplayScale(app.win);
	app.density = density > 0 ? density : 1;
	float ui = (scale > 0 ? scale : 1) * cfg.ui_scale;
	bool changed = w != vw || h != vh || ui != dpi;
	vw = MAX(w, 1); vh = MAX(h, 1); dpi = ui;
	if (!changed) return;
	Doc *d = cur_doc();
	if (d) view_resize(d);
	app.dirty = true;
}

static SDL_HitTestResult SDLCALL hit_test(SDL_Window *win, const SDL_Point *at, void *unused)
{
	(void)unused;
	int w, h;
	SDL_GetWindowSize(win, &w, &h);
	float k = (float)app.density, x = at->x * k, y = at->y * k, W = w * k, H = h * k, edge = 5 * dpi;
	if (!(SDL_GetWindowFlags(win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
		bool l = x < edge, r = x >= W - edge, t = y < edge, b = y >= H - edge;
		if (t && l) return SDL_HITTEST_RESIZE_TOPLEFT;
		if (t && r) return SDL_HITTEST_RESIZE_TOPRIGHT;
		if (b && l) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
		if (b && r) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
		if (t) return SDL_HITTEST_RESIZE_TOP;
		if (b) return SDL_HITTEST_RESIZE_BOTTOM;
		if (l) return SDL_HITTEST_RESIZE_LEFT;
		if (r) return SDL_HITTEST_RESIZE_RIGHT;
	}
	if (app.fullscreen || w_hover(x, y) >= 0) return SDL_HITTEST_NORMAL;
	/* bare window: the strip along the top, or anywhere with nothing to read */
	Doc *d = cur_doc();
	if (y < 14 * dpi || (app.mode == MODE_NORMAL && (!d || !d->placed) && !ui_menu_open())) return SDL_HITTEST_DRAGGABLE;
	return SDL_HITTEST_NORMAL;
}

static void make_window(void)
{
	const char *why = NULL;
	SDL_SetAppMetadata("Pagemoth", APP_VERSION, APP_NAME);
	SDL_SetHint(SDL_HINT_APP_ID, APP_NAME);
	SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
	SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
	SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
	if (!SDL_Init(SDL_INIT_VIDEO)) fail(SDL_GetError());

	SDL_Rect area = {0, 0, 1280, 900};
	SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &area);
	int w = hist_win_w >= 200 ? hist_win_w : 1000, h = hist_win_h >= 200 ? hist_win_h : 1100;
	w = MIN(w, area.w); h = MIN(h, area.h);

	static const struct { int profile, major, minor; } gl[] = {
		{SDL_GL_CONTEXT_PROFILE_CORE, 3, 3}, {SDL_GL_CONTEXT_PROFILE_ES, 3, 0}};
	for (int i = 0; i < COUNT(gl); i++) {
		SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, gl[i].profile);
		SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, gl[i].major);
		SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, gl[i].minor);
		SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
		SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
		app.win = SDL_CreateWindow(APP_NAME, w, h, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
			(cfg.titlebar ? 0 : SDL_WINDOW_BORDERLESS));
		if (app.win && gfx_init(app.win, main_ctx, &why)) {
			/* without a title bar the edges resize and the top strip moves */
			if (!cfg.titlebar) SDL_SetWindowHitTest(app.win, hit_test, NULL);
			SDL_Surface *icon = gfx_logo_surface(128);
			if (icon) SDL_SetWindowIcon(app.win, icon);
			SDL_DestroySurface(icon);
			return;
		}
		if (!why) why = SDL_GetError();
		if (app.win) SDL_DestroyWindow(app.win);
	}
	fail(why && *why ? why : "cannot create a window");
}

/* Seconds since starting, from 1. A test script has a clock of its own. */
static double clock_now(Uint64 t0)
{
	return script_active() ? script_clock() : 1 + (double)(SDL_GetTicksNS() - t0) / 1e9;
}

int main(int argc, char **argv)
{
	plat_init();
	setlocale(LC_CTYPE, ""); /* X11 needs this for file names in window titles */
	int page = 0, theme_arg = -1, nfiles = 0;
	bool foreground = false, windows = false, remote = false;
	const char *config = NULL, *forward = NULL;
	char **files = xcalloc((size_t)argc + 1, sizeof *files);
	char **opts = xcalloc((size_t)argc + 1, sizeof *opts); /* for another copy of ourselves */
	int nopts = 0;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		bool rest = false;
		int first = i, had = nfiles;
#define OPT(s, l) (!strcmp(a, s) || !strcmp(a, l))
#define VALUE() (i + 1 < argc ? argv[++i] : (fprintf(stderr, "pagemoth: %s needs a value\n", a), exit(2), ""))
		if (!strcmp(a, "--")) { for (i++; i < argc; i++) files[nfiles++] = argv[i]; rest = true; }
		else if (OPT("-h", "--help")) { fputs(usage, stdout); return 0; }
		else if (OPT("-V", "--version")) { printf("pagemoth %s (MuPDF %s, SDL %d.%d.%d)\n", APP_VERSION, FZ_VERSION, SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION); return 0; }
		else if (OPT("-f", "--foreground")) foreground = true;
		else if (OPT("-w", "--windows")) windows = true;
		else if (!strcmp(a, "--remote")) remote = true;
		else if (!strcmp(a, "--command")) { const char *v = VALUE(); free(files); free(opts); return remote_command(v); }
		else if (!strcmp(a, "--mcp")) { free(files); free(opts); return mcp_run(); }
		else if (OPT("-c", "--config")) config = VALUE();
		else if (!strcmp(a, "--forward")) { forward = VALUE(); if (atoi(forward) < 1 || !strchr(forward, ':')) { fprintf(stderr, "pagemoth: --forward takes LINE:FILE\n"); return 2; } }
		else if (!strcmp(a, "--script") || !strcmp(a, "--replay")) {
			const char *v = VALUE();
			if (!script_open(v, !strcmp(a, "--replay"))) { fprintf(stderr, "pagemoth: cannot read %s\n", v); return 2; }
			foreground = true;
		}
		else if (OPT("-p", "--page")) { const char *v = VALUE(); page = atoi(v); if (page < 1) { fprintf(stderr, "pagemoth: bad page number: %s\n", v); return 2; } }
		else if (!strcmp(a, "--theme")) {
			const char *v = VALUE();
			theme_arg = theme_find(v);
			if (theme_arg < 0) { fprintf(stderr, "pagemoth: unknown theme \"%s\"\n", v); return 2; }
		}
		else if (a[0] == '-' && a[1]) { fprintf(stderr, "pagemoth: unknown option %s\nTry pagemoth --help\n", a); return 2; }
		else files[nfiles++] = argv[i];
		if (rest) break;
		if (nfiles == had && strcmp(a, "-w") && strcmp(a, "--windows") && strcmp(a, "-f") && strcmp(a, "--foreground"))
			for (int k = first; k <= i; k++) opts[nopts++] = argv[k];
	}

	if (nfiles && script_replaying()) { fprintf(stderr, "pagemoth: a recording opens its own files\n"); free(files); free(opts); return 2; }

	/* Problems with arguments belong in the terminal, before we leave it. */
	int good = 0;
	for (int i = 0; i < nfiles; i++) {
		char path[PATH_CAP];
		bool dir = false;
		const char *why = !plat_realpath(files[i], path) || !plat_stat(path, NULL, NULL, &dir) ? "no such file" : dir ? "is a folder" : NULL;
		FILE *f = why ? NULL : fopen(path, "rb");
		if (!why && !f) why = "cannot be read";
		if (f) fclose(f);
		if (why) fprintf(stderr, "pagemoth: %s: %s\n", files[i], why);
		else files[good++] = xstrdup(path);
	}
	if (nfiles && !good) return 1;
	nfiles = good;

	char source[PATH_CAP] = "";
	int source_line = forward ? atoi(forward) : 0;
	if (forward && nfiles) {
		if (!plat_realpath(strchr(forward, ':') + 1, source)) SDL_strlcpy(source, strchr(forward, ':') + 1, sizeof source);
		if (app_forward_send(files[0], source, source_line)) return 0; /* a window had it */
	}

	if (windows && nfiles > 1) { /* one process per window */
		files[0] = files[plat_split(files, nfiles, opts, nopts)];
		nfiles = 1;
	}
	if (!foreground) plat_detach(opts, nopts, files, nfiles);
	free(opts);

	binds_default();
	config_load(config);
	if (theme_arg >= 0) cfg.theme = theme_arg;
	app.now = 1;
	hist_load();
	/* what was last chosen in the menu, unless the command line says otherwise */
	app.theme = theme_arg < 0 && theme_find(hist_ui_theme) >= 0 ? theme_find(hist_ui_theme) : cfg.theme;
	app.style = style_find(hist_ui_style) >= 0 ? style_find(hist_ui_style) : cfg.style;
	app.bar = hist_ui_bar >= 0 ? hist_ui_bar : cfg.bar;
	bar_parse(&app.buttons, *hist_ui_toolbar ? hist_ui_toolbar : cfg.buttons ? cfg.buttons : BAR_DEFAULT);
	menu_parse(&app.menu_buttons, *hist_ui_menu ? hist_ui_menu : cfg.menu ? cfg.menu : MENU_DEFAULT);
	if (!work_init()) fail("cannot start MuPDF (library version mismatch?)");
	if (cfg.ocr) doc_recognise(true);
	for (int i = 0; i < nfiles; i++) app_open(files[i], false); /* loading overlaps window creation */
	if (forward && nfiles) app_forward(files[0], source, source_line);
	if (page && nfiles) { app.docs[0]->start = (Pos){page - 1, 0}; app.docs[0]->has_start = true; if (app.docs[0]->start_zoom <= 0) app.docs[0]->start_zoom = 1; }
	for (int i = 0; i < nfiles; i++) free(files[i]);
	free(files);
	/* started on its own: what was open last time is opened again */
	int front = 0, gone = 0;
	bool restoring = false, gave_up = false;
	if (!nfiles && !forward && cfg.restore) {
		const char **last;
		int want, n = hist_session(&last, &want);
		if (n) gave_up = !(restoring = hist_restore_begin());
		for (int i = 0; restoring && i < n; i++) {
			bool dir = false;
			if (i == want) front = app.ndocs;
			if (plat_stat(last[i], NULL, NULL, &dir) && !dir) app_open(last[i], false);
			else gone++;
		}
	}
	make_window();
	if (remote || cfg.remote) app_listen();
	if (script_active()) SDL_GL_SetSwapInterval(0); /* nobody is watching for tearing */
	measure_window();
	app_refresh_theme();
	app.dark = app_theme_dark() ? 1 : 0;
	app_focus(front);
	if (cfg.record) rec_start();
	if (!app.ndocs) ui_find(FIND_FILES);
	else if (!nhist) { app_toast("New here? gh takes a tour, F1 shows all keys"); app.toast_until += 3; }
	if (gone) app_toast(gone == 1 ? "A file open last time is gone" : "%d files open last time are gone", gone);
	if (gave_up) app_toast("Last time's tabs were not opened: opening them did not finish");
	if (cfg.nerrors) { app_toast("%s", cfg.errors[0]); app.toast_until += 4; }

	double last = 0, last_check = 0, last_save = 0;
	bool animating = true, busy = true, shown = false; /* busy: something is fading in */
	Uint64 t0 = SDL_GetTicksNS();
	while (!app.quit) {
		app.now = clock_now(t0);
		SDL_Event e;
		if (!animating && !busy && !app.dirty && !work_pending() && !script_active() && !ui_wiggling()) {
			double wait = app_deadline() - app.now;
			if (wait > 0 && SDL_WaitEventTimeout(&e, (Sint32)(wait * 1000) + 1)) {
				app.now = clock_now(t0);
				app_event(&e);
			}
			app.now = clock_now(t0);
			last = app.now - 1 / 60.; /* idle time is not animation time */
		}
		while (SDL_PollEvent(&e)) app_event(&e);
		if (app.quit) break;
		measure_window();

		int uploads = 0;
		for (Msg *m; (m = work_next(6, &uploads));) app_message(m);

		if (app.now - last_check > 1) { last_check = app.now; app_check_files(); }
		if (app.now - last_save > 30) { last_save = app.now; app_save_positions(); }

		double dt = CLAMP(app.now - last, 0, .05);
		last = app.now;
		animating = app_step(dt);
		animating |= ui_step(dt);

		view_wants(cur_doc());
		if (restoring && shown && !work_busy()) { /* opened and drawn: they did no harm */
			bool loading = false;
			for (int i = 0; i < app.ndocs; i++) loading |= app.docs[i]->state == DOC_OPENING;
			Doc *open = cur_doc();
			loading |= open && open->state == DOC_READY && !open->placed;
			if (!loading) { hist_restore_done(); restoring = false; }
		}
		if (!animating && !busy && !app.dirty && !ui_wiggling() && shown) continue; /* nothing to show: stay idle */
		busy = false;
		ui_theme(app.dark);
		const Look *light = theme_look(app.theme, false), *dark = theme_look(app.theme, true);
		gfx_begin(vw, vh, app.present ? 0x000000ff : theme.canvas, app.dark, cfg.keep_images, light ? light->paper : cfg.paper,
			dark ? dark->paper : cfg.dark_bg, dark ? dark->fg : cfg.dark_fg);
		Doc *doc = cur_doc();
		if (app.style == STYLE_UKIYOE && !app.present) gfx_scene(vw, vh);
		if (doc) view_draw(doc, app.now, &busy);
		ui_draw(app.now, &busy);
		gfx_end();
		script_frame();
		SDL_GL_SwapWindow(app.win);
		app.dirty = false;
		if (!shown) { shown = true; plat_ready(NULL); }
		script_step(animating || busy);
	}

	if (!(SDL_GetWindowFlags(app.win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) SDL_GetWindowSize(app.win, &hist_win_w, &hist_win_h);
	rec_stop();
	if (restoring) hist_restore_done(); /* left in good order */
	app_end_present(); /* so that the reader's own view is what is remembered */
	app_save_positions();
	plat_serve_stop();
	SDL_HideWindow(app.win); /* feels instant; tidying up follows */
	app_print_quit();
	while (app.ndocs) doc_close(app.docs[--app.ndocs]);
	view_quit();
	ui_quit();
	gfx_quit();
	mw_quit();
	dict_quit(); /* before the contexts its thread cloned from go */
	work_quit();
	SDL_DestroyWindow(app.win);
	SDL_Quit();
	return script_failures() ? 1 : 0;
}
