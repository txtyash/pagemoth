/* pagemoth - a quiet, keyboard-driven PDF reader. AGPL-3.0-or-later. */
#ifndef PAGEMOTH_H
#define PAGEMOTH_H

#include <SDL3/SDL.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Every variable GCC suspects here is either set before fz_try and untouched
 * inside it, or reset in fz_catch. */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wclobbered"
#endif

#define APP_NAME "pagemoth"
/* The modifier shortcuts are written with: Command on macOS, Control elsewhere. */
#ifdef __APPLE__
#define MOD_PRIMARY (SDL_KMOD_CTRL | SDL_KMOD_GUI)
#else
#define MOD_PRIMARY SDL_KMOD_CTRL
#endif
#ifndef APP_VERSION
#define APP_VERSION "0.0.0"
#endif

#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define PATH_CAP 4096
/* Limits on what a document may claim, so a hostile one cannot exhaust memory
 * or stall a frame. */
#define MAX_PAGES 100000
#define MAX_PAGE_PT 100000.f
#define MAX_LABEL 512  /* bytes of an outline title */
#define MAX_URI 32768  /* bytes of a web link's address */

typedef struct { float x0, y0, x1, y1; } Rect;
typedef uint32_t Color; /* 0xRRGGBBAA */

static inline bool rect_has(Rect r, float x, float y) { return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1; }
static inline Rect rect_grow(Rect r, float d) { return (Rect){r.x0 - d, r.y0 - d, r.x1 + d, r.y1 + d}; }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline Color with_alpha(Color c, float a) { return (c & ~0xffu) | (Color)((c & 0xff) * CLAMP(a, 0.f, 1.f) + .5f); }

/* ---- util.c: memory, strings, growable arrays, UTF-8, paths ---- */
void *xcalloc(size_t n, size_t size);
void *xrealloc(void *p, size_t size);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t max); /* cut at a UTF-8 boundary */
#define VEC_PUSH(v, n, cap, item) do { \
	if ((n) == (cap)) { (cap) = (cap) ? (cap) * 2 : 16; (v) = xrealloc((v), (size_t)(cap) * sizeof *(v)); } \
	(v)[(n)++] = (item); } while (0)
int utf8_decode(const char *s, uint32_t *cp); /* bytes consumed; 0 at end; invalid bytes give U+FFFD */
int utf8_encode(uint32_t cp, char out[4]);
/* Whether a path can go to a Windows command script, as code is, unchanged. */
bool script_safe(const char *path);
/* Whether a name read out of a file would lead to another machine's share that
 * the PDF itself is not on: merely looking there hands Windows' login to it. */
bool path_foreign_share(const char *name, const char *pdf);
/* Whether text read for a search is still worth holding, with this much held. */
bool text_worth_keeping(size_t held, int nhits);
/* The next line of s, cut between words near max bytes and never inside a
 * character: returns where it starts and its length; NULL when there is no more. */
const char *next_line(const char **s, size_t max, size_t *len);
uint32_t fold_char(uint32_t cp); /* simple lowercase plus quote/dash folding */
bool parse_color(const char *s, Color *out);
void path_tilde(const char *path, char *out, size_t cap); /* abbreviate $HOME to ~ */
void path_expand(const char *path, char *out, size_t cap); /* expand leading ~ */
const char *path_base(const char *path);

/* ---- platform.c ---- */
void plat_dir(const char *xdg_var, const char *fallback, char *out, size_t cap); /* .../pagemoth */
bool plat_mkdirs(const char *path);
bool plat_realpath(const char *path, char out[PATH_CAP]);
bool plat_is_file(const char *path); /* an ordinary file: not a folder, pipe or device */
bool plat_stat(const char *path, int64_t *mtime_ns, int64_t *size, bool *is_dir);
int plat_lock(const char *path); /* advisory lock; returns handle or -1 */
void plat_unlock(int handle);
FILE *plat_create(const char *path, const char *mode); /* to write: a new file is the user's alone */
bool plat_replace(const char *from, const char *to); /* rename over an existing file */
void plat_copy_mode(const char *from, const char *to); /* who may read and write it */
bool plat_temp_beside(const char *path, char *out, size_t cap); /* a new, empty, private file in its folder */
bool plat_writable(const char *path); /* not marked read-only */
bool plat_replaces_open_files(void);
/* Printing goes one of two ways. Where the system has a print dialog, it is
 * shown and asks for the pages as it draws them; elsewhere the PDF goes to the
 * default printer through lp. */
bool plat_has_print_dialog(void);
/* Fills the BGRX pixels of one page, no larger than maxw by maxh; malloc'd. */
typedef uint8_t *(*PageImage)(void *user, int page, int maxw, int maxh, int *w, int *h);
/* 1 printed, 0 the reader changed their mind, -1 failed with the reason. */
int plat_print_dialog(SDL_Window *win, const char *title, int npages, PageImage image, void *user, char *error, size_t cap);
/* Where lp can print to, and which of those is the default ("" when none is). */
#define PRINTERS 32
void plat_print_stop(void);      /* give up on an lp that is still going */
int plat_printers(char names[PRINTERS][128], char *fallback, size_t cap, int seconds); /* -1: no answer, -2: no CUPS */
/* printer and media "": whatever CUPS would take; pages "" is all of them */
bool plat_print_file(const char *path, const char *printer, const char *media, const char *pages, char *error, size_t cap);
const char *plat_home(void);
bool plat_is_absolute(const char *path);
/* The system's curl, for a process made with these properties: where it is, or false. */
bool plat_curl(SDL_PropertiesID process, char *path, size_t cap);
/* A socket of the user's own, for requests of one line each. got() runs on a
 * thread that waits for them; it or another answers with plat_reply(). False
 * when another window has the socket already, or it cannot be made. */
bool plat_serve(void (*got)(intptr_t conn, const char *line));
void plat_reply(intptr_t conn, const char *text);
void plat_serve_stop(void);
char *plat_ask(const char *request); /* malloc'd answer, or NULL: nobody there */
void plat_slashes(char *path); /* to forward slashes, where \ separates */
void plat_init(void); /* before anything prints */
/* Gives each of n files its own process; returns the index this one keeps. */
/* opts are the command line's options, for systems that start a fresh process. */
int plat_split(char **files, int n, char **opts, int nopts);
bool plat_detach(char **opts, int nopts, char **files, int nfiles); /* give the shell back; false when it could not */
void plat_ready(const char *error); /* tell the waiting shell we are up, or why not */
bool plat_guess_dark(bool *dark); /* desktop files, for when no portal answers */
typedef bool (*ScanFn)(void *user, const char *path, bool is_dir); /* return false to stop */
void plat_scan(const char *root, int depth, ScanFn fn, void *user);

/* ---- fuzzy.c ---- */
#define FUZZY_MAX_HITS 64
/* Higher is better, negative means no match. Space separates terms, all of
 * which must match. pos receives matched byte offsets when not NULL. */
int fuzzy_match(const char *query, const char *text, int *pos, int *npos);

/* ---- config.c ---- */
/* A theme is a family, each with a light and a dark side, and which side to
 * show: theme = family * THEME_MODES + mode. Family 0 is the plain one, whose
 * colours are the config's, so THEME_AUTO, THEME_LIGHT and THEME_DARK are it. */
enum { THEME_AUTO, THEME_LIGHT, THEME_DARK, THEME_MODES };
enum { BAR_BOTTOM, BAR_TOP, BAR_LEFT, BAR_RIGHT };
/* One side of a named family: how pages are tinted and what the interface is made of. */
typedef struct { const char *name; bool dark; Color paper, fg, canvas, panel, accent; } Look; /* paper is the background of a dark one */
extern const Look looks[]; /* light then dark of family 1, of family 2, ... */
extern const int nfamilies; /* counting the plain one */
const Look *theme_look(int theme, bool dark); /* NULL for the plain family */
int theme_find(const char *name);   /* -1 when there is no such theme */
const char *theme_name(int theme);
enum { FIT_NONE, FIT_WIDTH, FIT_PAGE, FIT_CONTENT };
enum { TOOLBAR_AUTO, TOOLBAR_ALWAYS, TOOLBAR_NEVER };
typedef struct {
	int theme, default_fit, toolbar, bar;
	bool keep_images, animations, kinetic, watch, transparency, titlebar;
	float scroll_speed, ui_scale;
	Color paper, dark_bg, dark_fg, accent;
	char **search_dirs; int nsearch, csearch;
	bool ocr;     /* read the text in scanned pages */
	bool dictionary;
	bool remote; /* answer requests from --command and --mcp */
	bool record; /* write down what the reader does */
	bool restore; /* start with last time's tabs when no file is named */ /* show the meaning of a selected word */
	bool celebrations; /* when a book has been read to its end */
	int style;    /* STYLE_GLASS and so on, or as last chosen */
	bool sound;   /* of pages turning */
	char *buttons; /* what the bar holds: tool names, comma separated */
	char *menu;    /* and what the menu does */
	char *print_paper; /* what lp is told to print on; NULL: the printer's own */
	char *editor; /* what opens a TeX source at a line: %f and %l */
	char *errors[8]; int nerrors;
} Config;
extern Config cfg;
void config_load(const char *path); /* NULL for the default location */

/* ---- toolbar.c: what the bar holds ---- */
#define BAR_MAX 32
/* span: how much of a menu row it takes, in tenths; a tenth of ten is a block of its own */
typedef struct { const char *name, *label, *command; int icon, span; } Tool;
extern const Tool tools[];
extern const int ntools;
/* The bar has a pill at each end and one in the middle. */
enum { ZONE_START, ZONE_MIDDLE, ZONE_END, ZONES };
/* indices into tools, zone by zone and in order within each */
typedef struct { int n, item[BAR_MAX]; unsigned char zone[BAR_MAX]; } Bar;
#define BAR_DEFAULT "zoom||mute,page"
#define MENU_DEFAULT "open,contents,search,back,more,previous-page,next-page,fit,theme,fullscreen,colours,move-bar,style,help,tutorial,about"
int tool_find(const char *name);
/* a list saved before every part of the menu was a component: give it them */
void bar_upgrade(char *list, size_t cap, bool menu);
int bar_index(const Bar *b, int tool);      /* -1 when not on the bar */
int bar_place(const Bar *b, int tool);      /* how many come before it in its zone; -1 */
void bar_add(Bar *b, int tool, int zone, int at); /* moves it when already there; at < 0: the end */
void bar_remove(Bar *b, int tool);
bool bar_parse(Bar *b, const char *list);   /* false when a name was not known */
bool menu_parse(Bar *b, const char *list);  /* the menu's: one zone, no page number */
void bar_format(const Bar *b, char *out, size_t cap);

/* ---- tutor.c: the tour ---- */
typedef struct {
	const char *title, *text, *commands;
	bool counted; /* needs a number first */
	const char *needs, *without, *instead; /* a button it points at; the card and the commands when that is missing */
} TourStep;
extern const TourStep tour[];
extern const int ntour;
bool tour_done_by(int step, const char *command, int count, bool there);

static inline Color mix_color(Color a, Color b, float t)
{
	Color r = 0;
	for (int s = 0; s < 32; s += 8) r |= (Color)(lerpf((float)(a >> s & 255), (float)(b >> s & 255), t) + .5f) << s;
	return r;
}

/* ---- dict.c: the dictionary ---- */
typedef struct { const char *part; char of[64], def[320], example[160], syn[120]; } Sense;
typedef struct { char word[64]; int n, more; Sense sense[6]; } Entry;
enum { DICT_OFF, DICT_LOADING, DICT_NONE, DICT_FOUND };
bool dict_built(void);
bool dict_word(const char *selection, char *out, size_t cap);
const char *dict_line(const char *data, size_t len, const char *word);
bool dict_sense(const char *line, size_t len, const char *word, Sense *out);
int dict_ask(const char *word, Entry *out);
bool dict_loading(void);
void dict_quit(void);

/* ---- cheer.c: a book read to its end ---- */
typedef struct { int page, last, read; double since; } Reading; /* page to last are on screen; read: pages read in order */
#define CHEERS 5
bool cheer_page(Reading *r, int page, int last, int npages, bool end, double now);
void cheer_start(void);
void cheer_stop(void);
bool cheer_on(void);
void cheer_draw(double now, bool *busy);

/* ---- webster.c: Merriam-Webster, with the reader's own key ---- */
typedef struct { char part[32]; char def[3][240]; int n; } WebsterUse;
typedef struct { char word[64], say[64], origin[400]; WebsterUse use[3]; int n; } Webster;
enum { MW_OFF, MW_LOADING, MW_FOUND, MW_NONE, MW_FAILED, MW_BADKEY, MW_LIMIT, MW_NOCURL };
void mw_set_file(const char *path); /* tests */
bool mw_has_key(void);
enum { MW_KEY_BAD, MW_KEY_KEPT, MW_KEY_UNSAVED };
int mw_set_key(const char *value);
int mw_parse(fz_context *ctx, const char *reply, Webster *out);
/* "may" asks the service when nothing is kept; without it only what is known
 * comes back. Its terms forbid queries no person made. */
int mw_ask(const char *word, Webster *out, bool may);
int mw_recall(const char *word, Webster *out, long long now); /* from the file of answers */
void mw_remember(const char *word, int state, const Webster *entry, long long when);
void mw_step(void);
bool mw_pending(void);
void mw_retry(void);
void mw_quit(void);

/* ---- record.c: what the reader does, to play again ---- */
void rec_start(void);
void rec_stop(void);
void rec_event(const SDL_Event *e);
void rec_open(const char *path);
bool ui_secret_field(void); /* what is typed now is a password or a key */

/* ---- remote.c: driven from outside ---- */
#define REMOTE_LINE (PATH_CAP + 64)
bool remote_refuses(const char *command);
char *remote_answer(fz_context *ctx, const char *request);
int remote_command(const char *request); /* --command: the exit status */
char *mcp_answer(fz_context *ctx, const char *line, char *(*ask)(const char *request));
int mcp_run(void);
bool json_shallow(const char *s); /* safe to hand to a parser that calls itself */

/* ---- history.c ---- */
typedef struct {
	char *path, *title;
	int64_t opened;      /* unix seconds */
	int page, npages;
	float yfrac, x, zoom; /* zoom is relative to 100% */
	int fit, rot, spread;
	int read;             /* pages read in order, slowly */
	struct { int page; float yfrac; } marks[26]; /* page < 0 when unset */
} HistEntry;
extern HistEntry *hist;
extern int nhist;
extern int hist_win_w, hist_win_h;
/* What was chosen in the menu, remembered between runs: -1 and "" when nothing. */
extern int hist_ui_bar;
extern char hist_ui_theme[24];
extern char hist_ui_style[24];
extern int hist_ui_sound; /* -1 when never chosen */
extern char hist_ui_printer[128]; /* "" until one is chosen */
extern int hist_ui_webster; /* 0 when turned off in favour of the built-in one */
extern char hist_ui_toolbar[320], hist_ui_menu[320];
void hist_load(void);
void hist_save(void); /* merges with what other windows saved */
HistEntry *hist_find(const char *path);
HistEntry *hist_touch(const char *path); /* find or create; marks it for saving */
void hist_remove(const char *path);
void hist_sort(void); /* newest first; entry pointers move */
void hist_release(const char *path); /* saved and closed: later saves leave it alone */
void hist_set_file(const char *path); /* tests */
/* The tabs that are open, and which is in front, to be found again next time.
 * The window that changed them last has the say, and on quitting it claims it. */
void hist_note_session(const char *const *paths, int n, int front, bool claim);
int hist_session(const char ***paths, int *front); /* as loaded */
/* Around opening them: false when the last attempt never finished, so that a
 * document that brings the program down does so once, not at every start. */
bool hist_restore_begin(void);
void hist_restore_done(void);

/* ---- gfx.c ---- */
enum { FONT_REGULAR, FONT_BOLD };
enum { BLEND_NORMAL, BLEND_MULTIPLY, BLEND_SCREEN };
bool gfx_init(SDL_Window *win, fz_context *ctx, const char **error);
void gfx_quit(void);
void gfx_begin(int w, int h, Color clear, float dark, bool keep_photos, Color paper, Color bg, Color fg);
void gfx_end(void);
/* Blurs what has been drawn so far; glass drawn afterwards shows it. Two
 * levels keep shapes recognisable, three suit sheets with text on them. */
void gfx_backdrop(float lens, int levels);
void gfx_glass(Rect r, float radius, Color tint, float opacity);
void gfx_line(float x0, float y0, float x1, float y1, float width, Color c); /* round ends */
void gfx_read(uint8_t *rgba); /* the frame, bottom row first */
void gfx_logo(float cx, float cy, float size, float alpha);
/* Merriam-Webster's logo, as they publish it: x, y is its top left corner */
void gfx_webster_logo(float x, float y, int px, bool dark);
SDL_Surface *gfx_logo_surface(int px); /* for the window's icon; caller frees */
void gfx_blend(int mode);
void gfx_clip(const Rect *r); /* NULL to clear */
void gfx_rect(Rect r, float radius, Color c);
void gfx_border(Rect r, float radius, float width, Color c);
void gfx_shadow(Rect r, float radius, float blur, Color c);
void gfx_paper(Rect r, float alpha);
void gfx_page_tex(unsigned tex, Rect r, float u1, float v1, int rot, float alpha);
unsigned gfx_tex_new(int w, int h);
void gfx_tex_upload(unsigned tex, int w, int h, const uint8_t *rgba);
void gfx_tex_free(unsigned tex);
float gfx_text(int font, float size, float x, float y, Color c, const char *s); /* y is the baseline; returns end x */
float gfx_text_hl(int font, float size, float x, float y, Color c, Color hl, const char *s, const int *pos, int npos);
float gfx_text_width(int font, float size, const char *s);
/* Draws s cut to maxw with an ellipsis, at the start when keep_end is set. */
float gfx_text_fit(int font, float size, float x, float y, float maxw, bool keep_end, Color c, const char *s);

/* ---- doc.c: documents and background work ---- */
#define TILE 512
#define IN_MEMORY_LIMIT (64 << 20) /* larger files are read as they are needed */
enum { DOC_OPENING, DOC_READY, DOC_FAILED, DOC_LOCKED };
enum { ST_NONE, ST_READY, ST_FAILED };

/* Something on a page that can be clicked or hovered. page >= 0: a link within
 * the document; otherwise one of these, with uri the address or the note. */
enum { LINK_WEB = -1, LINK_MARK = -2, LINK_FIELD = -3 };
typedef struct { Rect r; char *uri; int page; float x, y; } Link;
typedef struct { uint16_t x0, y0, x1, y1; uint32_t cp : 21, eol : 1, eob : 1; } Char;
typedef struct { float unit; int n; Char ch[]; } PageText;
/* remote.c: where words stand on a page */
bool remote_find(const PageText *t, const char *words, int *first, int *last);
typedef struct { int a, b; } Range; /* inclusive character range */
typedef struct { char *title; int level, page; float y; } TocItem;

typedef struct {
	float w, h, ox, oy; /* unrotated size and origin, points */
	float lx, ly;       /* layout position of the (rotated) page */
	int row;
	int state;
	fz_display_list *list;
	Link *links; int nlinks;
	Rect *photos; int nphotos; /* image areas that keep their colours */
	Rect content;
	unsigned preview; int pw, ph;
	double shown; /* when the preview arrived, for the fade */
	uint64_t used;
	PageText *text;
	Range *hits; int nhits;
} Page;

typedef struct { int page; float yfrac; } Pos;
typedef struct { int page, ch; } TextPos;

typedef struct Doc {
	SDL_AtomicInt refs, dead;
	SDL_Mutex *lock; /* guards fz */
	fz_document *fz;
	char *path, *title, *password;
	char error[256];
	int state;
	size_t text_bytes; /* held in pages[].text; guarded as they are */
	int64_t mtime, size; /* as last seen on disk: a reload is asked for when it changes */
	int64_t read_mtime, read_size; /* of what was opened: only that may be written over */
	struct Doc *replaces; /* set while reloading; holds a reference */
	Page *pages; int npages;
	TocItem *toc; int ntoc;

	/* view: x is the document point at the viewport centre, y at its top */
	double x, y, s, tx, ty, ts, vx, vy;
	float anchor_x, anchor_y;
	int fit, rot, spread; /* spread: 0 single, 1 pairs, 2 pairs with cover */
	float total_h, max_w;
	int *rows; int nrows; /* first page of each row, plus sentinel */
	bool placed;
	float inset;      /* ui_inset() when the camera was last placed */
	Pos start; float start_x, start_zoom; bool has_start;
	Pos *jumps; int njumps, cjumps, ijump;
	Pos marks[26];

	/* search */
	int hits_total; bool searching;
	int at_row; /* the row a book lies open at */
	int book_spread; bool dressed; int plain_fit, plain_spread; double plain_ts; /* laid out as a book, and how before */
	Reading reading;
	int cur_page, cur_hit; /* active hit; cur_page < 0 when none */
	/* selection */
	bool has_sel, sel_lines; TextPos sel_a, sel_b;
	/* the selection as --command or --mcp left it: no person chose those words */
	bool sel_driven; TextPos driven_a, driven_b;
	/* last change seen on disk, waiting to settle */
	int64_t seen_mtime, seen_size;
	const char *saved; /* what to say once the edited file has been read back */
	bool pdf;          /* it can be marked and filled in */
} Doc;

enum { MSG_OPENED, MSG_OPEN_FAILED, MSG_LOCKED, MSG_TOC, MSG_PAGE, MSG_TILE, MSG_TEXT, MSG_HITS, MSG_SEARCH_END, MSG_FILES };
typedef struct Msg {
	struct Msg *next;
	int type;
	Doc *doc;
	int page;
	/* page */
	fz_display_list *list; Link *links; int nlinks; Rect *photos; int nphotos; Rect content;
	uint8_t *px; int w, h; bool ok;
	/* tile */
	float scale; int rot, tx, ty;
	/* text, search */
	PageText *text; Range *hits; int nhits; int gen;
	/* toc, files */
	TocItem *toc; int ntoc;
	char **files; int nfiles;
} Msg;

typedef struct { int kind; Doc *doc; int page; float scale; int rot, tx, ty; } Want;
enum { WANT_PAGE, WANT_TILE, WANT_TEXT };

extern fz_context *main_ctx;
bool work_init(void);
void work_quit(void);
void work_want(const Want *w, int n); /* replaces the previous wish list */
Msg *work_next(int max_uploads, int *uploads); /* next finished message, or NULL */
bool work_pending(void); /* answers waiting to be taken */
bool work_busy(void); /* or still being made: for scripts that wait */
void msg_free(Msg *m);
Doc *doc_open(const char *path, const char *password, Doc *replaces);
void doc_ref(Doc *d);
void doc_unref(Doc *d, fz_context *ctx);
void doc_close(Doc *d);
void doc_evict_page(Page *p);
void doc_take_page(Msg *m); /* moves the result into the document */
void doc_take_text(Msg *m);
void doc_need_text(Doc *d, int page); /* reads it now, on the main thread; a scanned page is left unread */
bool doc_recognise(bool on); /* read pictures of text from now on; false when this build cannot */
bool doc_recognising(void);
void search_start(Doc *d, const char *query, int from_page, int dir, int gen);
bool scan_start(void); /* false when a scan is already running */
PageText *text_from_stext(fz_context *ctx, fz_stext_page *st, float w, float h, float ox, float oy);
int text_find(const PageText *t, const uint32_t *q, int nq, bool exact, Range **out);
static inline Rect char_rect(const PageText *t, int i) {
	const Char *c = &t->ch[i];
	return (Rect){c->x0 * t->unit, c->y0 * t->unit, c->x1 * t->unit, c->y1 * t->unit};
}

/* ---- edit.c: changing a PDF. The caller holds the document's lock. ---- */
enum { MARK_HIGHLIGHT, MARK_UNDERLINE, MARK_STRIKE };
enum { FIELD_NONE, FIELD_TOGGLE, FIELD_TEXT, FIELD_CHOICE };
typedef struct { int kind; char *value; char **options, **exports; int noptions; } Field_info; /* options are shown, exports saved */
/* kind < 0 is any kind of mark */
bool edit_marked(fz_context *ctx, pdf_document *pdf, int page, const Rect *r, int n, int kind);
bool edit_mark(fz_context *ctx, pdf_document *pdf, int page, const Rect *r, int n, int kind, bool remove, const char *note);
char *edit_note(fz_context *ctx, pdf_document *pdf, int page, const Rect *r, int n); /* malloc'd, or NULL with no mark */
bool edit_field(fz_context *ctx, pdf_document *pdf, int page, float x, float y, Field_info *out);
void edit_field_free(Field_info *f);
bool edit_field_set(fz_context *ctx, pdf_document *pdf, int page, float x, float y, const char *value); /* toggles ignore value */
bool edit_page_turn(fz_context *ctx, pdf_document *pdf, int page, int degrees);
bool edit_page_delete(fz_context *ctx, pdf_document *pdf, int page); /* never the last one */
bool edit_page_move(fz_context *ctx, pdf_document *pdf, int from, int to);
int edit_insert(fz_context *ctx, pdf_document *pdf, int at, const char *path, char *error, size_t cap); /* pages added, or -1 */
/* rewrite: write the whole file anew, so nothing removed stays inside it */
bool edit_save(fz_context *ctx, pdf_document *pdf, const char *path, bool rewrite, char *error, size_t cap);

/* ---- synctex.c: between a PDF and the TeX that made it ---- */
bool synctex_inverse(fz_context *ctx, const char *pdf, int page, float x, float y, char *file, size_t cap, int *line);
bool synctex_forward(fz_context *ctx, const char *pdf, const char *file, int line, int *page, Rect *r);

/* ---- pages.c: the sheet of page pictures ---- */
void pages_open(bool peek); /* a peek: shown while the pointer rests on it */
bool pages_peeking(void);
void pages_pin(void);
Rect pages_bounds(void);
void pages_draw(float alpha, bool *busy);
bool pages_step(double dt);
bool pages_key(const SDL_KeyboardEvent *k); /* false: it should close */
void pages_scroll(float px);
int pages_selected(void);
void pages_select(int page);
void pages_forget(void); /* the pictures: they are of an older document */

/* ---- view.c: layout, camera, page drawing ---- */
extern int vw, vh;       /* viewport, pixels */
extern float dpi;        /* interface scale */
void view_layout(Doc *d, bool keep_position);
void view_place(Doc *d); /* first placement after opening */
void view_resize(Doc *d);
bool view_step(Doc *d, double dt); /* true while moving */
void view_draw(Doc *d, double now, bool *busy);
bool view_off_leaf(const Doc *d, int page); /* a page of a book that is not open */
extern int view_only_row; /* draw just this row of pages; -1 for all that show */
void view_wants(Doc *d);
void view_forget(Doc *d); /* drop cached tiles */
void view_tile(const Msg *m, double now);
void view_scroll(Doc *d, double dx_px, double dy_px, bool direct);
void view_zoom(Doc *d, double scale, float ax, float ay);
void view_fit(Doc *d, int fit);
void view_goto(Doc *d, Pos p, bool record);
void view_goto_y(Doc *d, double y);
void view_reveal(Doc *d, int page, Rect r); /* page-space rect */
Pos view_pos(const Doc *d);          /* what is at the top, from targets */
int view_page(const Doc *d);         /* page being read */
void view_step_page(Doc *d, int n);
void view_push_jump(Doc *d);
void view_jump(Doc *d, int dir);
void view_rotate(Doc *d, int quarter);
void view_stop(Doc *d);
double view_zoom100(void);           /* pixels per point at 100% */
Rect view_page_rect(const Doc *d, int page); /* pixels, now */
Rect view_to_px(const Doc *d, int page, Rect r); /* page space to pixels */
Rect view_on_screen(const Doc *d, int page, Rect r); /* and where a leaning book shows it */
bool view_hit(const Doc *d, float px, float py, int *page, float *x, float *y); /* nearest page */
double view_min_y(const Doc *d);
double view_max_y(const Doc *d);
double view_anchor_y(const Doc *d, int page, float below); /* camera y that shows a point of a page */
double view_row_top(const Doc *d, int row);
void page_size(const Doc *d, int page, float *w, float *h); /* rotated */
void view_present(Doc *d, int page); /* that page alone, filling the window */
void view_restore(Doc *d, int fit, double scale, double x, Pos at);
int view_ntiles(void); /* sharp pieces held, for tests */
void view_quit(void);

/* ---- text selection (select.c) ---- */
int text_nearest(const PageText *t, float x, float y, float *dist);
void sel_word(const PageText *t, int i, int *a, int *b);
void sel_line(const PageText *t, int i, int *a, int *b);
char *sel_copy(Doc *d); /* malloc'd UTF-8 */
int sel_rects(const PageText *t, int a, int b, Rect *out, int cap); /* one per line */
void sel_range(const Doc *d, TextPos *lo, TextPos *hi);
/* Moves p by a Vim motion; false when the next page's text is not loaded yet. */
bool sel_motion(Doc *d, TextPos *p, char motion, int count);

/* ---- script.c: driving the program for tests and screenshots ---- */
bool script_open(const char *path);
bool script_active(void);
bool script_replaying(void); /* a recording is being played */
bool script_may_open(void); /* false while a recording's input is played */
bool script_open_url(const char *url);
double script_clock(void); /* replaces the wall clock while a script runs */
void script_step(bool busy);
void script_frame(void);
int script_failures(void);

/* ---- app.c: state, commands, input ---- */
enum { MODE_NORMAL, MODE_VISUAL, MODE_HINTS, MODE_SEARCH, MODE_FINDER, MODE_HELP, MODE_PAGES, MODE_TOOLBAR };
typedef struct {
	SDL_Window *win;
	int mode;
	Doc **docs; int ndocs, cdocs, cur;
	double now;
	bool quit, dirty, fullscreen;
	bool system_dark; int theme; /* THEME_* override */
	int bar;              /* BAR_* */
	Bar buttons;          /* what the bar holds */
	Bar menu_buttons;     /* and the menu: all in one zone */
	int tour;             /* 1 + the step of the tour shown; 0 when not on it */
	int style;            /* STYLE_* */
	float dark; /* animated 0..1 */
	/* pending keys */
	char pending[32]; int count;
	/* search */
	char query[256]; bool search_back; int search_gen; Pos search_from; bool search_jump;
	/* hints */
	char hint[4]; bool hints_all;
	/* hover, for the link target line */
	char hover_uri[1024]; /* a copy: the page that owns the link may be evicted */
	/* timers for things that fade */
	double pill_until, tabs_until, toast_until, bar_until;
	double zoom_until; /* a finger has the zoom button open */
	bool touch_input;    /* the pointer last used was a finger */
	char toast[256];
	float mouse_x, mouse_y; bool mouse_in;
	double density; /* window units to pixels */
	struct { int code; float dx, dy; } hold; /* scroll key being held */
	bool drag_scrollbar;
	bool present; int present_page; /* one page at a time, and nothing else */
	/* where a line of TeX source ended up, shown for a moment */
	double flash_until; Doc *flash_doc; int flash_page; Rect flash; /* flash_doc is only compared */
} App;
extern App app;
static inline Doc *cur_doc(void) { return app.ndocs ? app.docs[app.cur] : NULL; }

typedef struct { const char *name, *help; void (*fn)(int count, char arg); int group; bool palette; } Command;
typedef struct { char *keys; const Command *cmd; } Binding;
extern const Command commands[]; extern const int ncommands;
extern Binding *binds; extern int nbinds;
extern const char *const group_names[]; extern const int ngroups;
const char *bind_error(const char *keys, const char *command); /* NULL when fine */
bool bind_remove(const char *keys);
void binds_default(void);
const char *binds_for(const Command *c, char *out, size_t cap); /* "j  <Down>" */
void cmd_run(const Command *c, int count, char arg);
const Command *cmd_find(const char *name);

void app_event(const SDL_Event *e);
void app_listen(void); /* for requests from outside */
bool app_step(double dt);
void app_message(Msg *m);
void app_open(const char *path, bool focus);
void app_focus(int i);
void app_close_tab(int i);
void app_toast(const char *fmt, ...) SDL_PRINTF_VARARG_FUNC(1);
void app_note_positions(void); /* into history, not yet to disk */
void app_save_positions(void);
void app_check_files(void);
void app_search(const char *query);
void app_search_done(bool keep);
void app_search_step(int dir); /* next or previous match */
void app_cancel_mode(void);    /* what a close button does */
bool app_idle(void);           /* nothing is moving, loading or waiting */
void app_refresh_theme(void);
void app_set_theme(int theme); /* chosen by the reader: remembered */
void app_set_bar(int bar);
void app_set_buttons(const Bar *b); /* chosen by the reader: remembered */
void app_set_menu(const Bar *b);
void app_reset_buttons(void);       /* back to the config file's */
bool app_theme_dark(void);
void app_goto_page_number(int n);
double app_deadline(void); /* when something next fades or needs a look */
void app_error_toast(void);
bool app_tour_there(int step);   /* what the step points at is on screen to be pointed at */
void app_print_quit(void);
void app_tour_saw(const char *what); /* "@menu" and the like: the pointer did it */
void app_tour_step(int to); /* 1-based; past either end leaves */
void app_peek_pages(bool on); /* the sheet, for as long as the page number is hovered */
void app_end_present(void); /* before anything that would leave it behind */
/* Show where a line of a TeX source ended up, once that PDF is open. */
void app_forward(const char *pdf, const char *file, int line);
bool app_forward_send(const char *pdf, const char *file, int line); /* to a window that has it; false: none does */

void gfx_tilt(float by, float at);
void gfx_warp(float by, float at, float *x, float *y);
void gfx_unwarp(float by, float at, float *x, float *y);
void gfx_leaves(Rect r, int side, Color paper); /* page edges: side 1 right, -1 left, 0 below */
void gfx_aged(Rect r, int spine, int page);     /* wear, multiplied over a page */
void gfx_scene(int kind, int w, int h, float by, float at); /* 0 woodblock, 1 desk */
void gfx_light(int w, int h);           /* lamp or moon over the desk */
void gfx_washi(Rect r, float radius, Color paper, float opacity);
void gfx_snapshot(unsigned *tex, int *tw, int *th);
void gfx_piece(unsigned tex, Rect from, const float xy[8], float shade_left, float shade_right);

/* ---- style.c: how the application is dressed ---- */
enum { STYLE_GLASS, STYLE_UKIYOE, STYLE_BOOK, STYLES };
extern const char *const style_names[STYLES];
int style_find(const char *name);
bool book_turns(const Doc *d);       /* pages are turned, not scrolled */
void book_turn(Doc *d, int by);      /* a leaf, or a spread */
void book_dress(Doc *d, bool on);    /* two pages across, or back to as it was */
bool book_fit_untouched(const Doc *d);    /* fit and zoom still the book's choice */
bool book_spread_untouched(const Doc *d); /* one page or two likewise */
void book_refit(Doc *d);             /* one page or two, as the window now is */
void book_draw(Doc *d, double now, bool *busy);
bool book_turning(void);
/* The open book leans away: from the flat layout to what is seen, and back. */
void book_warp(const Doc *d, float *x, float *y);
void book_unwarp(const Doc *d, float *x, float *y);
void book_lean(const Doc *d, bool on); /* draw what follows on the pages */
void book_quit(void);
void sound_turn(void);
void sound_step(void);
double sound_until(void); /* 0 when silent */

/* ---- widgets.c: glass, icons and buttons ---- */
typedef void (*Action)(int arg);
enum { ICON_OPEN, ICON_CONTENTS, ICON_BACK, ICON_PREV, ICON_NEXT, ICON_UP, ICON_DOWN, ICON_MINUS, ICON_PLUS,
	ICON_FIT, ICON_SEARCH, ICON_THEME, ICON_FULLSCREEN, ICON_MORE, ICON_CLOSE, ICON_MENU, ICON_MAXIMIZE, ICON_PENCIL, ICON_PAGES, ICON_PRESENT, ICON_PRINT, ICON_ROTATE, ICON_SOUND, ICON_MUTE,
	ICON_SUN, ICON_MOON, ICON_COLOURS, ICON_DOCK, ICON_BRUSH, ICON_HELP, ICON_TOUR, ICON_ABOUT, ICON_COUNT };
enum { GLASS_BAR, GLASS_SHEET, GLASS_ACCENT };
void w_begin(void);                 /* forget last frame's buttons */
void w_layer(void);                 /* what follows covers everything before it */
void w_block(Rect r);               /* clicks here do not reach the page */
int w_hover(float x, float y);      /* -1 the page, 0 a panel, otherwise which button */
bool w_press(float x, float y);     /* true when the interface takes the click */
bool w_release(float x, float y);
bool w_find(const char *name, Rect *out);
bool w_top(float x, float y, Rect *out); /* what a click there would hit */
void w_glass(Rect r, float radius, float alpha, int kind);
void w_icon(int icon, float cx, float cy, float size, Color c);
/* icon < 0 for a text button; label NULL for an icon button. */
void w_area(const char *name, Rect r, Action fn, int arg); /* clickable, drawn by the caller */
void w_icon_turned(int icon, float cx, float cy, float size, float angle, Color c);
void w_button(const char *name, Rect r, int icon, const char *label, bool on, float alpha, Action fn, int arg);

/* ---- ui.c: everything drawn over the page ---- */
enum { FIND_FILES, FIND_TABS, FIND_TOC, FIND_COMMANDS, FIND_PASSWORD, FIND_INPUT, FIND_CHOICE };
typedef struct {
	Color canvas, panel, border, text, dim, faint, accent, sel;
} Theme;
extern Theme theme;
void ui_theme(float dark);
void ui_draw(double now, bool *busy);
bool ui_step(double dt); /* true while animating */
void ui_find(int kind);
void ui_find_close(void);
void ui_find_files(char **files, int n, bool done);
bool ui_find_key(const SDL_KeyboardEvent *k);
void ui_find_text(const char *s);
bool ui_find_mouse(float x, float y, bool click, float wheel);
void ui_find_drag(float dy); /* a finger or held button moving the list */
bool ui_find_is(int kind);
bool ui_find_has(const char *text); /* a row of the list holds it */
typedef void (*Answer)(const char *text, int choice); /* choice is -1 for typed text */
void ui_ask(const char *hint, const char *value, Answer done);
void ui_ask_secret(const char *hint, Answer done); /* typed as dots, and forgotten */
int ui_webster_logo(void); /* tests: its size as last drawn, or 0 */
int ui_webster(void); /* tests: MW_..., as the definition panel last had it */ /* a line of text */
void ui_choose(const char *hint, char *const *options, int n, Answer done);
int ui_tab_at(float x, float y);
Rect ui_scrollbar(const Doc *d); /* the thumb */
int ui_hint_count(void);
void ui_hints_build(Doc *d);
const Link *ui_hint_match(const char *typed, bool *partial);
int ui_hint_page(const Link *l); /* the page a matched hint is on */
void ui_quit(void);
bool ui_help_key(const SDL_KeyboardEvent *k);
void ui_help_scroll(float d);
void ui_help_reset(void);
/* Pixels the bar keeps the page clear of, at the edge it sits on. */
float ui_inset_top(void);
float ui_inset_bottom(void);
float ui_inset_side(void); /* taken from both sides, so the page stays centred */
void ui_pointer(float x, float y); /* a mouse moved: what it hovers */
bool ui_menu_open(void);
/* The bar being rearranged (MODE_TOOLBAR). Each returns whether it took it. */
bool ui_edit_press(float x, float y);
void ui_edit_move(float x, float y);
bool ui_edit_release(float x, float y);
bool ui_edit_key(const SDL_KeyboardEvent *k); /* false: leave the mode */
bool ui_wiggling(void); /* buttons are dancing: keep drawing */
void ui_wiggle(void);   /* someone is there: dance */
bool ui_selected_word(Doc *d, char *out, size_t cap); /* one word, or a phrase */
bool ptr_selecting(void); /* a selection is being dragged out */
void ui_menu_close(void);
bool ui_bar_cut(const char *tool); /* on the bar's list, but left out for lack of room */
bool ui_menu_has(float x, float y); /* the point is in the menu or on its button */
void ui_about(bool about);          /* what the help sheet shows */
int ui_find_selected(void);
int ui_tab_expanded(void);          /* the tab showing its whole name, or -1 */
Rect ui_find_thumb(Rect box, float unit, int visible, int total, float scroll);

/* single-line text field, shared by search and the finder */
typedef struct { char buf[1024]; int len, cur; } Field;
void field_set(Field *f, const char *s);
bool field_text(Field *f, const char *s);
bool field_key(Field *f, const SDL_KeyboardEvent *k); /* true when the text changed */
extern Field search_field;

#endif
