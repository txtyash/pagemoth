/* The few places that talk to the operating system directly (POSIX). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "pagemoth.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

void plat_dir(const char *xdg_var, const char *fallback, char *out, size_t cap)
{
	const char *base = getenv(xdg_var), *home = getenv("HOME");
	if (base && base[0] == '/') SDL_snprintf(out, cap, "%s/" APP_NAME, base);
	else SDL_snprintf(out, cap, "%s/%s/" APP_NAME, home ? home : "/tmp", fallback);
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

int plat_split(int n)
{
	fflush(NULL);
	for (int i = 1; i < n; i++) if (fork() == 0) return i;
	return 0;
}

/* The parent waits just long enough to learn whether a window came up, so
 * failures still reach the terminal, then exits and frees the shell. */
static int ready_fd = -1;

bool plat_detach(void)
{
	int fds[2];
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
	return true;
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

static bool skip_dir(const char *n)
{
	static const char *const names[] = {"node_modules", "target", "__pycache__", "vendor", "build", "dist", "venv", "result", "snap", "lost+found"};
	if (n[0] == '.') return true;
	for (int i = 0; i < COUNT(names); i++) if (!strcmp(n, names[i])) return true;
	return false;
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
