/* The few places that talk to the operating system directly: POSIX (Linux,
 * the BSDs, macOS) first, Windows second. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "pagemoth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <afunix.h>
#include <windows.h>
#include <commdlg.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#if defined _WIN32 || defined __APPLE__
/* exe [first] options -- files */
static const char **own_args(const char *exe, const char *first, char **opts, int nopts, char **files, int nfiles)
{
	const char **a = xcalloc((size_t)(nopts + nfiles) + 4, sizeof *a);
	int n = 0;
	a[n++] = exe;
	if (first) a[n++] = first;
	for (int i = 0; i < nopts; i++) a[n++] = opts[i];
	a[n++] = "--";
	for (int i = 0; i < nfiles; i++) a[n++] = files[i];
	return a;
}

static bool own_path(char *out, size_t cap);

/* Without a usable fork: start one more copy of ourselves for each extra file. */
int plat_split(char **files, int n, char **opts, int nopts)
{
	char exe[PATH_CAP];
	if (!own_path(exe, sizeof exe)) return 0;
	for (int i = 1; i < n; i++) {
		const char **args = own_args(exe, NULL, opts, nopts, &files[i], 1);
		SDL_Process *p = SDL_CreateProcess(args, false);
		if (p) SDL_DestroyProcess(p);
		free(args);
	}
	return 0;
}
#endif

static bool skip_dir(const char *n)
{
	static const char *const names[] = {"node_modules", "target", "__pycache__", "vendor", "build", "dist", "venv", "result", "snap", "lost+found"};
	if (n[0] == '.') return true;
#ifdef __APPLE__
	if (!strcmp(n, "Library")) return true; /* caches and app containers */
#endif
	for (int i = 0; i < COUNT(names); i++) if (!strcmp(n, names[i])) return true;
	return false;
}

#ifdef _WIN32

/* ---- Windows ----
 *
 * The executable's manifest selects the UTF-8 code page, so the "A" functions,
 * fopen, getenv and argv all take UTF-8. Paths are kept with forward slashes,
 * which Windows accepts and the rest of the program expects. */

static void slashes(char *p) { for (; *p; p++) if (*p == '\\') *p = '/'; }
void plat_slashes(char *path) { slashes(path); }

const char *plat_home(void)
{
	static char home[PATH_CAP];
	if (!*home) {
		const char *h = getenv("HOME");
		if (!h || !*h) h = getenv("USERPROFILE");
		if (!h) return NULL;
		SDL_strlcpy(home, h, sizeof home);
		slashes(home);
	}
	return home;
}

bool plat_is_absolute(const char *p)
{
	return p[0] == '/' || (((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':' && p[2] == '/');
}

void plat_init(void)
{
	/* A GUI program has no console of its own: borrow the one that started it
	 * so --help, --version and errors are visible. */
	if (GetStdHandle(STD_OUTPUT_HANDLE) == NULL && AttachConsole(ATTACH_PARENT_PROCESS)) {
		freopen("CONOUT$", "w", stdout);
		freopen("CONOUT$", "w", stderr);
	}
}

/* Named in full: by its name alone Windows would look in the current folder
 * first, which may be one a stranger filled. */
bool plat_curl(SDL_PropertiesID process, char *path, size_t cap)
{
	char dir[MAX_PATH];
	UINT n = GetSystemDirectoryA(dir, sizeof dir);
	if (!n || n >= sizeof dir) return false;
	SDL_snprintf(path, cap, "%s\\curl.exe", dir);
	slashes(path);
	/* without this a console window opens for it each time */
	SDL_SetBooleanProperty(process, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
	return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

void plat_dir(const char *xdg_var, const char *fallback, char *out, size_t cap)
{
	(void)fallback;
	const char *base = getenv(xdg_var);
	if (!base || !plat_is_absolute(base)) base = getenv(strcmp(xdg_var, "XDG_STATE_HOME") ? "APPDATA" : "LOCALAPPDATA");
	SDL_snprintf(out, cap, "%s/" APP_NAME, base ? base : ".");
	slashes(out);
}

bool plat_mkdirs(const char *path)
{
	char tmp[PATH_CAP];
	SDL_strlcpy(tmp, path, sizeof tmp);
	for (char *p = tmp + 1; *p; p++)
		if (*p == '/') { *p = 0; CreateDirectoryA(tmp, NULL); *p = '/'; }
	return CreateDirectoryA(tmp, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool plat_realpath(const char *path, char out[PATH_CAP])
{
	DWORD n = GetFullPathNameA(path, PATH_CAP, out, NULL);
	if (!n || n >= PATH_CAP || GetFileAttributesA(out) == INVALID_FILE_ATTRIBUTES) return false;
	slashes(out);
	return true;
}

bool plat_is_file(const char *path)
{
	DWORD a = GetFileAttributesA(path);
	return a != INVALID_FILE_ATTRIBUTES && !(a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE));
}

bool plat_stat(const char *path, int64_t *mtime_ns, int64_t *size, bool *is_dir)
{
	WIN32_FILE_ATTRIBUTE_DATA a;
	if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return false;
	uint64_t t = (uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
	if (mtime_ns) *mtime_ns = (int64_t)(t * 100);
	if (size) *size = (int64_t)((uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow);
	if (is_dir) *is_dir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
	return true;
}

void plat_copy_mode(const char *from, const char *to) { (void)from; (void)to; } /* the folder's rules apply */

bool plat_temp_beside(const char *path, char *out, size_t cap)
{
	char dir[MAX_PATH], name[MAX_PATH];
	SDL_strlcpy(dir, path, sizeof dir);
	char *slash = SDL_strrchr(dir, '/'), *back = SDL_strrchr(dir, '\\');
	if (back > slash) slash = back;
	if (slash) slash[1] = 0; else SDL_strlcpy(dir, ".", sizeof dir);
	if (!GetTempFileNameA(dir, "pgm", 0, name)) return false; /* creates it */
	SDL_strlcpy(out, name, cap);
	return true;
}

bool plat_writable(const char *path)
{
	DWORD a = GetFileAttributesA(path);
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_READONLY);
}

bool plat_replaces_open_files(void) { return false; }

bool plat_has_print_dialog(void) { return true; }

void plat_print_stop(void) {}
int plat_printers(char names[PRINTERS][128], char *fallback, size_t cap, int seconds) { (void)names; (void)cap; (void)seconds; *fallback = 0; return 0; }

bool plat_print_file(const char *path, const char *printer, const char *media, const char *pages, char *error, size_t cap)
{
	(void)path; (void)printer; (void)media; (void)pages;
	SDL_strlcpy(error, "not used on Windows", cap);
	return false;
}

/* One page, scaled into the printable area and centred. */
static bool print_page(HDC dc, const uint8_t *px, int w, int h)
{
	int pw = GetDeviceCaps(dc, HORZRES), ph = GetDeviceCaps(dc, VERTRES);
	double k = MIN((double)pw / w, (double)ph / h);
	int dw = (int)(w * k), dh = (int)(h * k);
	BITMAPINFO bi = {.bmiHeader = {.biSize = sizeof bi.bmiHeader, .biWidth = w, .biHeight = -h, .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB}};
	SetStretchBltMode(dc, HALFTONE);
	SetBrushOrgEx(dc, 0, 0, NULL);
	return StretchDIBits(dc, (pw - dw) / 2, (ph - dh) / 2, dw, dh, 0, 0, w, h, px, &bi, DIB_RGB_COLORS, SRCCOPY) != 0;
}

int plat_print_dialog(SDL_Window *win, const char *title, int npages, PageImage image, void *user, char *error, size_t cap)
{
	PRINTDLGW dlg = {.lStructSize = sizeof dlg};
	dlg.hwndOwner = SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
	dlg.Flags = PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE | PD_NOSELECTION;
	dlg.nMinPage = 1; dlg.nMaxPage = (WORD)MIN(npages, 0xffff);
	dlg.nFromPage = 1; dlg.nToPage = dlg.nMaxPage;
	dlg.nCopies = 1;
	if (!PrintDlgW(&dlg)) {
		DWORD why = CommDlgExtendedError();
		if (!why) return 0;
		SDL_snprintf(error, cap, "no printer is available (%lu)", why);
		return -1;
	}
	int first = 1, last = npages;
	if (dlg.Flags & PD_PAGENUMS) { first = dlg.nFromPage; last = dlg.nToPage; }
	wchar_t name[260] = L"Pagemoth";
	MultiByteToWideChar(CP_UTF8, 0, title, -1, name, COUNT(name) - 1);
	DOCINFOW doc = {.cbSize = sizeof doc, .lpszDocName = name};
	bool ok = StartDocW(dlg.hDC, &doc) > 0;
	for (int i = first - 1; ok && i < last && i < npages; i++) {
		/* 300 dots an inch is as fine as print needs, and keeps memory sane */
		int dpix = GetDeviceCaps(dlg.hDC, LOGPIXELSX), maxw = GetDeviceCaps(dlg.hDC, HORZRES), maxh = GetDeviceCaps(dlg.hDC, VERTRES);
		double k = dpix > 300 ? 300.0 / dpix : 1;
		int w = 0, h = 0;
		uint8_t *px = image(user, i, (int)(maxw * k), (int)(maxh * k), &w, &h);
		ok = px && StartPage(dlg.hDC) > 0;
		if (ok) ok = print_page(dlg.hDC, px, w, h) && EndPage(dlg.hDC) > 0;
		free(px);
	}
	if (ok) ok = EndDoc(dlg.hDC) > 0; else AbortDoc(dlg.hDC);
	DeleteDC(dlg.hDC);
	if (dlg.hDevMode) GlobalFree(dlg.hDevMode);
	if (dlg.hDevNames) GlobalFree(dlg.hDevNames);
	if (!ok) SDL_strlcpy(error, "the printer stopped", cap);
	return ok ? 1 : -1;
}

bool plat_replace(const char *from, const char *to)
{
	return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) != 0;
}

/* Lock handles are kept in a tiny table so they fit the int the callers use. */
static HANDLE locks[4];

/* Windows gives a new file the folder's permissions, and the user's folders are their own. */
FILE *plat_create(const char *path, const char *mode) { return fopen(path, mode); }

int plat_lock(const char *path)
{
	for (int i = 0; i < COUNT(locks); i++) if (!locks[i]) {
		HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (h == INVALID_HANDLE_VALUE) return -1;
		OVERLAPPED o = {0};
		if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &o)) { CloseHandle(h); return -1; }
		locks[i] = h;
		return i;
	}
	return -1;
}

void plat_unlock(int i) { if (i >= 0) { CloseHandle(locks[i]); locks[i] = NULL; } }

static bool own_path(char *out, size_t cap) { DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap); return n && n < cap; }

bool plat_detach(char **opts, int nopts, char **files, int nfiles) { (void)opts; (void)nopts; (void)files; (void)nfiles; return false; }

void plat_ready(const char *error)
{
	if (!error) return;
	fprintf(stderr, "pagemoth: %s\n", error);
	SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Pagemoth", error, NULL);
}

bool plat_guess_dark(bool *dark) { (void)dark; return false; } /* SDL reads the system setting */

static bool scan(char *path, size_t len, int depth, ScanFn fn, void *user)
{
	if (len + 3 > PATH_CAP) return true;
	memcpy(path + len, "/*", 3);
	WIN32_FIND_DATAA e;
	HANDLE dir = FindFirstFileA(path, &e);
	path[len] = 0;
	if (dir == INVALID_HANDLE_VALUE) return true;
	bool go = true;
	do {
		size_t n = strlen(e.cFileName);
		if (e.cFileName[0] == '.' || e.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM) || len + n + 2 > PATH_CAP) continue;
		path[len] = '/';
		memcpy(path + len + 1, e.cFileName, n + 1);
		bool is_dir = e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
		/* never follow junctions while descending: they can loop */
		/* (cloud folders such as OneDrive are reparse points too, but not links) */
		if (is_dir && e.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && IsReparseTagNameSurrogate(e.dwReserved0) && depth > 1) continue;
		go = fn(user, path, is_dir);
		if (go && is_dir && depth > 1 && !skip_dir(e.cFileName)) go = scan(path, len + 1 + n, depth - 1, fn, user);
	} while (go && FindNextFileA(dir, &e));
	path[len] = 0;
	FindClose(dir);
	return go;
}

#else

void plat_dir(const char *xdg_var, const char *fallback, char *out, size_t cap)
{
	const char *base = getenv(xdg_var), *home = getenv("HOME");
	if (base && base[0] == '/') SDL_snprintf(out, cap, "%s/" APP_NAME, base);
	else {
		if (!home || home[0] != '/') {
			const struct passwd *me = getpwuid(getuid());
			home = me && me->pw_dir ? me->pw_dir : "/nonexistent";
		}
		SDL_snprintf(out, cap, "%s/%s/" APP_NAME, home, fallback);
	}
}

bool plat_mkdirs(const char *path)
{
	char tmp[PATH_CAP];
	SDL_strlcpy(tmp, path, sizeof tmp);
	for (char *p = tmp + 1; *p; p++)
		if (*p == '/') { *p = 0; mkdir(tmp, 0700); *p = '/'; }
	return mkdir(tmp, 0700) == 0 || errno == EEXIST;
}

bool plat_realpath(const char *path, char out[PATH_CAP])
{
	char *r = realpath(path, NULL);
	if (!r) return false;
	bool ok = SDL_strlcpy(out, r, PATH_CAP) < PATH_CAP;
	free(r);
	return ok;
}

bool plat_is_file(const char *path)
{
	struct stat st;
	return !stat(path, &st) && S_ISREG(st.st_mode);
}

bool plat_stat(const char *path, int64_t *mtime_ns, int64_t *size, bool *is_dir)
{
	struct stat st;
	if (stat(path, &st)) return false;
#ifdef __APPLE__
	struct timespec t = st.st_mtimespec;
#else
	struct timespec t = st.st_mtim;
#endif
	if (mtime_ns) *mtime_ns = (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
	if (size) *size = st.st_size;
	if (is_dir) *is_dir = S_ISDIR(st.st_mode);
	return true;
}

int plat_lock(const char *path)
{
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd >= 0) while (flock(fd, LOCK_EX) && errno == EINTR) {}
	return fd;
}

void plat_unlock(int fd) { if (fd >= 0) close(fd); }

FILE *plat_create(const char *path, const char *mode)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, mode) : NULL;
	if (!f && fd >= 0) close(fd);
	return f;
}

const char *plat_home(void) { return getenv("HOME"); }
bool plat_is_absolute(const char *path) { return path[0] == '/'; }

bool plat_curl(SDL_PropertiesID process, char *path, size_t cap)
{
	(void)process;
	SDL_strlcpy(path, "curl", cap); /* looked for in PATH alone */
	return true;
}
bool plat_replace(const char *from, const char *to) { return rename(from, to) == 0; }

void plat_copy_mode(const char *from, const char *to)
{
	struct stat st;
	if (!stat(from, &st)) chmod(to, st.st_mode & 0777);
}

bool plat_temp_beside(const char *path, char *out, size_t cap)
{
	if ((size_t)SDL_snprintf(out, cap, "%s.XXXXXX", path) >= cap) return false;
	int fd = mkstemp(out); /* a new file, mode 600, never through a link */
	if (fd < 0) return false;
	close(fd);
	return true;
}

bool plat_writable(const char *path)
{
	struct stat st;
	return !stat(path, &st) && st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH) && !access(path, W_OK);
}

bool plat_replaces_open_files(void) { return true; }

bool plat_has_print_dialog(void) { return false; }

int plat_print_dialog(SDL_Window *win, const char *title, int npages, PageImage image, void *user, char *error, size_t cap)
{
	(void)win; (void)title; (void)npages; (void)image; (void)user;
	SDL_strlcpy(error, "there is no print dialog here", cap);
	return -1;
}

static SDL_AtomicInt cups_stop;
void plat_print_stop(void) { SDL_SetAtomicInt(&cups_stop, 1); }

/* One of CUPS's commands, in English so that it can be read: its exit status,
 * and what it said (its complaints too). -1: not installed, or it never ended. */
static int cups(const char *const *args, char *out, size_t cap, int seconds)
{
	*out = 0;
	SDL_Environment *env = SDL_CreateEnvironment(true);
	SDL_SetEnvironmentVariable(env, "LC_ALL", "C", true);
	SDL_PropertiesID props = SDL_CreateProperties();
	SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
	SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
	SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
	SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
	SDL_Process *p = SDL_CreateProcessWithProperties(props);
	SDL_DestroyProperties(props);
	SDL_DestroyEnvironment(env);
	if (!p) return -2;
	SDL_IOStream *from = SDL_GetProcessOutput(p);
	size_t n = 0, got;
	int status = -1;
	/* a print server that does not answer must not hold things for ever */
	for (Uint64 until = SDL_GetTicks() + (Uint64)seconds * 1000;;) {
		bool ended = SDL_WaitProcess(p, false, &status);
		char more[512];
		while (from && (got = SDL_ReadIO(from, more, sizeof more)) > 0) {
			size_t keep = MIN(got, cap - 1 - n);
			memcpy(out + n, more, keep);
			n += keep;
		}
		if (ended) break;
		/* leaving: a question is dropped, but a document on its way is left to arrive */
		if (SDL_GetAtomicInt(&cups_stop) && !strcmp(args[0], "lp")) { status = -1; break; }
		if (SDL_GetTicks() > until || SDL_GetAtomicInt(&cups_stop)) { SDL_KillProcess(p, true); SDL_WaitProcess(p, true, NULL); status = -1; break; }
		SDL_Delay(5);
	}
	out[n] = 0;
	SDL_DestroyProcess(p);
	return status;
}

int plat_printers(char names[PRINTERS][128], char *fallback, size_t cap, int seconds)
{
	*fallback = 0;
	char out[8192];
	const char *const set[] = {"lpstat", "-d", NULL};
	if (!cups(set, out, sizeof out, 3)) {
		const char *at = strstr(out, "destination: ");
		if (at) SDL_snprintf(fallback, cap, "%.*s", (int)strcspn(at + 13, "\r\n"), at + 13);
	}
	const char *const all[] = {"lpstat", "-e", NULL};
	int n = 0;
	int status = cups(all, out, sizeof out, seconds);
	if (status) return status == -2 ? -2 : -1; /* no CUPS, or not known: neither is "none" */
	for (const char *at = out; *at && n < PRINTERS;) {
		size_t len = strcspn(at, " \t\r\n");
		if (len && len < 128) SDL_snprintf(names[n++], 128, "%.*s", (int)len, at);
		at += len;
		at += strcspn(at, "\n");
		if (*at) at++;
	}
	return n;
}

/* CUPS takes a PDF as it is. */
bool plat_print_file(const char *path, const char *printer, const char *media, const char *pages, char *error, size_t cap)
{
	const char *args[16] = {"lp"};
	char size[40];
	int n = 1;
	if (*printer) { args[n++] = "-d"; args[n++] = printer; }
	if (*media) { SDL_snprintf(size, sizeof size, "media=%s", media); args[n++] = "-o"; args[n++] = size; }
	args[n++] = "-o"; args[n++] = "fit-to-page"; /* a page larger than the paper is not cut off */
	if (*pages) { args[n++] = "-P"; args[n++] = pages; }
	args[n++] = "--";
	args[n++] = path;
	args[n] = NULL;
	char said[1024];
	int status = cups(args, said, sizeof said, 180);
	if (!status) return true;
	/* what lp itself says is the best account of what is wrong */
	const char *first = said + strspn(said, " \r\n");
	if (*first) SDL_snprintf(error, cap, "%.*s", (int)strcspn(first, "\r\n"), first);
	else SDL_strlcpy(error, status == -2 ? "the lp command (CUPS) is not installed" : status == -1 ? "the print server did not answer" : "lp failed without saying why", cap);
	return false;
}

#ifdef __APPLE__
static bool own_path(char *out, size_t cap) { uint32_t n = (uint32_t)cap; return !_NSGetExecutablePath(out, &n); }
#else
int plat_split(char **files, int n, char **opts, int nopts)
{
	(void)files; (void)opts; (void)nopts;
	fflush(NULL);
	for (int i = 1; i < n; i++) if (fork() == 0) return i;
	return 0;
}
#endif

/* The parent waits just long enough to learn whether a window came up, so
 * failures still reach the terminal, then exits and frees the shell. */
static int ready_fd = -1;
#define READY_ENV "PAGEMOTH_READY_FD"

void plat_slashes(char *path) { (void)path; } /* a backslash is part of a name */

void plat_init(void)
{
	/* the far side of a relaunching plat_detach() */
	const char *fd = getenv(READY_ENV);
	if (!fd) return;
	ready_fd = atoi(fd);
	if (ready_fd < 3 || fcntl(ready_fd, F_SETFD, FD_CLOEXEC)) ready_fd = -1;
	unsetenv(READY_ENV);
}

bool plat_detach(char **opts, int nopts, char **files, int nfiles)
{
	int fds[2];
#ifdef __APPLE__
	/* Started from Finder or the Dock: forking would lose the open-file events. */
	if (!isatty(STDERR_FILENO)) return false;
#endif
	if (pipe(fds)) return false;
	fflush(NULL);
	pid_t pid = fork();
	if (pid < 0) { close(fds[0]); close(fds[1]); return false; }
	if (pid > 0) {
		close(fds[1]);
		char msg[512]; size_t n = 0; ssize_t r;
		while (n < sizeof msg - 1 && ((r = read(fds[0], msg + n, sizeof msg - 1 - n)) > 0 || (r < 0 && errno == EINTR)))
			if (r > 0) n += (size_t)r;
		msg[n] = 0;
		if (n && msg[0] == '+') _exit(0);
		if (n) { fprintf(stderr, "pagemoth: %s\n", msg + 1); _exit(1); }
		int st; waitpid(pid, &st, 0); /* closed without a word: it crashed on startup */
		fprintf(stderr, "pagemoth: failed to start\n");
		_exit(1);
	}
	close(fds[0]);
	setsid();
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	ready_fd = fds[1];
	int null = open("/dev/null", O_RDWR);
	if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); if (null > 2) close(null); }
#ifdef __APPLE__
	/* Apple's frameworks do not work in a forked child: start afresh. */
	char exe[PATH_CAP], num[16];
	if (own_path(exe, sizeof exe)) {
		SDL_snprintf(num, sizeof num, "%d", fds[1]);
		setenv(READY_ENV, num, 1);
		fcntl(fds[1], F_SETFD, 0);
		execv(exe, (char *const *)own_args(exe, "--foreground", opts, nopts, files, nfiles));
	}
	plat_ready("cannot start again in the background");
	_exit(1);
#else
	(void)opts; (void)nopts; (void)files; (void)nfiles;
	return true;
#endif
}

void plat_ready(const char *error)
{
	if (ready_fd < 0) { if (error) fprintf(stderr, "pagemoth: %s\n", error); return; }
	char msg[512];
	int n = SDL_snprintf(msg, sizeof msg, "%c%s", error ? '-' : '+', error ? error : "");
	ssize_t r = write(ready_fd, msg, (size_t)MIN(n, (int)sizeof msg - 1));
	(void)r;
	close(ready_fd);
	ready_fd = -1;
}

static bool gtk_ini_dark(const char *ver, bool *dark)
{
	char path[PATH_CAP], line[512];
	const char *base = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (base && *base) SDL_snprintf(path, sizeof path, "%s/gtk-%s/settings.ini", base, ver);
	else SDL_snprintf(path, sizeof path, "%s/.config/gtk-%s/settings.ini", home ? home : "", ver);
	FILE *f = fopen(path, "r");
	if (!f) return false;
	bool found = false;
	while (fgets(line, sizeof line, f)) {
		char *eq = strchr(line, '=');
		if (!eq) continue;
		if (strstr(line, "gtk-application-prefer-dark-theme")) {
			*dark = strpbrk(eq, "1tT") != NULL;
			found = true;
			break;
		}
		if (strstr(line, "gtk-theme-name")) { *dark = SDL_strcasestr(eq, "dark") != NULL; found = true; }
	}
	fclose(f);
	return found;
}

bool plat_guess_dark(bool *dark)
{
	const char *t = getenv("GTK_THEME");
	if (t && *t) { *dark = SDL_strcasestr(t, "dark") != NULL; return true; }
	return gtk_ini_dark("4.0", dark) || gtk_ini_dark("3.0", dark);
}

static bool scan(char *path, size_t len, int depth, ScanFn fn, void *user)
{
	DIR *dir = opendir(path);
	if (!dir) return true;
	bool go = true;
	struct dirent *e;
	while (go && (e = readdir(dir))) {
		size_t n = strlen(e->d_name);
		if (e->d_name[0] == '.' || len + n + 2 > PATH_CAP) continue;
		path[len] = '/';
		memcpy(path + len + 1, e->d_name, n + 1);
		bool is_dir = e->d_type == DT_DIR, is_file = e->d_type == DT_REG;
		if (e->d_type == DT_UNKNOWN || (e->d_type == DT_LNK && (depth <= 1 || n > 4))) {
			struct stat st;
			if (stat(path, &st)) continue;
			is_file = S_ISREG(st.st_mode);
			/* never follow linked directories while descending: they can loop */
			is_dir = S_ISDIR(st.st_mode) && (e->d_type != DT_LNK || depth <= 1);
		}
		if (is_dir) {
			go = fn(user, path, true);
			if (go && depth > 1 && !skip_dir(e->d_name)) go = scan(path, len + 1 + n, depth - 1, fn, user);
		} else if (is_file) {
			go = fn(user, path, false);
		}
	}
	path[len] = 0;
	closedir(dir);
	return go;
}

#endif

void plat_scan(const char *root, int depth, ScanFn fn, void *user)
{
	char path[PATH_CAP];
	size_t n = SDL_strlcpy(path, root, sizeof path);
	if (n >= sizeof path) return;
	while (n > 1 && path[n - 1] == '/') path[--n] = 0;
	if (n == 1 && path[0] == '/') n = 0;
	if (!n) { path[0] = '/'; path[1] = 0; }
	scan(path, n, depth, fn, user);
}

#ifdef _WIN32
typedef SOCKET sock_t;
#define NO_SOCK INVALID_SOCKET
#define SEND_QUIETLY 0

static bool sockets_start(void)
{
	static bool started;
	WSADATA data;
	if (!started) started = !WSAStartup(MAKEWORD(2, 2), &data);
	return started;
}
static sock_t new_socket(void) { return socket(AF_UNIX, SOCK_STREAM, 0); }
static void close_socket(sock_t fd) { closesocket(fd); }
static void set_timeout(sock_t fd, int ms)
{
	DWORD t = (DWORD)ms;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&t, sizeof t);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&t, sizeof t);
}
/* %LOCALAPPDATA% is the user's alone, and so is what is made in it. */
static bool same_user(sock_t fd) { (void)fd; return true; }
static void socket_dir(char *out, size_t cap)
{
	plat_dir("XDG_STATE_HOME", ".local/state", out, cap);
	plat_mkdirs(out);
}
static int bind_private(sock_t fd, const struct sockaddr_un *at) { return bind(fd, (const struct sockaddr *)at, sizeof *at); }
/* A socket is a reparse point: anything else at the path is left alone. */
static uint64_t file_id(const char *path)
{
	WIN32_FILE_ATTRIBUTE_DATA a;
	if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return 0;
	return (uint64_t)a.ftCreationTime.dwHighDateTime << 32 | a.ftCreationTime.dwLowDateTime;
}
static void remove_stale(const char *path)
{
	DWORD a = GetFileAttributesA(path);
	if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT)) DeleteFileA(path);
}
#else
typedef int sock_t;
#define NO_SOCK (-1)
#ifdef MSG_NOSIGNAL
#define SEND_QUIETLY MSG_NOSIGNAL
#else
#define SEND_QUIETLY 0
#endif

static bool sockets_start(void) { return true; }
static sock_t new_socket(void)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
	int on = 1;
	if (fd >= 0) setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
	return fd;
}
static void close_socket(sock_t fd) { close(fd); }
static void set_timeout(sock_t fd, int ms)
{
	struct timeval t = {ms / 1000, ms % 1000 * 1000};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
}
static bool same_user(sock_t fd)
{
#ifdef __linux__
	struct { pid_t pid; uid_t uid; gid_t gid; } who;
	socklen_t n = sizeof who;
	return !getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &n) && who.uid == getuid();
#else
	uid_t uid;
	gid_t gid;
	return !getpeereid(fd, &uid, &gid) && uid == getuid();
#endif
}
static void socket_dir(char *out, size_t cap)
{
	const char *run = getenv("XDG_RUNTIME_DIR");
	if (run && run[0] == '/') SDL_snprintf(out, cap, "%s/" APP_NAME, run);
	else plat_dir("XDG_STATE_HOME", ".local/state", out, cap);
	plat_mkdirs(out);
	chmod(out, 0700);
}
static int bind_private(sock_t fd, const struct sockaddr_un *at)
{
	mode_t was = umask(0177);
	int failed = bind(fd, (const struct sockaddr *)at, sizeof *at);
	umask(was);
	return failed;
}
static uint64_t file_id(const char *path)
{
	struct stat st;
	return lstat(path, &st) ? 0 : (uint64_t)st.st_ino;
}
static void remove_stale(const char *path)
{
	struct stat st;
	if (!lstat(path, &st) && S_ISSOCK(st.st_mode)) unlink(path);
}
#endif

/* ---- the socket a running window is driven through ---- */

static struct {
	SDL_Thread *thread;
	SDL_AtomicInt stop, done;
	sock_t fd;
	uint64_t made; /* which file is ours at the path */
	char path[108];
	void (*got)(intptr_t, const char *);
} server = {.fd = NO_SOCK};

/* In a directory of the user's alone; PAGEMOTH_SOCKET names another place. */
static bool socket_address(struct sockaddr_un *to)
{
	char path[PATH_CAP];
	const char *set = getenv("PAGEMOTH_SOCKET");
	if (set && *set) SDL_strlcpy(path, set, sizeof path);
	else {
		socket_dir(path, sizeof path);
		SDL_strlcat(path, "/control.sock", sizeof path);
	}
	memset(to, 0, sizeof *to);
	to->sun_family = AF_UNIX;
	return strlen(path) < sizeof to->sun_path && SDL_strlcpy(to->sun_path, path, sizeof to->sun_path);
}

static sock_t reach(const struct sockaddr_un *to)
{
	sock_t fd = new_socket();
	if (fd == NO_SOCK) return NO_SOCK;
	if (connect(fd, (const struct sockaddr *)to, sizeof *to) || !same_user(fd)) { close_socket(fd); return NO_SOCK; }
	return fd;
}

static bool send_all(sock_t fd, const char *s, size_t n)
{
	while (n) {
		int k = (int)send(fd, s, (int)MIN(n, 1 << 16), SEND_QUIETLY);
		if (k <= 0) return false;
		s += k; n -= (size_t)k;
	}
	return true;
}

/* Up to the newline, which is left out. The length, or -1. */
static int receive_line(sock_t fd, char *out, size_t cap)
{
	size_t n = 0;
	while (n + 1 < cap) {
		int k = (int)recv(fd, out + n, (int)(cap - 1 - n), 0);
		if (k <= 0) return -1;
		char *end = memchr(out + n, '\n', (size_t)k);
		n += (size_t)k;
		if (end) { *end = 0; return (int)(end - out); }
	}
	return -1;
}

static int SDLCALL listen_for(void *unused)
{
	(void)unused;
	while (!SDL_GetAtomicInt(&server.stop)) {
		sock_t c = accept(server.fd, NULL, NULL);
		if (c == NO_SOCK) { SDL_Delay(100); continue; }
		set_timeout(c, 2000); /* nobody holds the window up */
		static char line[REMOTE_LINE];
		if (!SDL_GetAtomicInt(&server.stop) && same_user(c) && receive_line(c, line, sizeof line) >= 0) server.got((intptr_t)c, line);
		else close_socket(c);
	}
	SDL_SetAtomicInt(&server.done, 1);
	return 0;
}

bool plat_serve(void (*got)(intptr_t conn, const char *line))
{
	struct sockaddr_un at;
	if (!sockets_start() || !socket_address(&at)) return false;
	/* two windows starting together must not take each other's for a stale one */
	char lock[sizeof at.sun_path + 8];
	SDL_snprintf(lock, sizeof lock, "%s.lock", at.sun_path);
	int held = plat_lock(lock);
	sock_t fd = NO_SOCK, other = reach(&at);
	if (other != NO_SOCK) close_socket(other); /* a window has it */
	else {
		remove_stale(at.sun_path);
		fd = new_socket();
		if (fd != NO_SOCK && (bind_private(fd, &at) || listen(fd, 8))) { close_socket(fd); fd = NO_SOCK; }
		if (fd != NO_SOCK) server.made = file_id(at.sun_path);
	}
	plat_unlock(held);
	if (fd == NO_SOCK) return false;
	server.fd = fd;
	server.got = got;
	SDL_strlcpy(server.path, at.sun_path, sizeof server.path);
	SDL_SetAtomicInt(&server.stop, 0);
	SDL_SetAtomicInt(&server.done, 0);
	server.thread = SDL_CreateThread(listen_for, "remote", NULL);
	if (!server.thread) { plat_serve_stop(); return false; }
	return true;
}

void plat_reply(intptr_t conn, const char *text)
{
	sock_t c = (sock_t)conn;
	if (text && send_all(c, text, strlen(text))) send_all(c, "\n", 1);
	close_socket(c);
}

void plat_serve_stop(void)
{
	if (server.fd == NO_SOCK) return;
	SDL_SetAtomicInt(&server.stop, 1);
	/* A connection wakes the thread, if the path still leads to us: it may have
	 * been removed or taken, so it is not waited for without end. */
	struct sockaddr_un at;
	bool ours = socket_address(&at) && file_id(server.path) == server.made;
	if (ours) {
		sock_t wake = reach(&at);
		if (wake != NO_SOCK) close_socket(wake);
	}
	if (server.thread) {
		for (int i = 0; ours && i < 100 && !SDL_GetAtomicInt(&server.done); i++) SDL_Delay(10);
		if (SDL_GetAtomicInt(&server.done)) SDL_WaitThread(server.thread, NULL);
		else SDL_DetachThread(server.thread); /* it ends with the program */
	}
	server.thread = NULL;
	close_socket(server.fd);
	server.fd = NO_SOCK;
	if (ours) remove_stale(server.path);
}

char *plat_ask(const char *request)
{
	struct sockaddr_un at;
	if (!sockets_start() || !socket_address(&at)) return NULL;
	sock_t fd = reach(&at);
	if (fd == NO_SOCK) return NULL;
	set_timeout(fd, 10000);
	char *out = NULL;
	if (send_all(fd, request, strlen(request)) && send_all(fd, "\n", 1)) {
		/* as long as it is: a selection may be a whole book */
		size_t cap = 1 << 16, n = 0;
		out = xrealloc(NULL, cap);
		for (;;) {
			if (n + 1 == cap) {
				if (cap >= 1 << 28) break;
				out = xrealloc(out, cap *= 2);
			}
			int k = (int)recv(fd, out + n, (int)(cap - 1 - n), 0);
			if (k <= 0) break;
			char *end = memchr(out + n, '\n', (size_t)k);
			n += (size_t)k;
			if (end) { *end = 0; goto answered; }
		}
		free(out);
		out = NULL;
	answered:;
	}
	close_socket(fd);
	return out;
}
