/*
 * dcinstall - gets, builds and installs the dc programs
 * SPDX-License-Identifier: MIT
 *
 * A list of the programs on the terminal. git, make and the compiler do the
 * work in child processes, so the screen never waits for them:
 *   - a scan of each program looks at its directory, its server and what is
 *     installed, and sends a struct info through a pipe
 *   - a job, one at a time, gets and builds a program; its output is the log
 * The scripts are in this program itself, so they are only written to a file and
 * copied from there.
 * Only "make install", the copying of a script, and what removes a program, is run with sudo, and only if
 * the target needs it. sudo asks for the password by itself: it never goes
 * through this program.
 */
#include <ctype.h>
#include <ftw.h>
#include <getopt.h>
#include <langinfo.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <wchar.h>

#define DCKIT_IMPLEMENTATION
#include "dckit.h"

#define VERSION "0.13.0"
#define SERVER "https://github.com/SkrDotMe"
#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))

/* Something from outside: a header to build with, or a program to run with. */
struct need { const char *what, *header, *tool, *apt, *dnf; };
static const struct need openssl = { "OpenSSL files", "openssl/ssl.h", NULL, "libssl-dev", "openssl-devel" },
	curl = { "curl, to get the data", NULL, "curl", "curl", "curl" };

/* The scripts are in the program, so that they are at hand without a source. */
#define SCRIPT(name) \
	__asm__(".pushsection .rodata\n" #name "_text: .incbin \"scripts/" #name "\"\n" \
	        ".byte 0\n.popsection\n"); \
	extern const char name##_text[] __asm__(#name "_text")
SCRIPT(dcsync);

enum { SELF = 5 }; /* dcinstall itself in the list */
static const struct program {
	const char *name, *what, *note;
	const struct need *need;
	const char *script; /* its text, if it is one */
} progs[] = {
	{ "dcamp", "Music player: MP3, Opus, Vorbis, FLAC, playlists and visualizers", NULL, NULL, NULL },
	{ "dcboard", "Task board with a clock: columns, estimates, weeks and reports", NULL, NULL, NULL },
	{ "dcdocker", "Docker: containers, images, logs, shells and live statistics", NULL, NULL, NULL },
	{ "dcedit", "Text editor in the style of MS-DOS Edit, with today's keys", NULL, NULL, NULL },
	{ "dcfolio", "Cryptocurrency prices, charts, holdings and price alerts", NULL, &openssl, NULL },
	[SELF] = { "dcinstall", "This program, and the themes that the dc programs share", NULL, NULL, NULL },
	{ "dcjson", "JSON viewer that opens large files at once: tree, search, copy", NULL, NULL, NULL },
	{ "dcmon", "System monitor: processor, memory, GPU, network and disks", NULL, NULL, NULL },
	{ "dcnotes", "Markdown notes with links and tags, also for Obsidian vaults", NULL, NULL, NULL },
	{ "dcos", "The other dc programs in one window, with your files beside them", NULL, NULL, NULL },
	{ "dcprobe", "Network traffic: which program talks with whom, in plain words",
	  "Needs root rights when it watches the network", NULL, NULL },
	{ "dcrss", "RSS and Atom reader that loads full articles from the web", NULL, &openssl, NULL },
	{ "dcsaver", "Screensaver: host name, text or a clock in animated themes", NULL, NULL, NULL },
	{ "dctop", "Processes by program on a timeline that can be rewound", NULL, NULL, NULL },
	{ "dcwar", "Statistics on Russia's war of aggression against Ukraine", NULL, &curl, NULL },
	{ "dczen", "Focus timer: a large clock, work and breaks, and the weeks", NULL, NULL, NULL },
	/* The scripts, under a heading of their own. */
	{ "dcsync", "Keeps the data of dcboard, dcfolio, dcnotes and dcrss the same everywhere",
	  "Begin with: dcsync --setup SERVER. Enter shows how to use it", NULL, dcsync_text },
};
#define N LEN(progs)
#define SCRIPTS (N - 1) /* the first of the scripts, which are the last in the list */
#define MAX_FAR 4

enum { NOTHING, CLONE, OTHER, INSIDE };     /* what is in the directory; INSIDE: a script */
enum { UNASKED, ASKED, NO_ANSWER };         /* the server */
enum { GET = 1, INSTALL, COPY, REMOVE };    /* what is wanted; COPY: install as it is */
enum { IDLE, WAITING, RUNNING, FAILED };    /* the last job */
enum { GETTING, BUILDING, INSTALLING, REMOVING }; /* what the job is doing */
enum { TO_BUILD = 1, TO_RUN };              /* what cannot be done, as something is missing */

enum { PLACES = 4 }; /* where a program may keep what is its own */

struct info {
	int here, built, installed, same; /* same: the built one is installed */
	int asked, newer, ahead, missing;
	char version[24], date[12], next[24], next_date[12];
	char inst_version[24], inst_date[12];
	char branch[64], why[160];
	int unreadable, kit; /* kit: its dckit.h is not that of dcinstall */
	/* In bytes; counted last, as it may take a while. */
	int measured;
	int64_t source_size, inst_size, data_size[PLACES];
	/* Each server, only for the list. */
	int nfar;
	struct far { int asked, newer, ahead; char name[32], why[120]; } far[MAX_FAR];
};
_Static_assert(sizeof(struct info) <= PIPE_BUF, "does not go through a pipe whole");

static struct state {
	struct info i;
	int known, marked, want, job, sudo;
	int again; /* something changed during the scan */
	pid_t scan;
	int fd;
} st[N];
static int listing;   /* the list and not the screen */
static int measuring; /* the sizes are wanted */

static char dir[PATH_MAX - 64], prefix[1024], server[512], own[PATH_MAX];
static char *const env_reset[] = { "GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE",
	"MAKEFLAGS", "MAKELEVEL", "MFLAGS", "DESTDIR", "PREFIX" };
/* Shared with the job: what it is doing, and if the server has answered. */
static volatile int *phase, *answered;

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

__attribute__((format(printf, 3, 4)))
static int fmt(char *out, size_t size, const char *f, ...)
{
	va_list ap;
	int n;
	va_start(ap, f);
	n = vsnprintf(out, size, f, ap);
	va_end(ap);
	return n >= 0 && (size_t)n < size;
}

/* -------------------------------------------------------------- processes */

static sigset_t wait_mask;

/* A child begins with the signals as they were. */
static void child_signals(void)
{
	static const int all[] = { SIGWINCH, SIGTSTP, SIGINT, SIGTERM, SIGHUP,
		SIGQUIT, SIGPIPE, SIGSEGV, SIGBUS, SIGABRT, SIGFPE };
	sigset_t none;
	for (int i = 0; i < LEN(all); i++)
		signal(all[i], SIG_DFL);
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
}

static int wait_for(pid_t pid)
{
	int s;
	while (waitpid(pid, &s, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(s) ? WEXITSTATUS(s) : -1;
}

static int64_t now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Runs a program and keeps the beginning of what it says, the errors as well if
 * errors is set. Returns its status, or -1 also when it takes too long. */
static int capture(char *const argv[], char *buf, size_t size, int errors, int seconds)
{
	int64_t end = now_ms() + seconds * 1000;
	size_t n = 0;
	int fd[2], late = 0, status;
	pid_t pid;

	*buf = 0;
	if (pipe2(fd, O_CLOEXEC))
		return -1;
	pid = fork();
	if (!pid) {
		int null = open("/dev/null", O_RDWR);
		dup2(null, 0);
		dup2(fd[1], 1);
		dup2(errors ? fd[1] : null, 2);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(fd[1]);
	while (pid > 0) {
		struct pollfd p = { fd[0], POLLIN, 0 };
		char b[4096];
		int64_t left = end - now_ms();
		ssize_t r;
		if (left <= 0 || !poll(&p, 1, (int)left)) {
			late = 1;
			kill(pid, SIGTERM);
			break;
		}
		r = read(fd[0], b, sizeof b);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		r = r < (ssize_t)(size - 1 - n) ? r : (ssize_t)(size - 1 - n);
		memcpy(buf + n, b, (size_t)r);
		n += (size_t)r;
		buf[n] = 0;
	}
	close(fd[0]);
	if (pid < 0)
		return -1;
	status = wait_for(pid);
	return late ? -1 : status;
}

/* Only the first line, without what could disturb the screen. */
static void first_line(char *out, size_t size, const char *s)
{
	size_t n = 0;
	for (; *s && *s != '\n' && n + 1 < size; s++)
		if ((unsigned char)*s >= 32 && *s != 127)
			out[n++] = *s;
	out[n] = 0;
}

/* What went wrong, from the messages of git. */
static void reason(char *out, size_t size, const char *s)
{
	const char *f = strstr(s, "fatal: ");
	s = f ? f + 7 : s;
	/* The address is known already, and it would take all the room. */
	if (!strncmp(s, "unable to access '", 18) && (f = strstr(s, "': ")))
		s = f + 3;
	first_line(out, size, s);
	if (!*out)
		fmt(out, size, "no answer");
}

/* --------------------------------------------------------- what is needed */

static int in_path(const char *name)
{
	const char *path = getenv("PATH");
	char b[PATH_MAX];
	while (path && *path) {
		int n = (int)strcspn(path, ":");
		if (fmt(b, sizeof b, "%.*s/%s", n, path, name) && !access(b, X_OK))
			return 1;
		path += n + (path[n] == ':');
	}
	return 0;
}

/* Is something missing that the program needs? */
static int missing(int p)
{
	const struct need *n = progs[p].need;
	char *cc = getenv("CC"), *flags = getenv("CFLAGS"), *more = getenv("CPPFLAGS"), b[256];

	if (!n)
		return 0;
	if (n->tool)
		return in_path(n->tool) ? 0 : TO_RUN;
	/* With flags of the user the compiler may find it where this does not. */
	if ((flags && *flags) || (more && *more))
		return 0;
	char *argv[] = { cc && *cc ? cc : "cc", "-E", "-include", (char *)n->header, "-xc", "/dev/null", NULL };
	return capture(argv, b, sizeof b, 0, 10) == 1 ? TO_BUILD : 0;
}

/* The command that installs a package. */
static const char *command_for(const char *apt, const char *dnf)
{
	static char b[160];
	if (in_path("apt-get"))
		fmt(b, sizeof b, "sudo apt install %s", apt);
	else if (in_path("dnf"))
		fmt(b, sizeof b, "sudo dnf install %s", dnf);
	else
		fmt(b, sizeof b, "install %s (its name in Debian) or %s (in Fedora)", apt, dnf);
	return b;
}

/* Nothing can be built without these. */
static const char *missing_tool(void)
{
	const char *cc = getenv("CC");
	return !in_path("git") ? "git" : !in_path("make") ? "make" :
	       !(cc && *cc) && !in_path("cc") ? "a C compiler" : NULL;
}
#define TOOLS command_for("git build-essential", "git gcc make")

/* --------------------------------------------------------------- programs */

/* The directory of a program. Some had another name before, and the directory may
 * still have it. */
static void place(int p, char *out, size_t size)
{
	static const char *const was[][2] = { { "dcfolio", "dctick" }, { "dcinstall", "dckit" } };
	const char *x = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	char old[PATH_MAX];

	if (progs[p].script) { /* where it is written to be installed */
		int given = x && *x == '/';
		fmt(out, size, "%s%s/dcinstall", given ? x : home ? home : "", given ? "" : "/.cache");
		return;
	}
	fmt(out, size, "%s/%s", dir, progs[p].name);
	if (!access(out, F_OK))
		return;
	for (int i = 0; i < LEN(was); i++) {
		fmt(old, sizeof old, "%s/%s/.git", dir, was[i][1]);
		if (!strcmp(progs[p].name, was[i][0]) && !access(old, F_OK))
			fmt(out, size, "%s/%s", dir, was[i][1]);
	}
}

/* The first number that looks like a version. */
static void find_version(char *out, size_t size, const char *s)
{
	size_t n = 0;
	*out = 0;
	while (*s && !(isdigit((unsigned char)*s) &&
	       s[strspn(s, "0123456789")] == '.'))
		s++;
	while (n + 1 < size && (isalnum((unsigned char)s[n]) || (s[n] && strchr(".-+", s[n])))) {
		out[n] = s[n];
		n++;
	}
	out[n] = 0;
}

/* The version and the date of a commit. */
static void look_at(char *at, char *ref, char *version, size_t vsize, char *date, size_t dsize)
{
	char b[4096], *line = b;
	char *grep[] = { "git", "-C", at, "grep", "-hE",
		"^(#define[[:space:]]+[A-Z_]*VERSION[[:space:]]+\"[0-9]|VERSION[[:space:]]*[:?]?=[[:space:]]*[0-9])",
		ref, "--", ":(glob)Makefile", ":(glob)*.[ch]", ":(glob)src/*.[ch]", NULL };
	char *log[] = { "git", "-C", at, "log", "-1", "--format=%cs", ref, "--", NULL };

	capture(grep, b, sizeof b, 0, 10);
	while (line && strstr(line, "DCKIT_VERSION") == line + 8) {
		line = strchr(line, '\n');
		line += !!line;
	}
	find_version(version, vsize, line ? line : "");
	capture(log, b, sizeof b, 0, 10);
	first_line(date, dsize, b);
}

/* The remote to ask: the one on the chosen server, or origin, or the first. */
static int find_remote(char *at, char *out, size_t size)
{
	char b[4096], *save = NULL;
	char *argv[] = { "git", "-C", at, "remote", "-v", NULL };
	int best = 0;

	*out = 0;
	capture(argv, b, sizeof b, 0, 10);
	for (char *l = strtok_r(b, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		char *url = strchr(l, '\t');
		size_t n = strlen(server);
		int good;
		if (!url)
			continue;
		*url++ = 0;
		good = !strncmp(url, server, n) && (url[n] == '/' || url[n] == ' ') ? 3 :
		       !strcmp(l, "origin") ? 2 : 1;
		if (good > best && *l != '-') {
			best = good;
			fmt(out, size, "%s", l);
		}
	}
	return best;
}

static int same_files(const char *a, const char *b)
{
	char x[16384], y[16384];
	FILE *f = fopen(a, "re"), *g = fopen(b, "re");
	int same = f && g;
	size_t n;
	while (same) {
		n = fread(x, 1, sizeof x, f);
		same = n == fread(y, 1, sizeof y, g) && !memcmp(x, y, n);
		if (!n)
			break;
	}
	if (f)
		fclose(f);
	if (g)
		fclose(g);
	return same;
}

static void find_built(int p, const char *at, char *out, size_t size)
{
	fmt(out, size, "%s/%s", at, progs[p].name);
	if (access(out, X_OK))
		fmt(out, size, "%s/build/%s", at, progs[p].name);
}

/* Is a file the same as the script? */
static int same_script(int p, const char *path)
{
	size_t len;
	char *text = dk_read(path, &len, NULL);
	int same = text && len == strlen(progs[p].script) && !memcmp(text, progs[p].script, len);
	free(text);
	return same;
}

static void look_installed(int p, char *at, struct info *i)
{
	char bin[PATH_MAX], made[PATH_MAX + 64], b[1024];
	char *ask[] = { bin, "--version", NULL };
	struct stat s;
	struct tm t;

	i->installed = i->same = 0;
	*i->inst_version = *i->inst_date = 0;
	fmt(bin, sizeof bin, "%s/bin/%s", prefix, progs[p].name);
	if (stat(bin, &s) || !S_ISREG(s.st_mode))
		return;
	i->installed = 1;
	if (localtime_r(&s.st_mtime, &t))
		strftime(i->inst_date, sizeof i->inst_date, "%Y-%m-%d", &t);
	if (!capture(ask, b, sizeof b, 0, 3))
		find_version(i->inst_version, sizeof i->inst_version, b);
	if (progs[p].script) {
		i->same = same_script(p, bin);
		return;
	}
	find_built(p, at, made, sizeof made);
	i->same = same_files(bin, made);
}

/* Are two files the same but for the line ends? Git on Windows may have changed
 * those. Returns -1 if one cannot be read. */
static int same_text(const char *a, const char *b)
{
	FILE *f = fopen(a, "re"), *g = fopen(b, "re");
	int x = 0, y = 0, ok = f && g;

	while (ok && x == y && x != EOF) {
		while ((x = getc(f)) == '\r')
			;
		while ((y = getc(g)) == '\r')
			;
	}
	ok = ok && !ferror(f) && !ferror(g) ? x == y : -1;
	if (f)
		fclose(f);
	if (g)
		fclose(g);
	return ok;
}

/* The copy of dckit.h that a program has; returns 0 if it has none. */
static int kit_of(int p, char *out, size_t size)
{
	static const char *const place_of[] = { "", "/src" };
	char at[PATH_MAX];

	place(p, at, sizeof at);
	for (int i = 0; strcmp(progs[p].name, "dcinstall") && i < LEN(place_of); i++)
		if (fmt(out, size, "%s%s/dckit.h", at, place_of[i]) && !access(out, F_OK))
			return 1;
	return 0;
}

/* The dckit.h that the others are copies of. */
static void first_kit(char *out, size_t size)
{
	char at[PATH_MAX];
	int p = 0;
	while (strcmp(progs[p].name, "dcinstall"))
		p++;
	place(p, at, sizeof at);
	fmt(out, size, "%s/dckit.h", at);
}

static int other_kit(int p)
{
	char a[PATH_MAX], b[PATH_MAX];
	first_kit(a, sizeof a);
	return kit_of(p, b, sizeof b) && !same_text(a, b);
}

/* Copies dckit.h from here to the programs. Returns what dcinstall ends with. */
static int sync_kits(void)
{
	char from[PATH_MAX], to[PATH_MAX], *text;
	size_t len;
	int bad = 0;

	first_kit(from, sizeof from);
	text = dk_read(from, &len, NULL);
	if (!text || !len) {
		fprintf(stderr, "dcinstall: %s: %s\n", from, text ? "empty" : strerror(errno));
		free(text);
		return 1;
	}
	for (int p = 0; p < N; p++) {
		FILE *f;
		int failed;
		if (!kit_of(p, to, sizeof to))
			continue;
		if (same_text(from, to) == 1) {
			printf("same     %s\n", to);
			continue;
		}
		f = fopen(to, "we");
		failed = !f || fwrite(text, 1, len, f) != len;
		if (f && fclose(f))
			failed = 1;
		if (failed)
			fprintf(stderr, "dcinstall: %s: %s\n", to, strerror(errno));
		else
			printf("updated  %s\n", to);
		bad |= failed;
	}
	free(text);
	return bad;
}

/* Every server of a program. The newest that is found is the newest. */
static void scan_servers(char *at, int ask, struct info *i)
{
	char all[2048], b[4096], ref[96], range[128], spec[160], *save = NULL;
	char *remotes[] = { "git", "-C", at, "remote", NULL };

	capture(remotes, all, sizeof all, 0, 10);
	for (char *name = strtok_r(all, "\n", &save); name && i->nfar < MAX_FAR;
	     name = strtok_r(NULL, "\n", &save)) {
		struct far *f = &i->far[i->nfar];
		char *fetch[] = { "git", "-C", at, "fetch", "-q", name, spec, NULL };
		char *count[] = { "git", "-C", at, "rev-list", "--count", "--left-right", range, "--", NULL };
		if (*name == '-' || !fmt(f->name, sizeof f->name, "%s", name))
			continue;
		i->nfar++;
		fmt(ref, sizeof ref, "refs/remotes/%s/main", name);
		fmt(range, sizeof range, "HEAD...%s", ref);
		fmt(spec, sizeof spec, "+refs/heads/main:%s", ref);
		if (ask) {
			f->asked = ASKED;
			if (capture(fetch, b, sizeof b, 1, 30)) {
				f->asked = NO_ANSWER;
				reason(f->why, sizeof f->why, b);
			}
			if (i->asked != ASKED)
				i->asked = f->asked;
		}
		if (!capture(count, b, sizeof b, 0, 10))
			sscanf(b, "%d %d", &f->ahead, &f->newer);
		if (f->newer > i->newer) {
			i->newer = f->newer;
			look_at(at, ref, i->next, sizeof i->next, i->next_date, sizeof i->next_date);
		}
	}
}

/* No directory is as good as an empty one: git clones into both. */
static int is_empty(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *e;
	int n = 0;
	if (!d)
		return errno == ENOENT;
	while ((e = readdir(d)))
		n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
	closedir(d);
	return !n;
}

/* The directories where a program keeps its settings and other files. */
static int data_place(int p, int k, char *out, size_t size)
{
	static const char *const of[PLACES][2] = { { "XDG_DATA_HOME", ".local/share" },
		{ "XDG_CACHE_HOME", ".cache" }, { "XDG_STATE_HOME", ".local/state" }, { "XDG_CONFIG_HOME", ".config" } };
	const char *x = getenv(of[k][0]), *home = getenv("HOME"), *own_cache = getenv("DCWAR_CACHE");

	if (k == 1 && !strcmp(progs[p].name, "dcwar") && own_cache && *own_cache)
		return fmt(out, size, "%s", own_cache);
	if (x && *x == '/')
		return fmt(out, size, "%s/%s", x, progs[p].name);
	return home && *home == '/' && fmt(out, size, "%s/%s/%s", home, of[k][1], progs[p].name);
}

static int64_t counted;
static int count_file(const char *path, const struct stat *s, int type, struct FTW *f)
{
	(void)path;
	(void)f;
	if (type == FTW_F)
		counted += s->st_size;
	return 0;
}

/* The files of a directory, or one file, in bytes. Links are not followed. */
static int64_t size_of(const char *path)
{
	counted = 0;
	nftw(path, count_file, 16, FTW_PHYS | FTW_MOUNT);
	return counted;
}

static void measure(int p, char *at, struct info *i)
{
	char path[PATH_MAX];

	i->measured = 1;
	if (i->here == CLONE)
		i->source_size = size_of(at);
	if (i->installed && fmt(path, sizeof path, "%s/bin/%s", prefix, progs[p].name))
		i->inst_size = size_of(path);
	for (int k = 0; k < PLACES; k++)
		if (data_place(p, k, path, sizeof path))
			i->data_size[k] = size_of(path);
}

/* All about one program, sent to fd: at once what is here; then, if the server is
 * asked, the same with its answer; and at last with the sizes. */
static void scan(int p, int ask, int fd)
{
	char at[PATH_MAX], path[PATH_MAX + 64], b[4096], remote[64], ref[96], range[128], spec[160];
	char *head[] = { "git", "-C", at, "rev-parse", "--verify", "HEAD", NULL };
	char *branch[] = { "git", "-C", at, "symbolic-ref", "-q", "--short", "HEAD", NULL };
	char *fetch[] = { "git", "-C", at, "fetch", "-q", remote, spec, NULL };
	char *count[] = { "git", "-C", at, "rev-list", "--count", "--left-right", range, "--", NULL };
	char *fresh[] = { "make", "-C", at, "-q", NULL };
	struct info i;

	memset(&i, 0, sizeof i);
	place(p, at, sizeof at);
	look_installed(p, at, &i);
	i.missing = missing(p);
	if (progs[p].script) {
		const char *v = strstr(progs[p].script, "\nVERSION=");
		i.here = INSIDE;
		i.asked = ASKED;
		find_version(i.version, sizeof i.version, v ? v : "");
		/* One that is newer than this dcinstall is left alone. */
		if (i.installed && !i.same && strverscmp(i.inst_version, i.version) <= 0) {
			i.newer = 1;
			fmt(i.next, sizeof i.next, "%s", i.version);
		}
		goto send;
	}
	fmt(path, sizeof path, "%s/.git", at);
	if (access(path, F_OK)) {
		i.here = is_empty(at) ? NOTHING : OTHER;
		goto send;
	}
	i.here = CLONE;
	if (capture(head, b, sizeof b, 1, 10)) {
		i.asked = NO_ANSWER;
		i.unreadable = 1;
		reason(i.why, sizeof i.why, strstr(b, "single revision") ? "no commits" : b);
		goto send;
	}
	capture(branch, b, sizeof b, 0, 10);
	first_line(i.branch, sizeof i.branch, b);
	look_at(at, "HEAD", i.version, sizeof i.version, i.date, sizeof i.date);
	i.built = !capture(fresh, b, sizeof b, 0, 20);
	if (listing) {
		i.kit = other_kit(p);
		scan_servers(at, ask, &i);
		goto send;
	}
	if (!find_remote(at, remote, sizeof remote)) {
		i.asked = NO_ANSWER;
		fmt(i.why, sizeof i.why, "no server");
		goto send;
	}
	fmt(ref, sizeof ref, "refs/remotes/%s/main", remote);
	fmt(range, sizeof range, "HEAD...%s", ref);
	fmt(spec, sizeof spec, "+refs/heads/main:%s", ref);
	for (int round = 0;; round++) {
		if (!capture(count, b, sizeof b, 0, 10))
			sscanf(b, "%d %d", &i.ahead, &i.newer);
		if (i.newer)
			look_at(at, ref, i.next, sizeof i.next, i.next_date, sizeof i.next_date);
		if (round || !ask)
			break;
		if (write(fd, &i, sizeof i) != sizeof i)
			return;
		i.asked = ASKED;
		if (capture(fetch, b, sizeof b, 1, 30)) {
			i.asked = NO_ANSWER;
			reason(i.why, sizeof i.why, b);
		}
	}
send:
	if (listing && measuring)
		measure(p, at, &i);
	if (write(fd, &i, sizeof i) != sizeof i || listing || !measuring)
		return;
	measure(p, at, &i);
	if (write(fd, &i, sizeof i) != sizeof i)
		return;
}

static void start_scan(int p, int ask)
{
	int fd[2];
	st[p].again = st[p].scan != 0;
	if (st[p].scan || pipe2(fd, O_CLOEXEC))
		return;
	st[p].scan = fork();
	if (!st[p].scan) {
		child_signals();
		setsid();
		scan(p, ask, fd[1]);
		_exit(0);
	}
	close(fd[1]);
	if (st[p].scan < 0) {
		st[p].scan = 0;
		close(fd[0]);
		return;
	}
	st[p].fd = fd[0];
	if (ask)
		st[p].i.asked = UNASKED;
}

static void read_scan(int p)
{
	struct info i;
	ssize_t r = read(st[p].fd, &i, sizeof i);
	if (r < 0 && errno == EINTR)
		return;
	if (r == sizeof i) { /* less than PIPE_BUF, so always whole */
		if (!i.asked && i.here == CLONE) { /* not asked now: what is known */
			i.asked = st[p].i.asked;
			memcpy(i.why, st[p].i.why, sizeof i.why);
		}
		if (!i.measured) { /* the old ones until they are counted */
			i.source_size = st[p].i.source_size;
			i.inst_size = st[p].i.inst_size;
			memcpy(i.data_size, st[p].i.data_size, sizeof i.data_size);
		}
		st[p].i = i;
		st[p].known = 1;
		return;
	}
	close(st[p].fd);
	wait_for(st[p].scan);
	st[p].scan = 0;
	if (st[p].again)
		start_scan(p, 0);
}

static void stop_group(pid_t pid)
{
	if (kill(-pid, SIGTERM))
		kill(pid, SIGTERM);
}

static void scan_all(int ask)
{
	for (int p = 0; p < N; p++)
		start_scan(p, ask);
}

/* When a setting changes, nothing that was seen is true any more. */
static void scan_again(void)
{
	for (int p = 0; p < N; p++) {
		if (st[p].scan) {
			stop_group(st[p].scan);
			close(st[p].fd);
			wait_for(st[p].scan);
			st[p].scan = 0;
		}
		memset(&st[p].i, 0, sizeof st[p].i);
		st[p].known = st[p].job = st[p].again = 0;
	}
	scan_all(1);
}

/* Can files be made in PATH, or in the nearest directory that exists? */
static int can_write(const char *path)
{
	char b[PATH_MAX];
	fmt(b, sizeof b, "%s", path);
	while (access(b, F_OK)) {
		char *s = strrchr(b, '/');
		if (!s || s == b)
			return !access("/", W_OK);
		*s = 0;
	}
	return !access(b, W_OK);
}

static int needs_root(void)
{
	char a[PATH_MAX], b[PATH_MAX];
	fmt(a, sizeof a, "%s/bin", prefix);
	fmt(b, sizeof b, "%s/share", prefix);
	return !can_write(a) || !can_write(b);
}

/* -------------------------------------------------------------------- job */

static pid_t job;
static int job_p, job_what, job_fd = -1, stopped;

/* Runs a command in the job and shows it in the log. */
static int step(char *const argv[])
{
	pid_t pid;
	printf("$");
	for (int i = 0; argv[i]; i++)
		printf(" %s", argv[i]);
	printf("\n");
	fflush(stdout);
	pid = fork();
	if (!pid) {
		execvp(argv[0], argv);
		printf("%s: %s\n", argv[0], strerror(errno));
		fflush(stdout);
		_exit(127);
	}
	return pid < 0 ? -1 : wait_for(pid);
}

/* The command that removes a program: after 'sudo' in argv, which a user who has
 * the rights leaves out. The makefile knows about manuals and the like, but it may
 * not be here or not know how. */
struct removal { char at[PATH_MAX], pre[1100], bin[PATH_MAX], *argv[8]; };
static void how_to_remove(int p, struct removal *r)
{
	char *try[] = { "make", "-C", r->at, "-n", "uninstall", r->pre, NULL }, b[16384];
	char *make[] = { "sudo", "make", "-C", r->at, "uninstall", r->pre, NULL };
	char *rm[] = { "sudo", "rm", "-f", "--", r->bin, NULL };
	const char *home = getenv("HOME");

	place(p, r->at, sizeof r->at);
	fmt(r->pre, sizeof r->pre, "PREFIX=%s", prefix);
	fmt(r->bin, sizeof r->bin, "%s/bin/%s", prefix, progs[p].name);
	/* To ~/bin only the program was copied. */
	if (!(home && !strcmp(prefix, home)) && !capture(try, b, sizeof b, 0, 10) && strstr(b, r->bin))
		memcpy(r->argv, make, sizeof make);
	else
		memcpy(r->argv, rm, sizeof rm);
}

/* The command that installs what is built, after 'sudo' as above. A script has no
 * makefile. */
static void how_to_install(int p, struct removal *r)
{
	char *make[] = { "sudo", "make", "-C", r->at, "install", r->pre, NULL };
	char *copy[] = { "sudo", "install", "-Dm755", r->pre, r->bin, NULL };

	place(p, r->at, sizeof r->at);
	fmt(r->bin, sizeof r->bin, "%s/bin/%s", prefix, progs[p].name);
	if (progs[p].script) {
		fmt(r->pre, sizeof r->pre, "%s/%s", r->at, progs[p].name);
		memcpy(r->argv, copy, sizeof copy);
	} else {
		fmt(r->pre, sizeof r->pre, "PREFIX=%s", prefix);
		memcpy(r->argv, make, sizeof make);
	}
}

/* Writes a script to a file, and copies it from there. */
static int work_script(int p, int install)
{
	struct removal to;
	char path[PATH_MAX + 64], tmp[PATH_MAX + 80];
	size_t len = strlen(progs[p].script);
	FILE *f;
	int bad;

	*phase = BUILDING;
	place(p, path, sizeof path);
	for (char *c = path + 1; *c; c++)
		if (*c == '/') {
			*c = 0;
			mkdir(path, 0700);
			*c = '/';
		}
	mkdir(path, 0700);
	fmt(path + strlen(path), sizeof path - strlen(path), "/%s", progs[p].name);
	fmt(tmp, sizeof tmp, "%s.new", path);
	unlink(tmp);
	f = fopen(tmp, "wxe");
	bad = !f || fwrite(progs[p].script, 1, len, f) != len;
	bad |= f && (fchmod(fileno(f), 0755) != 0);
	bad |= f && fclose(f);
	if (bad || rename(tmp, path)) {
		printf("%s: %s\n", path, strerror(errno));
		return 1;
	}
	printf("%s is written to %s\n", progs[p].name, path);
	if (!install)
		return 0;
	*phase = INSTALLING;
	how_to_install(p, &to);
	return step(to.argv + 1) != 0;
}

static int work(int p, int what)
{
	struct removal gone;
	int install = what != GET;
	char made[PATH_MAX + 64], to[PATH_MAX];
	char at[PATH_MAX], url[1024], jobs[32], pre[1100], remote[64], ref[96], spec[160], b[4096];
	char *clone[] = { "git", "clone", "--", url, at, NULL };
	char *branch[] = { "git", "-C", at, "symbolic-ref", "-q", "--short", "HEAD", NULL };
	char *fetch[] = { "git", "-C", at, "fetch", remote, spec, NULL };
	char *merge[] = { "git", "-C", at, "merge", "--ff-only", ref, NULL };
	char *build[] = { "make", "-C", at, jobs, pre, NULL };
	char *put_in[] = { "make", "-C", at, "install", pre, NULL };
	char *copy[] = { "install", "-Dm755", made, to, NULL };
	const char *home = getenv("HOME");

	place(p, at, sizeof at);
	fmt(url, sizeof url, "%s/%s.git", server, progs[p].name);
	fmt(jobs, sizeof jobs, "-j%ld", imax(1, (int)sysconf(_SC_NPROCESSORS_ONLN)) + 0L);
	fmt(pre, sizeof pre, "PREFIX=%s", prefix);
	if (what == REMOVE) {
		*phase = REMOVING;
		how_to_remove(p, &gone);
		return step(gone.argv + 1) != 0;
	}
	if (progs[p].script)
		return work_script(p, install);
	*phase = GETTING;
	fmt(b, sizeof b, "%s/.git", at);
	if (what == COPY) {
		; /* it was got a moment ago */
	} else if (access(b, F_OK)) {
		if (step(clone))
			return 1;
		*answered = 1;
	} else {
		/* Work of the user may be here: only go forward on main. */
		capture(branch, b, sizeof b, 0, 10);
		b[strcspn(b, "\n")] = 0;
		if (strcmp(b, "main")) {
			printf("%s is on %s, not on main, so it is left as it is.\n", at,
			       *b ? b : "no branch");
			return 1;
		}
		if (!find_remote(at, remote, sizeof remote)) {
			printf("%s has no server to get it from.\n", at);
			return 1;
		}
		fmt(ref, sizeof ref, "refs/remotes/%s/main", remote);
		fmt(spec, sizeof spec, "+refs/heads/main:%s", ref);
		if (step(fetch)) {
			if (!install)
				return 1;
			printf("The server does not answer; going on with what is here.\n");
		} else {
			*answered = 1;
			if (step(merge)) {
				printf("There are changes of your own that do not go with the new ones.\n");
				return 1;
			}
		}
	}
	*phase = BUILDING;
	if (step(build))
		return 1;
	if (!install)
		return 0;
	*phase = INSTALLING;
	/* ~/bin is for programs only: there is no place for a manual beside it. */
	if (home && !strcmp(prefix, home)) {
		find_built(p, at, made, sizeof made);
		fmt(to, sizeof to, "%s/bin/%s", prefix, progs[p].name);
		return step(copy) != 0;
	}
	return step(put_in) != 0;
}

static void start_job(int p, int what)
{
	int fd[2];
	if (pipe2(fd, O_CLOEXEC))
		return;
	*phase = what == REMOVE ? REMOVING : GETTING;
	*answered = 0;
	stopped = 0;
	job = fork();
	if (!job) {
		int null = open("/dev/null", O_RDONLY);
		child_signals();
		setsid();
		dup2(null, 0);
		dup2(fd[1], 1);
		dup2(fd[1], 2);
		_exit(work(p, what));
	}
	close(fd[1]);
	if (job < 0) {
		job = 0;
		close(fd[0]);
		st[p].job = FAILED;
		return;
	}
	job_p = p;
	job_what = what;
	job_fd = fd[0];
	st[p].job = RUNNING;
}

/* -------------------------------------------------------------------- log */

#define MAX_LOG 4000
static char *lines[MAX_LOG]; /* a ring */
static int log_n, log_first;
static char part[1024];
static size_t part_n;

static const char *log_line(int i) { return lines[(log_first + i) % MAX_LOG]; }

static void log_add(const char *s)
{
	char *c = strdup(s);
	if (!c)
		return;
	if (log_n == MAX_LOG) {
		free(lines[log_first]);
		lines[log_first] = c;
		log_first = (log_first + 1) % MAX_LOG;
	} else {
		lines[(log_first + log_n++) % MAX_LOG] = c;
	}
}

static void log_end(void)
{
	part[part_n] = 0;
	if (part_n)
		log_add(part);
	part_n = 0;
}

static void log_bytes(const char *s, size_t n)
{
	static int esc; /* inside ESC [ ... */
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (esc) {
			esc = esc == 1 && c == '[' ? 2 : esc == 2 && (c < '@' || c > '~') ? 2 : 0;
		} else if (c == 27) {
			esc = 1;
		} else if (c == '\n') {
			log_end();
		} else if (c == '\r') {
			if (i + 1 < n && s[i + 1] != '\n')
				part_n = 0; /* progress that is written over */
		} else if (c == '\t') {
			do
				part[part_n++] = ' ';
			while (part_n % 8 && part_n < sizeof part - 1);
		} else if (c >= 32 && c != 127) {
			part[part_n++] = (char)c;
		}
		if (part_n >= sizeof part - 1)
			log_end();
	}
}

/* ----------------------------------------------------------------- screen */

enum { BOLD = 1, REV = 2, CUT = 4 };
#define KEEP 0xff000000u

struct cell { uint32_t ch, fg, bg; int attr; };
static struct cell *front, *back;
static int R, C, in_tui, bits, unicode, mouse = 1, paint = 1, theme_no;
static const struct dk_theme *T;
static struct termios saved;
static FILE *tty_out;
static volatile sig_atomic_t quit, resized, suspend;
static char notice[256];
static int notice_bad;

#define COL(role) (T->c[role])

static uint32_t decode(const char **s)
{
	const unsigned char *u = (const unsigned char *)*s;
	int n = *u < 0x80 ? 0 : *u >= 0xc2 && *u < 0xe0 ? 1 : *u >= 0xe0 && *u < 0xf0 ? 2 :
	        *u >= 0xf0 && *u < 0xf5 ? 3 : -1;
	uint32_t c = n < 0 ? '?' : n ? *u & (0x3fu >> n) : *u;
	*s += 1;
	for (int i = 1; i <= n; i++) {
		if ((u[i] & 0xc0) != 0x80)
			return '?';
		c = c << 6 | (u[i] & 0x3f);
	}
	*s += imax(n, 0);
	return c < 32 || (c >= 127 && c < 160) ? '?' : c;
}

static void encode(uint32_t c)
{
	if (c < 0x80) {
		putc((int)c, tty_out);
		return;
	}
	if (c >= 0x10000)
		putc((int)(0xf0 | c >> 18), tty_out);
	if (c >= 0x800)
		putc((int)(c >= 0x10000 ? 0x80 | (c >> 12 & 63) : 0xe0 | c >> 12), tty_out);
	putc((int)(c >= 0x800 ? 0x80 | (c >> 6 & 63) : 0xc0 | c >> 6), tty_out);
	putc((int)(0x80 | (c & 63)), tty_out);
}

static uint32_t to_ascii(uint32_t c)
{
	switch (c) {
	case 0x2500: return '-';
	case 0x2502: return '|';
	case 0x250c: case 0x2510: case 0x2514: case 0x2518: return '+';
	case 0x2191: return '^';
	case 0x2193: return 'v';
	case 0x203a: return '>';
	case 0x2713: return 'x';
	case 0x2026: return '~';
	}
	return c < 128 ? c : '?';
}

static int to_16(uint32_t c)
{
	static const uint32_t ansi[16] = {
		0x000000, 0xaa0000, 0x00aa00, 0xaa5500, 0x0000aa, 0xaa00aa,
		0x00aaaa, 0xaaaaaa, 0x555555, 0xff5555, 0x55ff55, 0xffff55,
		0x5555ff, 0xff55ff, 0x55ffff, 0xffffff
	};
	int best = 0;
	for (int i = 1; i < 16; i++)
		if (dk_distance(c, ansi[i]) < dk_distance(c, ansi[best]))
			best = i;
	return best;
}

static int depth(void) { return bits && T->kind == DK_TERMINAL ? 4 : bits; }

static void color(uint32_t c, int bg)
{
	char b[32];
	int i;
	if (!depth())
		return;
	if (bg && c == COL(DK_BG) && (!paint || T->kind == DK_TERMINAL)) {
		fputs("\033[49m", tty_out);
	} else if (!bg && T->kind == DK_TERMINAL && (c == COL(DK_TEXT) || c == COL(DK_BRIGHT))) {
		fputs("\033[39m", tty_out);
	} else if (depth() == 4) {
		i = to_16(c);
		fprintf(tty_out, "\033[%dm", (bg ? 40 : 30) + (i < 8 ? i : i + 52));
	} else {
		fprintf(tty_out, "\033[%sm", dk_sgr(b, sizeof b, c, bg, depth()));
	}
}

static void set(int y, int x, uint32_t ch, uint32_t fg, uint32_t bg, int attr)
{
	struct cell *c;
	if (y < 0 || y >= R || x < 0 || x >= C)
		return;
	c = &back[y * C + x];
	*c = (struct cell){ ch, fg, bg == KEEP ? c->bg : bg, attr & 3 };
}

static void fill(int y, int x, int w, uint32_t bg)
{
	for (int i = 0; i < w; i++)
		set(y, x + i, ' ', COL(DK_TEXT), bg, 0);
}

/* Writes text up to the column end; returns the column after it. */
static int put(int y, int x, int end, int role, int attr, const char *s)
{
	uint32_t fg = COL(role);
	end = imin(end, C);
	while (*s && x < end) {
		uint32_t ch = decode(&s);
		int w = ch < 128 ? 1 : wcwidth((wchar_t)ch);
		if (!w)
			continue;
		if (w < 0)
			w = 1;
		if (x + w > end || (x + w == end && *s && attr & CUT)) {
			set(y, x, 0x2026, fg, KEEP, attr);
			return end;
		}
		set(y, x, ch, fg, KEEP, attr);
		if (w == 2)
			set(y, x + 1, 0, fg, KEEP, attr);
		x += w;
	}
	return x;
}

/* A window over the rest. The line is needed: in some themes, as in that of the
 * terminal, the panel has the color of the background. */
static void draw_box(int y, int x, int h, int w)
{
	uint32_t fg = COL(DK_ACCENT);
	for (int k = 0; k < h; k++)
		fill(y + k, x, w, COL(DK_PANEL));
	for (int k = 1; k < w - 1; k++) {
		set(y, x + k, 0x2500, fg, KEEP, 0);
		set(y + h - 1, x + k, 0x2500, fg, KEEP, 0);
	}
	for (int k = 1; k < h - 1; k++) {
		set(y + k, x, 0x2502, fg, KEEP, 0);
		set(y + k, x + w - 1, 0x2502, fg, KEEP, 0);
	}
	set(y, x, 0x250c, fg, KEEP, 0);
	set(y, x + w - 1, 0x2510, fg, KEEP, 0);
	set(y + h - 1, x, 0x2514, fg, KEEP, 0);
	set(y + h - 1, x + w - 1, 0x2518, fg, KEEP, 0);
}

static void present(void)
{
	uint32_t fg = KEEP, bg = KEEP;
	int attr = 0, cy = -1, cx = -1;

	fputs("\033[?2026h", tty_out);
	for (int y = 0; y < R; y++)
		for (int x = 0; x < C; x++) {
			struct cell c = back[y * C + x], *f = &front[y * C + x];
			if (!unicode && c.ch)
				c.ch = to_ascii(c.ch);
			if (!memcmp(&c, f, sizeof c))
				continue;
			*f = c;
			if (!c.ch)
				continue; /* second half of a wide character */
			if (cy != y || cx != x)
				fprintf(tty_out, "\033[%d;%dH", y + 1, x + 1);
			if (c.attr != attr) {
				fprintf(tty_out, "\033[0%s%sm", c.attr & BOLD ? ";1" : "",
				        c.attr & REV && !depth() ? ";7" : "");
				attr = c.attr;
				fg = bg = KEEP;
			}
			if (c.fg != fg)
				color(fg = c.fg, 0);
			if (c.bg != bg)
				color(bg = c.bg, 1);
			encode(c.ch);
			cy = y;
			cx = x + 1;
			if (x + 1 < C && !back[y * C + x + 1].ch) {
				front[y * C + x + 1].ch = 1; /* always compare unequal */
				cx++;
			}
		}
	fputs("\033[0m\033[?2026l", tty_out);
	fflush(tty_out);
}

static void resize(void)
{
	struct winsize ws;
	resized = 0;
	R = 24;
	C = 80;
	if (!ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) && ws.ws_row && ws.ws_col) {
		R = imin(ws.ws_row, 500);
		C = imin(ws.ws_col, 1000);
	}
	free(front);
	free(back);
	front = malloc((size_t)(R * C) * sizeof *front);
	back = calloc((size_t)(R * C), sizeof *back);
	if (!front || !back)
		abort();
	memset(front, 0xff, (size_t)(R * C) * sizeof *front);
	fputs("\033[0m\033[2J", tty_out);
}

/* Also called from a signal handler: only write() and tcsetattr(). */
static void tui_leave(void)
{
	static const char end[] = "\033[?1000l\033[?1006l\033[0m\033[?25h\033[?7h\033[?1049l";
	if (!in_tui)
		return;
	in_tui = 0;
	if (write(STDOUT_FILENO, end, sizeof end - 1) < 0)
		return;
	tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
}

static void tui_enter(void)
{
	struct termios t = saved;
	t.c_iflag &= ~(tcflag_t)(IXON | ICRNL | INLCR | ISTRIP);
	t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | IEXTEN);
	t.c_cc[VMIN] = 0;
	t.c_cc[VTIME] = 0;
	in_tui = 1;
	tcsetattr(STDIN_FILENO, TCSAFLUSH, &t);
	fputs("\033[?1049h\033[?25l\033[?7l", tty_out);
	if (mouse)
		fputs("\033[?1000h\033[?1006h", tty_out);
	resized = 1;
}

/* --------------------------------------------------------------- settings */

static struct setting { const char *key, *label; char *value; size_t size; int letter; } sets[] = {
	{ "directory", "Directory", dir, sizeof dir, 'd' },
	{ "prefix", "Install to", prefix, sizeof prefix, 'p' },
	{ "server", "Get from", server, sizeof server, 's' },
};

/* Checks and takes a value for a setting. Returns NULL or what is wrong. */
static const char *take(const struct setting *s, const char *v)
{
	char b[PATH_MAX];
	const char *home = getenv("HOME");
	size_t n;

	while (*v == ' ')
		v++;
	if (!fmt(b, sizeof b, "%s%s", *v == '~' && (!v[1] || v[1] == '/') && home ? home : "",
	         *v == '~' && (!v[1] || v[1] == '/') && home ? v + 1 : v))
		return "too long";
	n = strlen(b);
	while (n > 1 && (b[n - 1] == '/' || b[n - 1] == ' '))
		b[--n] = 0;
	/* The place is shown with bin, but the makefiles add it by themselves. */
	if (s->value == prefix && !strcmp(b, "/bin"))
		return "cannot be /bin; /usr/bin is the same place";
	if (s->value == prefix && n > 4 && !strcmp(b + n - 4, "/bin"))
		b[n -= 4] = 0;
	if (n >= s->size)
		return "too long";
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)b[i] < 32 || b[i] == 127)
			return "has a character that cannot be used";
	if (s->value == server) {
		if (strncmp(b, "https://", 8) && strncmp(b, "http://", 7) && strncmp(b, "ssh://", 6) &&
		    strncmp(b, "git@", 4) && *b != '/')
			return "must begin with https://, http://, ssh://, git@ or /";
		if (strchr(b, ' '))
			return "must not have spaces";
	} else if (*b != '/') {
		return "must begin with / or ~";
	}
	/* The makefiles give the prefix to a shell as it is. */
	if (s->value == prefix && strspn(b, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
	                                    "0123456789/._+-") != n)
		return "can have only letters, digits and / . _ + -";
	memcpy(s->value, b, n + 1);
	return NULL;
}

/* A path as the user would write it. */
static const char *tilde(const char *v)
{
	static char b[PATH_MAX];
	const char *home = getenv("HOME");
	size_t n = home ? strlen(home) : 0;
	if (n > 1 && !strncmp(v, home, n) && (!v[n] || v[n] == '/'))
		fmt(b, sizeof b, "~%s", v + n);
	else
		fmt(b, sizeof b, "%s", v);
	return b;
}

/* The value of a setting as it is shown and edited. */
static const char *shown(const struct setting *s)
{
	char b[sizeof prefix + 8];
	if (s->value != prefix)
		return tilde(s->value);
	fmt(b, sizeof b, "%s/bin", prefix);
	return tilde(b);
}

static void default_dir(void)
{
	char b[PATH_MAX], c[PATH_MAX + 16];
	ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
	char *s;

	/* Run from its own clone: the others belong beside it. */
	if (n > 0) {
		b[n] = 0;
		if ((s = strrchr(b, '/')))
			*s = 0;
		fmt(c, sizeof c, "%s/dckit.h", b);
		if (!access(c, F_OK) && (s = strrchr(b, '/')) && s != b) {
			*s = 0;
			if (!take(&sets[0], b))
				return;
		}
	}
	if (take(&sets[0], "~/src"))
		take(&sets[0], "/usr/local/src");
}

/* ------------------------------------------------------------------- view */

enum { M_LIST, M_EDIT, M_THEME, M_LOG, M_HELP, M_ASK, M_CHANGES };
static int mode, sel, top, log_top, editing;
static int theme_pick = DK_SHARED, pick_was; /* a theme, or the shared one */
static int list_y, list_h, row_h = 1;
static int asked_for, choice, choice_y; /* the question: about INSTALL or REMOVE */
static int renewed; /* there is a newer dcinstall than the one that runs */
static char input[PATH_MAX];

__attribute__((format(printf, 2, 3)))
static void say(int is_bad, const char *f, ...)
{
	va_list ap;
	va_start(ap, f);
	vsnprintf(notice, sizeof notice, f, ap);
	va_end(ap);
	notice_bad = is_bad;
}

static const char *state_of(int p, int *role, char *b, size_t size)
{
	static const char *const doing[] = { "getting…", "building…", "installing…",
		"removing…" };
	const struct state *s = &st[p];
	const struct info *i = &s->i;

	*role = DK_ACCENT;
	if (s->job == RUNNING)
		return doing[*phase];
	if (s->job == WAITING)
		return "waiting";
	*role = DK_BAD;
	if (s->job == FAILED)
		return "failed, see l";
	*role = DK_DIM;
	if (!s->known)
		return "looking…";
	if (i->here == NOTHING)
		return i->installed ? "installed, no source here" : "not here";
	if (i->here == INSIDE) {
		if (!i->installed)
			return "not installed";
		*role = i->same ? DK_GOOD : DK_WARN;
		return i->same ? "up to date" : i->newer ? "update" : "newer one installed";
	}
	*role = DK_WARN;
	if (i->here == OTHER)
		return "not a git clone";
	if (i->newer) {
		fmt(b, size, "update: %d commit%s", i->newer, i->newer > 1 ? "s" : "");
		return b;
	}
	if (strcmp(i->branch, "main")) {
		fmt(b, size, "on %s", *i->branch ? i->branch : "no branch");
		return b;
	}
	if (!i->built)
		return "not built";
	*role = DK_ACCENT;
	if (!i->installed)
		return "built, not installed";
	*role = DK_WARN;
	if (!i->same)
		return "other build installed";
	*role = i->asked == NO_ANSWER ? DK_DIM : DK_GOOD;
	return i->asked == NO_ANSWER ? "server not reached" :
	       i->asked == UNASKED ? "installed" : "up to date";
}

/* The theme that a program would start with. */
struct look {
	char name[64], file[PATH_MAX];
	int set, unknown;
};
enum { UNSET, SHARED, OWN, LAST, UNREAD };
static const char *const set_names[] = { "default", "shared", "own", "last", "unreadable" };

/* The present name of a theme, which may be given by an old one. */
static int real_name(char *name, size_t size)
{
	int i = dk_theme_find(name);
	if (i >= 0)
		fmt(name, size, "%s", dk_theme_get(i)->name);
	return i >= 0;
}

/* The themes that only dcamp has. */
static int in_dcamp(char *name, size_t size)
{
	char path[PATH_MAX];
	struct dirent *e;
	size_t n = strlen(name);
	int found = 0;
	DIR *d;

	if (!dk_path_in(path, sizeof path, "dcamp", "themes") || !(d = opendir(path)))
		return 0;
	while (!found && (e = readdir(d)))
		if (strlen(e->d_name) == n + 6 && !strncasecmp(e->d_name, name, n) &&
		    !strcmp(e->d_name + n, ".theme")) {
			found = 1;
			fmt(name, size, "%.*s", (int)n, e->d_name);
		}
	closedir(d);
	return found;
}

/* dcsaver has its options in a variable. */
static void palette(char *out, size_t size)
{
	const char *v = getenv("DCSAVER_OPTS");
	char b[4096], *save = NULL;
	size_t n = 0;
	int next = 0;

	*out = 0;
	for (; v && *v && n + 1 < sizeof b; v++)
		if (*v != '"' && *v != '\'')
			b[n++] = *v;
	b[n] = 0;
	for (char *w = strtok_r(b, " \t\n", &save); w; w = strtok_r(NULL, " \t\n", &save)) {
		if (next)
			fmt(out, size, "%s", w);
		next = !strcmp(w, "--palette");
		if (!strncmp(w, "--palette=", 10))
			fmt(out, size, "%s", w + 10);
	}
}

static void shared_look(struct look *l)
{
	memset(l, 0, sizeof *l);
	dk_config_path(l->file, sizeof l->file);
	if (*l->file && dk_get(l->file, "theme", l->name, sizeof l->name) && *l->name) {
		l->set = SHARED;
		l->unknown = !real_name(l->name, sizeof l->name);
	}
}

static void look_of(const char *program, struct look *l)
{
	const char *home = getenv("HOME"), *state = getenv("XDG_STATE_HOME");
	struct look all;

	shared_look(&all);
	memset(l, 0, sizeof *l);
	l->set = OWN;
	dk_own_path(l->file, sizeof l->file, program);
	if (!strcmp(program, "dcprobe") && home) /* whatever XDG_CONFIG_HOME is */
		fmt(l->file, sizeof l->file, "%s/.config/dcprobe/config", home);
	if (!strcmp(program, "dcamp")) {
		/* It has what was chosen in its state. Older versions have the last
		 * theme there, and use that if none is shared. */
		l->set = LAST;
		fmt(l->file, sizeof l->file, "%s%s/dcamp/state", state && *state == '/' ? state :
		    home ? home : "", state && *state == '/' ? "" : "/.local/state");
	}
	if (!strcmp(program, "dcsaver")) {
		palette(l->name, sizeof l->name);
		fmt(l->file, sizeof l->file, "DCSAVER_OPTS");
	} else if (!access(l->file, F_OK) && access(l->file, R_OK)) {
		l->set = UNREAD;
		return;
	} else if (l->set == LAST && dk_get(l->file, "own_theme", l->name, sizeof l->name)) {
		l->set = OWN; /* chosen; versions before 1.6 did not tell that */
	} else {
		dk_get(l->file, "theme", l->name, sizeof l->name);
	}
	if (!strcasecmp(l->name, "shared"))
		*l->name = 0;
	/* Older versions of dcedit wrote "dark" unasked. */
	if (!strcmp(program, "dcedit") && !strcmp(l->name, "dark"))
		*l->name = 0;
	if (*l->name && !(l->set == LAST && all.set && !all.unknown)) {
		l->unknown = !(!strcmp(program, "dcedit") && !strcmp(l->name, "blue")) &&
		             !(!strcmp(program, "dcamp") && in_dcamp(l->name, sizeof l->name)) &&
		             !real_name(l->name, sizeof l->name);
		return;
	}
	*l = all;
	if (!all.set || all.unknown) { /* a mistake there is passed over */
		memset(l, 0, sizeof *l);
		fmt(l->name, sizeof l->name, "default");
	}
}

static struct column { const char *name; int w, from; } cols[] = {
	{ "PROGRAM", 10, 0 }, { "VERSION", 9, 0 }, { "UPDATED", 12, 0 },
	{ "NEWEST", 9, 76 }, { "INSTALLED", 11, 0 }, { "ON", 12, 0 }, { "STATE", 26, 0 },
};

static void cell_text(int p, int col, int *role, char *b, size_t size)
{
	const struct info *i = &st[p].i;
	const char *s = "";
	char state[96];

	*role = DK_TEXT;
	switch (col) {
	case 0: s = progs[p].name; *role = DK_BRIGHT; break;
	case 1: s = i->version; break;
	case 2: s = i->date; *role = DK_DIM; break;
	case 3:
		s = i->newer ? i->next : i->asked == ASKED ? i->version : "";
		*role = i->newer ? DK_WARN : DK_DIM;
		break;
	case 4: s = i->installed && !*i->inst_version ? "yes" : i->inst_version; break;
	case 5: s = i->inst_date; *role = DK_DIM; break;
	case 6: s = state_of(p, role, state, sizeof state); break;
	}
	if (!*s && st[p].known) {
		s = "-";
		*role = DK_FAINT;
	}
	fmt(b, size, "%s", s);
}

static int busy(void)
{
	int n = job != 0;
	for (int p = 0; p < N; p++)
		n += st[p].want || st[p].sudo;
	return n;
}

static void draw_settings(void)
{
	int root = needs_root();
	for (int k = 0; k < LEN(sets); k++) {
		char key[2] = { (char)sets[k].letter, 0 };
		int x, y = 2 + k, on = mode == M_EDIT && editing == k;
		put(y, 2, 4, DK_ACCENT, BOLD, key);
		put(y, 4, 16, DK_DIM, 0, sets[k].label);
		if (on) {
			const char *s = input;
			int over = (int)strlen(input) - (C - 20);
			fill(y, 16, C - 18, COL(DK_PANEL));
			while (over-- > 0 && *s)
				s++;
			while ((*s & 0xc0) == 0x80)
				s++;
			x = put(y, 16, C - 3, DK_BRIGHT, 0, s);
			set(y, x, ' ', COL(DK_BG), COL(DK_ACCENT), REV);
			continue;
		}
		x = put(y, 16, C - 1, DK_TEXT, CUT, shown(&sets[k]));
		if (sets[k].value == prefix && root)
			put(y, x + 2, C - 1, DK_WARN, 0, "needs root rights");
	}
}

/* Turns while a job is running; wait_events() wakes up for it. */
#define SPIN_MS 100
static void draw_spinner(int y, int x, int attr)
{
	static const uint32_t dots[] = { 0x280b, 0x2819, 0x2839, 0x2838, 0x283c,
		0x2834, 0x2826, 0x2827, 0x2807, 0x280f };
	int64_t k = now_ms() / SPIN_MS;
	if (job)
		set(y, x, unicode ? dots[k % LEN(dots)] : (uint32_t)"|/-\\"[k % 4],
		    COL(DK_ACCENT2), KEEP, attr | BOLD);
}

/* What is being done: a light goes over the word, and the spinner is in the place of
 * its last character, the three dots. */
static void draw_doing(int y, int x, int end, int attr, const char *s)
{
	int n = (int)strcspn(s, "…"), lit = (int)(now_ms() / SPIN_MS % (n + 4));

	put(y, x, end, DK_ACCENT, attr | CUT, s);
	end = imin(end, C);
	if (lit < n && x + lit < end - 1)
		set(y, x + lit, (unsigned char)s[lit], COL(DK_BRIGHT), KEEP, attr | BOLD);
	if (x + n + 1 >= end) /* a narrow window has only the light */
		return;
	set(y, x + n, ' ', COL(DK_ACCENT), KEEP, attr);
	draw_spinner(y, x + n + 1, attr);
}

/* So many programs fit in the list, when a line is left for the heading. */
static int rows(void) { return imax(1, (list_h - 1) / row_h); }

/* The line where a program is in the list. */
static int line_of(int p)
{
	return list_y + (p - top) * row_h + (p >= SCRIPTS && top <= SCRIPTS);
}

static void draw_list(void)
{
	char b[160];
	int x, role, p, y = list_y;

	x = 6;
	for (int c = 0; c < LEN(cols); c++) {
		if (C < cols[c].from)
			continue;
		put(y - 1, x, x + cols[c].w - 1, DK_DIM, 0, cols[c].name);
		x += cols[c].w;
	}
	for (p = top; p < N && (y = line_of(p)) + row_h <= list_y + list_h; p++) {
		int on = p == sel, attr = on ? REV : 0;
		if (p == SCRIPTS)
			put(y - 1, 6, C, DK_DIM, 0, "SCRIPTS");
		for (int k = 0; k < row_h; k++)
			fill(y + k, 0, C, COL(on ? DK_SEL_BG : DK_BG));
		if (on && !depth())
			for (x = 0; x < C; x++)
				set(y, x, ' ', 0, KEEP, REV);
		put(y, 1, 5, st[p].marked ? DK_ACCENT : on ? DK_SEL_FG : DK_FAINT, attr | BOLD,
		    st[p].marked ? "[✓]" : "[ ]");
		x = 6;
		for (int c = 0; c < LEN(cols); c++) {
			if (C < cols[c].from)
				continue;
			cell_text(p, c, &role, b, sizeof b);
			if (on && (role == DK_DIM || role == DK_FAINT || role == DK_TEXT || !c))
				role = DK_SEL_FG;
			if (c == LEN(cols) - 1 && st[p].job == RUNNING)
				draw_doing(y, x, x + cols[c].w - 1, attr, b);
			else
				put(y, x, x + cols[c].w - 1, role, attr | CUT | (c ? 0 : BOLD), b);
			x += cols[c].w;
		}
		if (row_h > 1)
			put(y + 1, 6, C - 1, on ? DK_SEL_FG : DK_DIM, CUT, progs[p].what);
	}
	if (top)
		put(list_y - 1, C - 2, C, DK_ACCENT, 0, "↑");
	if (p < N)
		put(list_y + list_h, C - 2, C, DK_ACCENT, 0, "↓");
}

static int log_role(const char *s)
{
	return *s == '$' ? DK_ACCENT : *s == '=' ? DK_BRIGHT :
	       strstr(s, "error:") || strstr(s, "fatal:") || strstr(s, "***") ? DK_BAD :
	       strstr(s, "warning:") ? DK_WARN : DK_TEXT;
}

static const char *in_units(int64_t n)
{
	static char b[32];
	if (n < 1000)
		fmt(b, sizeof b, "%d B", (int)n);
	else if (n < 999500)
		fmt(b, sizeof b, "%.0f kB", (double)n / 1e3);
	else
		fmt(b, sizeof b, n < 9950000 ? "%.1f MB" : n < 999500000 ? "%.0f MB" : "%.1f GB",
		    (double)n / (n < 999500000 ? 1e6 : 1e9));
	return b;
}

/* A path and what it takes; the size is seen even if the path is cut. */
static void put_path(int y, const char *label, const char *path, int64_t size)
{
	const char *n = size ? in_units(size) : "";
	int x;
	put(y, 2, 13, DK_DIM, 0, label);
	x = put(y, 13, C - 3 - (int)strlen(n), DK_TEXT, CUT, tilde(path));
	put(y, x + 2, C - 1, DK_DIM, 0, n);
}

static void draw_below(int y, int h)
{
	const struct state *s = &st[sel];
	const struct info *i = &s->i;
	char b[PATH_MAX + 64], at[PATH_MAX];
	int x;

	for (x = 0; x < C; x++)
		set(y, x, 0x2500, COL(DK_LINE), KEEP, 0);
	if (busy()) {
		put(y, 2, C, DK_ACCENT, 0, job ? " Log   " : " Log ");
		draw_spinner(y, 7, 0);
		for (int k = 0; k < h - 1 && k < log_n; k++) {
			const char *l = log_line(log_n - imin(h - 1, log_n) + k);
			put(y + 1 + k, 2, C - 1, log_role(l), CUT, l);
		}
		return;
	}
	fmt(b, sizeof b, " %s ", progs[sel].name);
	put(y++, 2, C, DK_ACCENT, BOLD, b);
	put(y++, 2, C - 1, DK_TEXT, CUT, progs[sel].what);
	if (i->missing) {
		put(y, 2, 13, DK_WARN, 0, "Missing");
		fmt(b, sizeof b, "%s: %s", progs[sel].need->what,
		    command_for(progs[sel].need->apt, progs[sel].need->dnf));
		put(y++, 13, C - 1, DK_WARN, CUT, b);
	}
	if (progs[sel].note && (!i->installed || progs[sel].script))
		put(y++, 2, C - 1, DK_DIM, CUT, progs[sel].note);
	if (i->here == CLONE) {
		place(sel, at, sizeof at);
		put_path(y++, "Source", at, i->source_size);
	}
	if (i->installed) {
		fmt(at, sizeof at, "%s/bin/%s", prefix, progs[sel].name);
		put_path(y++, "Installed", at, i->inst_size);
	}
	if ((i->installed || i->here == CLONE) && !progs[sel].script) {
		struct look l;
		look_of(progs[sel].name, &l);
		fmt(b, sizeof b, l.set == UNSET ? "%s" : l.set == SHARED ? "%s, shared" :
		    l.set == UNREAD ? "%s?" : "%s, from ", l.name);
		put(y, 2, 13, DK_DIM, 0, "Theme");
		x = put(y, 13, C - 1, l.unknown ? DK_WARN : DK_TEXT, CUT, b);
		if (l.set > SHARED)
			x = put(y, x, C - 1, DK_TEXT, CUT, tilde(l.file));
		if (l.unknown || l.set == UNREAD)
			put(y, x, C - 1, DK_WARN, CUT, l.unknown ? ": no such theme" : " cannot be read");
		y++;
	}
	*b = 0;
	if (i->newer && !progs[sel].script)
		fmt(b, sizeof b, "The server has %d newer commit%s, the last from %s", i->newer,
		    i->newer > 1 ? "s" : "", i->next_date);
	else if (i->ahead)
		fmt(b, sizeof b, "%d commit%s only here", i->ahead, i->ahead > 1 ? "s" : "");
	else if (i->asked == NO_ANSWER)
		fmt(b, sizeof b, "Server: %s", i->why);
	if (*b)
		put(y++, 2, C - 1, DK_WARN, CUT, b);
	for (int k = x = 0; k < PLACES && y < R - 1; k++) {
		if (!i->data_size[k] || !data_place(sel, k, at, sizeof at))
			continue;
		put(y, 2, 13, DK_DIM, 0, "Keeps");
		x = put(y, x ? x : 13, C - 1, DK_TEXT, CUT, x ? ", " : "");
		x = put(y, x ? x : 13, C - 1, DK_TEXT, CUT, tilde(at));
		fmt(b, sizeof b, " %s", in_units(i->data_size[k]));
		x = put(y, x, C - 1, DK_DIM, CUT, b);
	}
}

static int hint(int x, const char *key, const char *what)
{
	int w = (int)(strlen(what) + mbstowcs(NULL, key, 0)) + 3;
	if (mbstowcs(NULL, key, 0) == (size_t)-1)
		w = (int)(strlen(what) + 5);
	if (x + w > C)
		return C;
	x = put(R - 1, x, C, DK_ACCENT, BOLD, key);
	return put(R - 1, x + 1, C, DK_TEXT, 0, what) + 2;
}

static void draw_footer(void)
{
	char b[128];
	int x = 1, y = R - 1, marks = 0;

	for (int p = 0; p < N; p++)
		marks += st[p].marked;
	fill(y, 0, C, COL(DK_PANEL));
	if (mode == M_THEME) {
		x = put(y, x, C, DK_ACCENT, BOLD, "Theme ");
		x = put(y, x, C, DK_BRIGHT, BOLD, dk_choice_name(theme_pick, b, sizeof b));
		fmt(b, sizeof b, "  %d/%d   ", theme_pick + 2, dk_theme_count() + 1);
		x = put(y, x, C, DK_TEXT, 0, b);
		x = hint(x, "↑↓", "next");
		x = hint(x, "Enter", theme_pick < 0 ? "keep" : "only here");
		if (theme_pick >= 0)
			x = hint(x, "s", "for all");
		hint(x, "Esc", "cancel");
	} else if (*notice) {
		put(y, x, C - 1, notice_bad ? DK_BAD : DK_GOOD, BOLD | CUT, notice);
	} else if (mode == M_EDIT) {
		x = hint(x, "Enter", "keep");
		x = hint(x, "Ctrl-U", "clear");
		hint(x, "Esc", "cancel");
	} else if (mode == M_ASK) {
		x = hint(x, "↑↓", "choose");
		x = hint(x, "Enter", "answer");
		hint(x, "Esc", "no");
	} else if (mode == M_LOG || mode == M_CHANGES) {
		x = hint(x, "↑↓", "move");
		hint(x, "Esc", "back");
	} else {
		if (busy())
			x = hint(x, "x", "stop");
		x = hint(x, "Space", "select");
		fmt(b, sizeof b, marks ? "get %d" : "get", marks);
		x = hint(x, "g", b);
		fmt(b, sizeof b, marks ? "install %d" : "install", marks);
		x = hint(x, "i", b);
		x = hint(x, "u", "updates");
		x = hint(x, "Enter", progs[sel].script ? "how to use" : "changes");
		x = hint(x, "?", "help");
		x = hint(x, "q", "quit");
		x = hint(x, "l", "log");
		x = hint(x, "a", "all");
		x = hint(x, "r", "refresh");
		x = hint(x, "Del", "remove");
		hint(x, "t", "theme");
	}
}

static void draw_log(void)
{
	int h = R - 3;
	log_top = imax(0, imin(log_top, log_n - h));
	if (!log_n)
		put(2, 2, C, DK_DIM, 0, "Nothing has been done yet.");
	for (int k = 0; k < h && log_top + k < log_n; k++)
		put(1 + k + 1, 1, C - 1, log_role(log_line(log_top + k)), CUT, log_line(log_top + k));
}

/* The commits that an update brings, or the latest ones if there is nothing new. */
static char changes[65536], *change[1000];
static int change_n, change_top;

static void read_changes(int p)
{
	char at[PATH_MAX], remote[64], range[128], *save = NULL;
	char *argv[] = { "git", "-C", at, "log", "--no-merges", "-n", "999", "--format=%cs %s", range, "--", NULL };

	change_n = change_top = 0;
	if (progs[p].script) { /* what it tells with --help, also before it is installed */
		const char *from = strstr(progs[p].script, "<<'HELP'\n"), *l, *end;
		size_t n;
		from = from ? from + 9 : "";
		end = strstr(from, "\nHELP\n");
		n = end ? (size_t)(end - from) : 0;
		if (n >= sizeof changes)
			n = sizeof changes - 1;
		memcpy(changes, from, n);
		changes[n] = 0;
		for (l = changes; l && change_n < LEN(change); l = l ? l + 1 : NULL) {
			change[change_n++] = (char *)l;
			if ((l = strchr(l, '\n')))
				changes[l - changes] = 0;
		}
		return;
	}
	place(p, at, sizeof at);
	fmt(range, sizeof range, "HEAD");
	if (st[p].i.newer && find_remote(at, remote, sizeof remote))
		fmt(range, sizeof range, "HEAD..refs/remotes/%s/main", remote);
	capture(argv, changes, sizeof changes, 0, 10);
	for (char *l = strtok_r(changes, "\n", &save); l && change_n < LEN(change); l = strtok_r(NULL, "\n", &save))
		change[change_n++] = l;
}

static void draw_changes(void)
{
	const struct info *i = &st[sel].i;
	char b[256];
	int h = R - 5, x;

	if (progs[sel].script) {
		change_top = imax(0, imin(change_top, change_n - (R - 3)));
		for (int k = 0; k < R - 3 && change_top + k < change_n; k++) {
			const char *s = change[change_top + k];
			int title = isupper((unsigned char)s[0]) && isupper((unsigned char)s[1]);
			put(2 + k, 2, C - 1, title ? DK_ACCENT : DK_TEXT, CUT | (title ? BOLD : 0), s);
		}
		return;
	}
	fmt(b, sizeof b, "%s %s", progs[sel].name, i->version);
	x = put(2, 2, C - 1, DK_BRIGHT, BOLD, b) + 2;
	fmt(b, sizeof b, i->asked == ASKED ? "nothing newer on the server; the latest changes:" :
	    "the latest changes here:");
	if (i->newer)
		fmt(b, sizeof b, "%d newer commit%s on the server%s%s", i->newer, i->newer > 1 ? "s" : "",
		    strcmp(i->version, i->next) ? ", version " : "", strcmp(i->version, i->next) ? i->next : "");
	if (i->newer > change_n && change_n < LEN(change) - 1)
		fmt(b + strlen(b), sizeof b - strlen(b), "; %d of them only merge others", i->newer - change_n);
	put(2, x, C - 1, i->newer ? DK_WARN : DK_DIM, CUT, b);
	change_top = imax(0, imin(change_top, change_n - h));
	if (!change_n)
		put(4, 2, C - 1, DK_DIM, 0, "Only merges.");
	for (int k = 0; k < h && change_top + k < change_n; k++) {
		fmt(b, sizeof b, "%.10s", change[change_top + k]);
		put(4 + k, 2, C - 1, DK_DIM, 0, b);
		if (strlen(change[change_top + k]) > 11)
			put(4 + k, 14, C - 1, DK_TEXT, CUT, change[change_top + k] + 11);
	}
}

static void draw_help(void)
{
	static const char *const text[][2] = {
		{ "Space", "select a program; a all or none" },
		{ "u", "select those that have something newer" },
		{ "Enter", "what an update changes; how to use a script" },
		{ "g", "get the newest and build it" },
		{ "i", "the same, and install it" },
		{ "Del, D", "remove an installed program" },
		{ "x", "stop the work" },
		{ "r", "ask the servers again" },
		{ "l", "log of what was done" },
		{ "d p s", "directory, install target, server" },
		{ "t", "choose a color theme" },
		{ "Esc", "one step back; nothing selected" },
		{ "U", "update dcinstall itself, if there is a newer one" },
		{ "q", "quit" },
		{ "", "" },
		{ "", "g, i and Del work on the selected programs, or" },
		{ "", "on the one the bar is on. UPDATED is the date of" },
		{ "", "the last change, ON when it was installed." },
	};
	int w = imin(62, C), h = imin(LEN(text) + 4, R - 1), x = (C - w) / 2, y = (R - h) / 2;

	draw_box(y, x, h, w);
	put(y + 1, x + 3, x + w, DK_BRIGHT, BOLD, "dcinstall " VERSION);
	for (int k = 0; k < LEN(text) && k + 4 < h; k++) {
		put(y + 3 + k, x + 3, x + 11, DK_ACCENT, BOLD, text[k][0]);
		put(y + 3 + k, x + 11, x + w - 1, *text[k][0] ? DK_TEXT : DK_DIM, 0, text[k][1]);
	}
}

/* The bin directory of the user, if there is one: the one in PATH, or one that
 * exists. Returns 0 if not; 1, or 2 if it is in PATH. */
static int home_bin(char *out, size_t size)
{
	static const char *const place_of[] = { "/.local", "" };
	const char *home = getenv("HOME"), *path = getenv("PATH");
	char b[PATH_MAX], all[8192], bin[PATH_MAX + 2];
	int best = 0;

	*out = 0;
	if (!home || *home != '/' || !home[1])
		return 0;
	fmt(all, sizeof all, ":%s:", path ? path : "");
	for (int i = 0; i < LEN(place_of); i++) {
		int good;
		if (!fmt(b, sizeof b, "%s%s/bin", home, place_of[i]) || !can_write(b))
			continue;
		fmt(bin, sizeof bin, ":%s:", b);
		good = strstr(all, bin) ? 2 : !access(b, F_OK);
		if (good > best) {
			best = good;
			fmt(out, size, "%s%s", home, place_of[i]);
		}
	}
	return best;
}

/* What can be answered to the question. Returns how many. */
static int answers(int *key, char text[][160])
{
	char at[PATH_MAX];
	int n = 0, good;

	if (asked_for == REMOVE) {
		key[n] = 'y';
		fmt(text[n++], 160, needs_root() ? "Yes. sudo asks for the password" : "Yes");
		key[n] = 'n';
		fmt(text[n++], 160, "No, keep");
		return n;
	}
	if (in_path("sudo")) {
		key[n] = 'y';
		fmt(text[n++], 160, "Yes. sudo asks for the password");
	}
	if ((good = home_bin(at, sizeof at))) {
		key[n] = 'h';
		fmt(text[n++], 160, "To %s/bin instead%s, from now on", tilde(at),
		    good == 2 ? "" : " (not in PATH)");
	}
	key[n] = 'n';
	fmt(text[n++], 160, "No, leave as built");
	return n;
}

static void draw_ask(void)
{
	char b[PATH_MAX + 64], text[3][160];
	int key[3], n = answers(key, text), w = imin(66, C), h = n + 7, first = 1;
	int x = (C - w) / 2, y, at;

	for (int p = 0, len = 0; p < N; p++) /* do the names need another row? */
		if (st[p].sudo && (len += (int)strlen(progs[p].name) + 2) > w - 8) {
			h++;
			len = 0;
		}
	y = imax(1, (R - h) / 2);
	draw_box(y, x, h, w);
	fmt(b, sizeof b, asked_for == REMOVE ? "Remove from %s/bin?" : "Install to %s/bin?", tilde(prefix));
	put(++y, x + 3, x + w - 2, DK_BRIGHT, BOLD | CUT, b);
	at = x + 3;
	y++;
	for (int p = 0; p < N; p++) {
		if (!st[p].sudo)
			continue;
		if (at + (int)strlen(progs[p].name) + 2 > x + w - 2) {
			at = x + 3;
			y++;
			first = 1;
		} else if (!first) {
			at = put(y, at, x + w - 1, DK_TEXT, 0, ", ");
		}
		at = put(y, at, x + w - 1, DK_ACCENT, BOLD, progs[p].name);
		first = 0;
	}
	put(++y, x + 3, x + w - 2, DK_TEXT, CUT, asked_for == REMOVE ?
	    "The source and your settings stay." : "Built and ready. Copying there needs root rights.");
	choice_y = y += 2;
	choice = imin(choice, n - 1);
	for (int k = 0; k < n; k++, y++) {
		char letter[2] = { (char)key[k], 0 };
		int on = k == choice, attr = on ? REV : 0;
		if (on)
			fill(y, x + 2, w - 4, COL(DK_SEL_BG));
		put(y, x + 3, x + 5, on ? DK_SEL_FG : DK_ACCENT, BOLD | attr, letter);
		put(y, x + 6, x + w - 3, on ? DK_SEL_FG : DK_TEXT, CUT | attr, text[k]);
	}
}

/* Can dcinstall be updated from its own source? */
static int self_newer(void)
{
	return st[SELF].i.newer > 0 && !strcmp(st[SELF].i.branch, "main");
}

static void render(void)
{
	char b[64];
	int asking = 0, below;

	if (resized)
		resize();
	for (int y = 0; y < R; y++)
		fill(y, 0, C, COL(DK_BG));
	fill(0, 0, C, COL(DK_PANEL));
	below = put(0, 1, C, DK_ACCENT, BOLD, "dcinstall") + 2;
	if (mode == M_LOG || mode == M_CHANGES) {
		put(0, below, C, DK_DIM, 0, mode == M_LOG ? "log" : progs[sel].script ? "how to use it" : "changes");
	} else if (renewed) {
		put(0, below, C, DK_GOOD, 0, "is updated: start it again");
	} else if (self_newer()) {
		fmt(b, sizeof b, "has an update itself: press U");
		put(0, below, C, DK_WARN, 0, b);
	} else {
		put(0, below, C, DK_DIM, 0, "get, build and install the dc programs");
	}
	if (mode == M_LOG)
		draw_spinner(0, 16, 0);
	for (int p = 0; p < N; p++)
		asking += st[p].scan != 0;
	if (asking && C > 70) {
		fmt(b, sizeof b, "looking at %d", asking);
		put(0, C - (int)strlen(b) - 1, C, DK_ACCENT, 0, b);
	}
	if (R < 14 || C < 60) {
		put(R / 2, 1, C, DK_WARN, 0, "Needs a window of 60x14 or more");
	} else if (mode == M_LOG) {
		draw_log();
	} else if (mode == M_CHANGES) {
		draw_changes();
	} else {
		list_y = 7;
		/* A row for the description of each, if there is room. */
		row_h = R >= list_y + 2 * N + 8 ? 2 : 1;
		below = imax(R >= 22 ? 6 : 4, R - 1 - list_y - N * row_h - 1);
		list_h = R - 1 - below - list_y;
		if (sel < top)
			top = sel;
		if (sel >= top + rows())
			top = sel - rows() + 1;
		top = imax(0, imin(top, N - rows()));
		draw_settings();
		draw_below(list_y + list_h, below);
		draw_list();
		if (mode == M_HELP)
			draw_help();
		if (mode == M_ASK)
			draw_ask();
	}
	draw_footer();
	present();
}

/* ---------------------------------------------------------------- actions */

static int can_start(int what)
{
	const char *no = missing_tool();
	char b[PATH_MAX];

	if (no) {
		say(1, "%s is not installed: %s", no, TOOLS);
		return 0;
	}
	if (what == INSTALL && needs_root() && !in_path("sudo") && !home_bin(b, sizeof b)) {
		say(1, "%s needs root rights and there is no sudo. Choose another place with p", prefix);
		return 0;
	}
	return 1;
}

static void want(int what)
{
	int marks = 0, n = 0, lacks = -1;

	if (!can_start(what))
		return;
	for (int p = 0; p < N; p++)
		marks += st[p].marked;
	for (int p = 0; p < N; p++) {
		if (marks ? !st[p].marked : p != sel)
			continue;
		st[p].marked = 0;
		if (st[p].job == RUNNING || st[p].job == WAITING)
			continue;
		/* Looked at again: it may have been installed after the scan. */
		st[p].i.missing = missing(p);
		if (st[p].i.missing == TO_BUILD) {
			lacks = p;
			continue;
		}
		st[p].want = what;
		st[p].job = WAITING;
		n++;
	}
	if (lacks >= 0)
		say(1, "%s needs %s: %s", progs[lacks].name, progs[lacks].need->what,
		    command_for(progs[lacks].need->apt, progs[lacks].need->dnf));
	else if (!n)
		say(1, "Already in the queue");
}

/* Asks first, also when no root rights are needed. */
static void want_removed(void)
{
	int marks = 0, n = 0;

	if (busy()) {
		say(1, "Wait until the work is done, or stop it with x");
		return;
	}
	if (needs_root() && !in_path("sudo")) {
		say(1, "%s needs root rights and there is no sudo", prefix);
		return;
	}
	for (int p = 0; p < N; p++)
		marks += st[p].marked;
	for (int p = 0; p < N; p++)
		if ((marks ? st[p].marked : p == sel) && st[p].i.installed) {
			st[p].sudo = 1;
			n++;
		}
	if (!n) {
		say(1, "Not in %s/bin", tilde(prefix));
		return;
	}
	mode = M_ASK;
	asked_for = REMOVE;
	choice = 1; /* No */
}

static void update_self(void)
{
	if (!self_newer()) {
		say(0, renewed ? "Start dcinstall again to use the new one" : "Nothing newer is known of dcinstall");
		return;
	}
	if (st[SELF].job == RUNNING || st[SELF].job == WAITING || !can_start(st[SELF].i.installed ? INSTALL : GET))
		return;
	st[SELF].want = st[SELF].i.installed ? INSTALL : GET;
	st[SELF].job = WAITING;
}

/* Does the work make a newer dcinstall than the one that runs? */
static int renews(int p, int what)
{
	const struct info *i = &st[p].i;
	return p == SELF && what != REMOVE && (i->newer > 0 || (i->installed && !i->same));
}

static void stop(void)
{
	for (int p = 0; p < N; p++) {
		st[p].want = st[p].sudo = 0;
		if (st[p].job == WAITING)
			st[p].job = IDLE;
	}
	if (job) {
		stopped = 1;
		stop_group(job);
	}
}

/* Installs or removes with sudo on the normal screen, where it can ask for a password. */
static void do_as_root(int what)
{
	struct removal how;
	char b[128], line[3 * PATH_MAX];
	char *first[] = { "sudo", "-v", NULL };
	int ok = 0, failed = 0, allowed = 0;
	struct sigaction ign, was_int, was_quit;

	memset(&ign, 0, sizeof ign);
	ign.sa_handler = SIG_IGN;
	sigaction(SIGINT, &ign, &was_int);
	sigaction(SIGQUIT, &ign, &was_quit);
	fflush(tty_out);
	tui_leave();
	printf("\n%s %s needs root rights:", what == REMOVE ? "Removing from" : "Installing to", prefix);
	for (int p = 0; p < N; p++)
		if (st[p].sudo)
			printf(" %s", progs[p].name);
	printf("\n");
	for (int p = -1; p < N; p++) {
		pid_t pid;
		int bad;
		if (p >= 0 && !st[p].sudo)
			continue;
		if (p >= 0) {
			if (what == REMOVE)
				how_to_remove(p, &how);
			else
				how_to_install(p, &how);
			fmt(line, sizeof line, "$");
			for (int k = 0; how.argv[k]; k++)
				fmt(line + strlen(line), sizeof line - strlen(line), " %s", how.argv[k]);
			printf("%s\n", line);
			log_add(line);
		}
		fflush(stdout);
		bad = 1;
		if (p < 0 || allowed) {
			pid = fork();
			if (!pid) {
				child_signals();
				execvp("sudo", p < 0 ? first : how.argv);
				_exit(127);
			}
			bad = pid < 0 || wait_for(pid);
		}
		if (p < 0) {
			allowed = !bad;
			continue;
		}
		fmt(b, sizeof b, "%s %s", progs[p].name, what == REMOVE ?
		    bad ? "was not removed" : "is removed" : bad ? "was not installed" : "is installed");
		log_add(b);
		st[p].sudo = 0;
		st[p].job = bad ? FAILED : IDLE;
		renewed |= !bad && renews(p, what);
		ok += !bad;
		failed += bad;
		start_scan(p, 0);
	}
	if (failed && allowed) {
		printf("\nSomething failed. Press Enter to go back.");
		fflush(stdout);
		while (!quit) {
			struct pollfd f = { STDIN_FILENO, POLLIN, 0 };
			if (ppoll(&f, 1, NULL, &wait_mask) > 0) {
				if (read(STDIN_FILENO, b, sizeof b) <= 0)
					quit = 1;
				break;
			}
		}
	}
	sigaction(SIGINT, &was_int, NULL);
	sigaction(SIGQUIT, &was_quit, NULL);
	tui_enter();
	if (!allowed)
		say(1, "Not %s: sudo did not give the rights", what == REMOVE ? "removed" : "installed");
	else if (failed)
		say(1, "%d %s, %d failed", ok, what == REMOVE ? "removed" : "installed", failed);
	else
		say(0, "%d %s %s/bin", ok, what == REMOVE ? "removed from" : "installed to", tilde(prefix));
}

static void next_job(void)
{
	int waiting = 0, sudo = 0, what;

	if (job)
		return;
	for (int p = 0; p < N; p++) {
		waiting += st[p].want != 0;
		sudo += st[p].sudo;
		/* A scan may have the repository locked. */
		if (!st[p].want || st[p].scan)
			continue;
		what = st[p].want;
		st[p].want = 0;
		st[p].sudo = what == INSTALL && needs_root();
		log_add("");
		log_add(progs[p].name);
		start_job(p, st[p].sudo ? GET : what);
		return;
	}
	/* A theme that is being chosen is finished first. */
	if (!waiting && sudo && mode != M_THEME && mode != M_ASK) {
		mode = M_ASK;
		asked_for = INSTALL;
		choice = 0;
		*notice = 0;
	}
}

static void read_job(void)
{
	char b[8192];
	ssize_t r = read(job_fd, b, sizeof b);
	int bad, p = job_p;

	if (r > 0) {
		log_bytes(b, (size_t)r);
		return;
	}
	if (r < 0 && errno == EINTR)
		return;
	log_end();
	close(job_fd);
	job_fd = -1;
	bad = wait_for(job);
	job = 0;
	st[p].job = bad ? FAILED : IDLE;
	if (bad)
		st[p].sudo = 0;
	if (stopped) {
		st[p].job = IDLE;
		log_add("stopped");
		say(1, "Stopped");
	} else if (bad) {
		say(1, "%s failed. The log is in l", progs[p].name);
	} else {
		say(0, job_what == REMOVE ? "%s is removed" : "%s is ready", progs[p].name);
		renewed |= renews(p, job_what);
	}
	if (*answered)
		st[p].i.asked = ASKED;
	start_scan(p, 0);
}

static void use_theme(int pick)
{
	theme_pick = pick;
	theme_no = dk_choice_theme(pick);
	T = dk_theme_get(theme_no);
}

/* ------------------------------------------------------------------- keys */

enum { K_UP = 1000, K_DOWN, K_PGUP, K_PGDN, K_HOME, K_END, K_DEL, K_ESC, K_NONE };

/* The answer to the question. */
static void answer(int k)
{
	char at[PATH_MAX];
	int n = 0;

	mode = M_LIST;
	if (asked_for == REMOVE)
		for (int p = 0; p < N; p++)
			st[p].marked = 0;
	if (k == 'y') {
		if (asked_for != REMOVE || needs_root()) {
			do_as_root(asked_for);
			return;
		}
		for (int p = 0; p < N; p++)
			if (st[p].sudo) {
				st[p].sudo = 0;
				st[p].want = REMOVE;
				st[p].job = WAITING;
			}
		return;
	}
	if (k == 'h' && home_bin(at, sizeof at) && !take(&sets[1], at)) {
		for (int p = 0; p < N; p++) {
			if (st[p].sudo) {
				st[p].want = COPY;
				st[p].job = WAITING;
			}
			st[p].sudo = 0;
			start_scan(p, 0); /* other ones may be there */
		}
		if (!*own || dk_set(own, sets[1].key, prefix))
			say(1, "The new place is in use, but not saved");
		return;
	}
	for (int p = 0; p < N; p++) {
		n += st[p].sudo;
		st[p].sudo = 0;
	}
	if (asked_for == REMOVE)
		say(0, "Nothing was removed");
	else
		say(0, "%d built, not installed", n);
}

static void on_ask(int k)
{
	char text[3][160];
	int key[3], n = answers(key, text);

	if (k == K_ESC || k == 'q')
		k = 'n';
	else if (k == K_UP || k == 'k')
		choice = imax(0, choice - 1);
	else if (k == K_DOWN || k == 'j')
		choice = imin(n - 1, choice + 1);
	else if (k == '\r' || k == '\n')
		k = key[imin(choice, n - 1)];
	for (int i = 0; i < n; i++)
		if (k == key[i]) {
			answer(k);
			return;
		}
}

static void edit_setting(int k)
{
	if (busy()) {
		say(1, "Wait until the work is done, or stop it with x");
		return;
	}
	editing = k;
	mode = M_EDIT;
	fmt(input, sizeof input, "%s", shown(&sets[k]));
}

static void on_edit(int k)
{
	size_t n = strlen(input);
	const struct setting *s = &sets[editing];

	if (k == K_ESC) {
		mode = M_LIST;
	} else if (k == 21) {
		*input = 0;
	} else if ((k == 127 || k == 8) && n) {
		char c;
		do { /* a whole character of UTF-8 */
			c = input[--n];
			input[n] = 0;
		} while (n && (c & 0xc0) == 0x80);
	} else if (k == '\r' || k == '\n') {
		const char *bad = take(s, input);
		if (bad) {
			say(1, "%s %s", s->label, bad);
			return;
		}
		mode = M_LIST;
		if (!*own || dk_set(own, s->key, s->value))
			say(1, "In use, but not saved: %s", *own ? strerror(errno) : "no home directory");
		else
			say(0, "%s: %s", s->label, shown(s));
		scan_again();
	} else if (k >= 32 && k < 256 && k != 127 && n + 1 < sizeof input) {
		input[n] = (char)k;
		input[n + 1] = 0;
	}
}

static int moved(int at, int k, int page, int last)
{
	switch (k) {
	case K_UP: case 'k': at--; break;
	case K_DOWN: case 'j': at++; break;
	case K_PGUP: at -= page; break;
	case K_PGDN: at += page; break;
	case K_HOME: at = 0; break;
	case K_END: at = last; break;
	}
	return imax(0, imin(at, last));
}

static void on_key(int k)
{
	static int asked;
	int again = asked, all = 1;
	char how[128];

	if (k == K_NONE)
		return;
	*notice = 0;
	asked = 0;
	if (k == 3) {
		quit = 1;
		return;
	}
	if (mode == M_EDIT) {
		on_edit(k);
		return;
	}
	if (mode == M_THEME) {
		if (k == K_DOWN || k == 'j' || k == 't') {
			use_theme(dk_choice_next(theme_pick, 1));
		} else if (k == K_UP || k == 'k' || k == 'T') {
			use_theme(dk_choice_next(theme_pick, -1));
		} else if (k == '\r' || k == 's') {
			char name[80];
			int now = dk_choice_save(own, theme_pick, k == 's', how, sizeof how);
			if (now != DK_NO_THEME)
				use_theme(now);
			say(now == DK_NO_THEME, "Theme %s, %s",
			    dk_choice_name(theme_pick, name, sizeof name), how);
			mode = M_LIST;
		} else if (k == K_ESC || k == 'q') {
			use_theme(pick_was);
			mode = M_LIST;
		}
		return;
	}
	if (mode == M_ASK) {
		on_ask(k);
		return;
	}
	if (mode == M_HELP) {
		mode = M_LIST;
		return;
	}
	if (mode == M_LOG) {
		if (k == K_ESC || k == 'q' || k == 'l')
			mode = M_LIST;
		else
			log_top = moved(log_top, k, R - 4, imax(0, log_n - (R - 3)));
		return;
	}
	if (mode == M_CHANGES) {
		if (k == K_ESC || k == 'q' || k == '\r')
			mode = M_LIST;
		else
			change_top = moved(change_top, k, R - 6, imax(0, change_n - (R - (progs[sel].script ? 3 : 5))));
		return;
	}
	switch (k) {
	case 'q':
		if (busy() && !again) {
			asked = 1;
			say(1, "There is work in progress. Press q again to stop it and quit");
			return;
		}
		quit = 1;
		break;
	case K_ESC:
		for (int p = 0; p < N; p++)
			st[p].marked = 0;
		break;
	case ' ':
		st[sel].marked ^= 1;
		break;
	case 'a':
		for (int p = 0; p < N; p++)
			all &= st[p].marked;
		for (int p = 0; p < N; p++)
			st[p].marked = !all;
		break;
	case 'u':
		all = 0;
		for (int p = 0; p < N; p++)
			all += st[p].marked = st[p].i.newer > 0;
		if (!all)
			say(0, "Nothing newer is known");
		break;
	case 'g': want(GET); break;
	case 'i': want(INSTALL); break;
	case 'D': case K_DEL: want_removed(); break;
	case 'U': update_self(); break;
	case '\r':
		if (!progs[sel].script && (st[sel].i.here != CLONE || st[sel].i.unreadable)) {
			say(1, "The source of %s is not here yet: get it with g", progs[sel].name);
			break;
		}
		read_changes(sel);
		mode = M_CHANGES;
		break;
	case 'x':
		if (busy())
			stop();
		break;
	case 'r':
		for (int p = 0; p < N; p++)
			if (st[p].job == FAILED)
				st[p].job = IDLE;
		if (busy())
			say(1, "Wait until the work is done, or stop it with x");
		else
			scan_all(1);
		break;
	case 'l':
		mode = M_LOG;
		log_top = log_n;
		break;
	case 't':
		mode = M_THEME;
		pick_was = theme_pick;
		use_theme(theme_pick); /* the shared one may have changed */
		break;
	case '?': mode = M_HELP; break;
	default:
		for (int i = 0; i < LEN(sets); i++)
			if (k == sets[i].letter)
				edit_setting(i);
		sel = moved(sel, k, rows(), N - 1);
	}
}

static void on_mouse(int b, int x, int y)
{
	int p = top;

	if (b == 64 || b == 65) {
		if (mode == M_LIST || mode == M_LOG || mode == M_CHANGES)
			for (int i = mode == M_LIST ? 1 : 3; i; i--)
				on_key(b == 64 ? K_UP : K_DOWN);
		return;
	}
	if (b || mode == M_EDIT || mode == M_THEME || mode == M_LOG || mode == M_CHANGES)
		return;
	if (mode == M_HELP) {
		mode = M_LIST;
		return;
	}
	if (mode == M_ASK) {
		char text[3][160];
		int key[3], n = answers(key, text), w = imin(66, C);
		if (y >= choice_y && y < choice_y + n && x >= (C - w) / 2 && x < (C + w) / 2)
			answer(key[y - choice_y]);
		return;
	}
	*notice = 0;
	if (y >= 2 && y < 2 + LEN(sets))
		edit_setting(y - 2);
	while (row_h && p < N && y >= line_of(p) + row_h)
		p++;
	if (!row_h || y < list_y || y >= list_y + list_h || p >= N || y < line_of(p))
		return;
	sel = p;
	if (x < 5)
		st[p].marked ^= 1;
}

static int parse_key(const char *b, int n, int *key)
{
	int i = 2, num, m[3], len = 0;

	*key = (unsigned char)b[0];
	if (b[0] != 27)
		return 1;
	*key = K_ESC;
	if (n == 1)
		return 0;
	if (b[1] != '[' && b[1] != 'O')
		return 1;
	while (i < n && b[i] >= '0' && b[i] <= '?')
		i++;
	if (i >= n)
		return 0;
	*key = K_NONE;
	num = atoi(b + 2);
	switch (b[i]) {
	case 'A': *key = K_UP; break;
	case 'B': *key = K_DOWN; break;
	case 'H': *key = K_HOME; break;
	case 'F': *key = K_END; break;
	case 'P': *key = '?'; break; /* F1 */
	case '~':
		*key = num == 11 ? '?' : num == 3 ? K_DEL : num == 5 ? K_PGUP : num == 6 ? K_PGDN :
		       num == 1 || num == 7 ? K_HOME : num == 4 || num == 8 ? K_END : K_NONE;
		break;
	case 'M':
		if (b[2] == '<' && sscanf(b + 3, "%d;%d;%d%n", m, m + 1, m + 2, &len) == 3)
			on_mouse(m[0], m[1] - 1, m[2] - 1);
		break;
	}
	return i + 1;
}

static void read_keys(void)
{
	char b[1024];
	int n = 0;

	for (;;) {
		struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
		ssize_t r = read(STDIN_FILENO, b + n, sizeof b - 1 - (size_t)n);
		int at = 0, key, len;

		if (r <= 0) {
			/* Readable but nothing to read: the terminal is gone. */
			if (!r || (errno != EINTR && errno != EAGAIN))
				quit = 1;
			return;
		}
		n += (int)r;
		b[n] = 0;
		while (at < n && (len = parse_key(b + at, n - at, &key))) {
			on_key(key);
			at += len;
		}
		at = imin(at, n);
		memmove(b, b + at, (size_t)(n - at));
		n -= at;
		if (!n)
			return;
		/* A lone Esc, or the rest of a sequence is still on its way. */
		if (n >= (int)sizeof b - 1 || poll(&p, 1, 30) <= 0) {
			if (n == 1)
				on_key(K_ESC);
			return;
		}
	}
}

/* ------------------------------------------------------------------- main */

static void on_signal(int sig)
{
	if (sig == SIGWINCH)
		resized = 1;
	else if (sig == SIGTSTP)
		suspend = 1;
	else
		quit = 1;
}

static void on_crash(int sig)
{
	tui_leave();
	signal(sig, SIG_DFL);
	raise(sig);
}

static void setup_signals(void)
{
	static const int handled[] = { SIGWINCH, SIGTSTP, SIGINT, SIGTERM, SIGHUP, SIGQUIT };
	static const int crash[] = { SIGSEGV, SIGBUS, SIGABRT, SIGFPE };
	struct sigaction sa;
	sigset_t block;

	memset(&sa, 0, sizeof sa);
	sigemptyset(&block);
	sa.sa_handler = on_signal;
	for (int i = 0; i < LEN(handled); i++) {
		sigaction(handled[i], &sa, NULL);
		sigaddset(&block, handled[i]);
	}
	sa.sa_handler = on_crash;
	for (int i = 0; i < LEN(crash); i++)
		sigaction(crash[i], &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	/* They are delivered only while ppoll() sleeps, so none is missed. */
	sigprocmask(SIG_BLOCK, &block, &wait_mask);
	for (int i = 0; i < LEN(handled); i++)
		sigdelset(&wait_mask, handled[i]);
}

/* Waits for the children, and for the keyboard if keys is set. */
static void wait_events(int keys)
{
	struct pollfd f[N + 2];
	int who[N + 2], n = 0;
	const struct timespec spin = { 0, SPIN_MS * 1000000L };
	const struct timespec half = { 0, 500000000L }; /* for a new shared theme */

	if (keys) {
		who[n] = -1;
		f[n++] = (struct pollfd){ STDIN_FILENO, POLLIN, 0 };
	}
	if (job) {
		who[n] = -2;
		f[n++] = (struct pollfd){ job_fd, POLLIN, 0 };
	}
	for (int p = 0; p < N; p++)
		if (st[p].scan) {
			who[n] = p;
			f[n++] = (struct pollfd){ st[p].fd, POLLIN, 0 };
		}
	if (ppoll(f, (nfds_t)n, !keys ? NULL : job ? &spin :
	          theme_pick == DK_SHARED ? &half : NULL, &wait_mask) <= 0)
		return;
	/* The keys last: they may stop a scan. */
	for (int i = n - 1; i >= 0; i--) {
		if (!f[i].revents)
			continue;
		if (who[i] == -1)
			read_keys();
		else if (who[i] == -2)
			read_job();
		else
			read_scan(who[i]);
	}
}

static void run(void)
{
	const char *no;

	if (tcgetattr(STDIN_FILENO, &saved) || !isatty(STDOUT_FILENO)) {
		fprintf(stderr, "dcinstall: needs a terminal; --list does not\n");
		exit(1);
	}
	tui_enter();
	measuring = 1;
	scan_all(1);
	if ((no = missing_tool()))
		say(1, "%s is not installed: %s", no, TOOLS);
	while (!quit) {
		next_job();
		if (theme_pick == DK_SHARED && mode != M_THEME && dk_changed())
			use_theme(theme_pick); /* another dc program has saved it */
		render();
		wait_events(1);
		if (suspend) {
			suspend = 0;
			tui_leave();
			raise(SIGSTOP);
			tui_enter();
		}
	}
	if (job) {
		stop_group(job);
		wait_for(job);
	}
	for (int p = 0; p < N; p++)
		if (st[p].scan) {
			stop_group(st[p].scan);
			wait_for(st[p].scan);
		}
	tui_leave();
}

/* ------------------------------------------------------------------- list */

/* What to say of a program, one thing after another. Returns 1 if there is
 * something to do. */
static int remarks(int p, char *out, size_t size)
{
	const struct info *i = &st[p].i;
	char b[256];
	int todo = 0, role;

#define ADD(...) (fmt(b, sizeof b, __VA_ARGS__), \
	fmt(out + strlen(out), size - strlen(out), "%s%s", *out ? "; " : "", b))
	*out = 0;
	if (i->unreadable) {
		ADD("cannot be read: %s", i->why);
		return 1;
	}
	if (i->here == CLONE) {
		if (strcmp(i->branch, "main"))
			ADD("on %s, not main", *i->branch ? i->branch : "no branch");
		if (!i->nfar) {
			ADD("no server");
			todo = 1;
		}
		for (int k = 0; k < i->nfar; k++) {
			const struct far *f = &i->far[k];
			if (f->asked == NO_ANSWER) {
				ADD("%s: cannot be asked: %s", f->name, f->why);
				todo = 1;
			}
			if (f->newer)
				ADD("%s: %d newer there", f->name, f->newer);
			if (f->ahead)
				ADD("%s: %d only here", f->name, f->ahead);
			todo |= f->newer > 0;
		}
		if (i->kit) {
			ADD("dckit.h differs");
			todo = 1;
		}
	}
	if (!*out)
		ADD("%s", state_of(p, &role, b, sizeof b));
#undef ADD
	return todo;
}

static void json_text(const char *s)
{
	putchar('"');
	while (*s) {
		uint32_t c = decode(&s);
		if (c == '"' || c == '\\')
			putchar('\\');
		encode(c);
	}
	putchar('"');
}

/* "key": "text", or null if there is none. */
static void json_pair(const char *key, const char *value, const char *after)
{
	printf("\"%s\": ", key);
	if (*value)
		json_text(value);
	else
		printf("null");
	fputs(after, stdout);
}

static const char *yes(int on) { return on ? "true" : "false"; }

static void json_program(int p, int check, const char *text, int todo)
{
	const struct info *i = &st[p].i;
	char at[PATH_MAX];
	struct look l;

	printf("    {\n      ");
	json_pair("name", progs[p].name, ",\n      ");
	json_pair("description", progs[p].what, ",\n      ");
	json_pair("kind", progs[p].script ? "script" : "program", ",\n      ");
	place(p, at, sizeof at);
	json_pair("source", i->here == CLONE ? at : "", ",\n      ");
	json_pair("branch", i->branch, ",\n      ");
	json_pair("version", i->version, ",\n      ");
	json_pair("updated", i->date, ",\n      ");
	json_pair("newest", i->newer ? i->next : i->asked == ASKED ? i->version : "", ",\n      ");
	json_pair("newest_updated", i->newer ? i->next_date : i->asked == ASKED ? i->date : "", ",\n      ");
	printf("\"source_size\": %lld,\n      ", (long long)i->source_size);
	printf("\"built\": %s,\n      \"installed\": ", yes(i->built));
	if (i->installed) {
		fmt(at, sizeof at, "%s/bin/%s", prefix, progs[p].name);
		printf("{ ");
		json_pair("path", at, ", ");
		json_pair("version", i->inst_version, ", ");
		json_pair("date", i->inst_date, ", ");
		printf("\"size\": %lld, \"same_as_built\": %s }", (long long)i->inst_size, yes(i->same));
	} else {
		printf("null");
	}
	printf(",\n      \"keeps\": [");
	for (int k = 0, n = 0; k < PLACES; k++)
		if (i->data_size[k] && data_place(p, k, at, sizeof at)) {
			printf("%s{ ", n++ ? ", " : "");
			json_pair("path", at, ", ");
			printf("\"size\": %lld }", (long long)i->data_size[k]);
		}
	printf("]");
	look_of(progs[p].name, &l);
	printf(",\n      \"theme\": { ");
	json_pair("name", l.name, ", ");
	json_pair("set", set_names[l.set], ", ");
	json_pair("file", l.file, ", ");
	printf("\"known\": %s },\n      \"servers\": [", yes(!l.unknown && l.set != UNREAD));
	for (int k = 0; k < i->nfar; k++) {
		const struct far *f = &i->far[k];
		printf("%s\n        { ", k ? "," : "");
		json_pair("name", f->name, ", ");
		printf("\"answered\": %s, \"newer\": %d, \"only_here\": %d, ",
		       f->asked == UNASKED ? "null" : yes(f->asked == ASKED), f->newer, f->ahead);
		json_pair("error", f->why, " }");
	}
	printf("%s],\n      \"dckit_differs\": %s,\n      ", i->nfar ? "\n      " : "", yes(i->kit));
	if (check)
		printf("\"needs_a_look\": %s,\n      ", yes(todo));
	json_pair("state", text, "\n    }");
}

/* Looks at all of them. Returns 0 if it was interrupted. */
static int scan_and_wait(int ask)
{
	int left = 1;
	scan_all(ask);
	while (left && !quit) {
		wait_events(0);
		left = 0;
		for (int p = 0; p < N; p++)
			left += st[p].scan != 0;
	}
	for (int p = 0; p < N && quit; p++)
		if (st[p].scan)
			stop_group(st[p].scan);
	return !quit;
}

/* Prints all that is known. Returns what the program ends with: 1 if the
 * servers were asked and something needs a look. */
static int list(int check, int json)
{
	struct look all, l;
	char text[1024], b[96], look[80 + 16], owns[256] = "", todos[256] = "";
	int todo, any = 0, first = 1;

	listing = 1;
	measuring = json;
	if (!scan_and_wait(check))
		return 130;
	shared_look(&all);
	if (json) {
		printf("{\n  ");
		json_pair("directory", dir, ",\n  ");
		json_pair("prefix", prefix, ",\n  ");
		json_pair("server", server, ",\n  ");
		json_pair("shared_theme", all.name, ",\n  ");
		printf("\"servers_asked\": %s,\n  \"programs\": [\n", yes(check));
	} else {
		printf("%-9s %-8s %-11s %s%-10s %-11s %-18s %s\n", "PROGRAM", "VERSION", "UPDATED",
		       check ? "NEWEST   " : "", "INSTALLED", "ON", "THEME", "STATE");
	}
	for (int p = 0; p < N; p++) {
		const struct info *i = &st[p].i;
		todo = remarks(p, text, sizeof text);
		any |= todo;
		if (json) {
			printf("%s", first ? "" : ",\n");
			first = 0;
			json_program(p, check, text, todo);
			continue;
		}
		look_of(progs[p].name, &l);
		if (progs[p].script) { /* it has no colors */
			memset(&l, 0, sizeof l);
			fmt(l.name, sizeof l.name, "-");
		}
		fmt(look, sizeof look, "%s%s", l.set == UNREAD ? "?" : l.name, l.unknown ? " unknown" :
		    l.set == OWN ? " own" : l.set == LAST ? " last" : "");
		if (l.set == OWN)
			fmt(owns + strlen(owns), sizeof owns - strlen(owns), " %s", progs[p].name);
		if (todo)
			fmt(todos + strlen(todos), sizeof todos - strlen(todos), " %s", progs[p].name);
#define OR(s) (*(s) ? (s) : "-")
		fmt(b, sizeof b, "%-8s ", i->newer ? OR(i->next) : i->asked == ASKED ? OR(i->version) : "-");
		printf("%-9s %-8s %-11s %s%-10s %-11s %-18s %s\n", progs[p].name, OR(i->version),
		       OR(i->date), check ? b : "",
		       i->installed && !*i->inst_version ? "yes" : OR(i->inst_version),
		       OR(i->inst_date), look, text);
#undef OR
	}
	if (json) {
		printf("\n  ]\n}\n");
		return check && any;
	}
	printf("\nShared theme: %s%s\n", all.set ? all.name : "none",
	       all.unknown ? ", but there is no such theme" : "");
	printf("With a theme of their own:%s\n", *owns ? owns : " none");
	if (check)
		printf("Need a look:%s\n", *todos ? todos : " none");
	return check && any;
}

/* ----------------------------------------------------------------- update */

/* Runs argv, or the work on a program if there is none. What it says is shown only
 * if it fails. */
static int quietly(int p, int what, char *const argv[])
{
	FILE *f = tmpfile();
	char b[4096];
	size_t n;
	pid_t pid;
	int bad;

	fflush(stdout);
	pid = f ? fork() : -1;
	if (!pid) {
		dup2(fileno(f), 1);
		dup2(fileno(f), 2);
		if (argv) {
			execvp(argv[0], argv);
			_exit(127);
		}
		if (!freopen("/dev/null", "r", stdin))
			_exit(1);
		n = (size_t)work(p, what);
		fflush(stdout);
		_exit((int)n);
	}
	bad = pid < 0 || wait_for(pid);
	if (isatty(STDOUT_FILENO))
		printf("\r\033[K");
	if (bad && f) {
		rewind(f);
		while ((n = fread(b, 1, sizeof b, f)))
			fwrite(b, 1, n, stdout);
	}
	if (f)
		fclose(f);
	return bad;
}

static int run_plain(char *const argv[])
{
	pid_t pid = fork();
	if (!pid) {
		execvp(argv[0], argv);
		_exit(127);
	}
	return pid < 0 ? -1 : wait_for(pid);
}

/* Why a program must not be touched when nobody looks; NULL if it may. */
static const char *keep_off(int p)
{
	static char b[128];
	const struct info *i = &st[p].i;
	char at[PATH_MAX];
	char *argv[] = { "git", "-C", at, "status", "--porcelain", "-uno", NULL };

	place(p, at, sizeof at);
	if (strcmp(i->branch, "main")) {
		fmt(b, sizeof b, "on %s, not main", *i->branch ? i->branch : "no branch");
		return b;
	}
	if (i->ahead)
		return "has commits of your own";
	return capture(argv, b, sizeof b, 0, 30) || *b ? "has changes of your own" : NULL;
}

/* What sudo is about to be asked for, so that nobody gives a password blindly. */
static void tell_root(void)
{
	const char *sep = " ";

	printf("\nInstalling to %s/bin needs root rights:", tilde(prefix));
	for (int p = 0; p < N; p++)
		if (st[p].sudo) {
			printf("%s%s", sep, progs[p].name);
			sep = ", ";
		}
	printf("\n");
	fflush(stdout);
}

/* Updates what is here without any questions but the password of sudo, and installs
 * those that are installed already. With add set it gets and installs the selected
 * ones instead. Returns 1 if something could not be done. */
static int update(int add)
{
	struct removal how;
	char at[PATH_MAX], news[N][96];
	char *allow[] = { "sudo", "true", NULL };
	const char *why = missing_tool();
	int bad = 0, root = needs_root(), tty = isatty(STDOUT_FILENO), allowed = -1;

	if (why) {
		fprintf(stderr, "dcinstall: %s is not installed: %s\n", why, TOOLS);
		return 1;
	}
	if (!scan_and_wait(1))
		return 130;
	child_signals(); /* from here on Ctrl-C ends this and the child at once */
	for (int p = 0; p < N; p++) {
		const struct info *i = &st[p].i;
		const char *name = progs[p].name;
		if (add && !st[p].marked)
			continue;
		if (i->here == INSIDE ? !add && !i->installed : i->here != CLONE && !add) {
			if (i->installed)
				printf("%-9s installed, but its source is not here\n", name);
			continue;
		}
		if (i->here == OTHER) {
			place(p, at, sizeof at);
			printf("%-9s not installed: %s is not a git clone\n", name, tilde(at));
			bad = 1;
			continue;
		}
		if (i->asked == NO_ANSWER) {
			printf("%-9s server not reached: %s\n", name, i->why);
			bad = 1;
			continue;
		}
		if (i->here == INSIDE && i->installed && !i->same && !i->newer) {
			printf("%-9s left as it is: a newer one is installed\n", name);
			continue;
		}
		if (!i->newer && i->here != NOTHING && (i->installed ? i->same : !add)) {
			printf("%-9s up to date\n", name);
			continue;
		}
		if (i->here == CLONE && (why = keep_off(p))) {
			printf("%-9s left as it is: %s\n", name, why);
			bad |= add || i->newer > 0;
			continue;
		}
		if (i->missing == TO_BUILD) {
			printf("%-9s needs %s: %s\n", name, progs[p].need->what,
			       command_for(progs[p].need->apt, progs[p].need->dnf));
			bad = 1;
			continue;
		}
		if (tty)
			printf("%-9s building…", name);
		if (quietly(p, (add || i->installed) && !root ? INSTALL : GET, NULL)) {
			printf("%-9s failed\n", name);
			bad = 1;
			continue;
		}
		if (i->here == INSIDE && i->newer && strcmp(i->inst_version, i->version))
			fmt(news[p], sizeof news[p], "%s to %s", i->inst_version, i->version);
		else if (i->here != INSIDE && i->newer)
			fmt(news[p], sizeof news[p], "%s%s%s, %d commit%s", i->version,
			    strcmp(i->version, i->next) ? " to " : "", strcmp(i->version, i->next) ? i->next : "",
			    i->newer, i->newer > 1 ? "s" : "");
		else
			fmt(news[p], sizeof news[p], "%s", i->version);
		if (i->here == NOTHING) {
			char date[12];
			place(p, at, sizeof at);
			look_at(at, "HEAD", news[p], 24, date, sizeof date);
		}
		if (i->missing == TO_RUN)
			fmt(news[p] + strlen(news[p]), sizeof news[p] - strlen(news[p]), ", needs %s", progs[p].need->tool);
		if ((add || i->installed) && root)
			st[p].sudo = 1;
		else
			printf("%-9s %s, %s\n", name, news[p], add || i->installed ? "installed" : "built, not installed");
	}
	for (int p = 0; p < N; p++) {
		if (!st[p].sudo)
			continue;
		if (allowed < 0) {
			if ((allowed = in_path("sudo"))) {
				tell_root();
				allowed = !run_plain(allow);
			}
		}
		how_to_install(p, &how);
		if (!allowed || quietly(p, 0, how.argv)) {
			printf("%-9s built, but not installed: %s\n", progs[p].name,
			       allowed ? "failed" : "no root rights");
			bad = 1;
		} else {
			printf("%-9s %s, installed\n", progs[p].name, news[p]);
		}
	}
	return bad;
}

static void usage(FILE *f)
{
	fputs("Usage: dcinstall [options]\n"
	      "       dcinstall --install PROGRAM...\n"
	      "Get, build and install the dc programs.\n\n"
	      "  -d, --directory DIR   where the sources are, each in a directory of its own\n"
	      "  -p, --prefix DIR      where to install, /usr/local; programs go to DIR/bin\n"
	      "  -s, --server URL      where to get them, " SERVER "\n"
	      "  -t, --theme NAME      color theme, or shared: that of all dc programs\n"
	      "  -l, --list            print the versions and themes of the programs, and end\n"
	      "  -c, --check           the same, and ask the servers for something newer; ends\n"
	      "                        with 1 if something needs a look\n"
	      "  -j, --json            --list or --check as JSON\n"
	      "  -i, --install         get, build and install the given programs, and end; with 1\n"
	      "                        if something failed; \"all\" is all of them\n"
	      "  -u, --update          get and build what has something newer, install it if it\n"
	      "                        was installed, and end; with 1 if something failed\n"
	      "      --sync            for work on dckit.h: copy it to the programs\n"
	      "      --no-mouse        leave the mouse to the terminal\n"
	      "  -h, --help\n"
	      "  -V, --version\n", f);
}

int main(int argc, char **argv)
{
	static const struct option longs[] = {
		{ "directory", 1, 0, 'd' }, { "prefix", 1, 0, 'p' }, { "server", 1, 0, 's' },
		{ "theme", 1, 0, 't' }, { "list", 0, 0, 'l' }, { "check", 0, 0, 'c' },
		{ "json", 0, 0, 'j' }, { "update", 0, 0, 'u' }, { "install", 0, 0, 'i' },
		{ "sync", 0, 0, 'y' }, { "no-mouse", 0, 0, 'm' },
		{ "help", 0, 0, 'h' }, { "version", 0, 0, 'V' }, { 0, 0, 0, 0 }
	};
	struct dk_config shared;
	const char *given[LEN(sets)] = { 0 }, *theme = NULL, *bad;
	char v[PATH_MAX];
	int o, only_list = 0, check = 0, json = 0, sync = 0, renew = 0, add = 0;

	setlocale(LC_CTYPE, "");
	while ((o = getopt_long(argc, argv, "d:p:s:t:lcjuihV", longs, NULL)) != -1)
		switch (o) {
		case 'd': given[0] = optarg; break;
		case 'p': given[1] = optarg; break;
		case 's': given[2] = optarg; break;
		case 't': theme = optarg; break;
		case 'l': only_list = 1; break;
		case 'c': only_list = check = 1; break;
		case 'u': renew = 1; break;
		case 'i': add = 1; break;
		case 'y': sync = 1; break;
		case 'j': only_list = json = 1; break;
		case 'm': mouse = 0; break;
		case 'h': usage(stdout); return 0;
		case 'V': puts("dcinstall " VERSION); return 0;
		default: usage(stderr); return 2;
		}
	if ((optind < argc) != add || sync + only_list + renew + add > 1) {
		usage(stderr);
		return 2;
	}
	for (; optind < argc; optind++) {
		int found = 0;
		for (int p = 0; p < N; p++)
			if (!strcmp(argv[optind], progs[p].name) || !strcmp(argv[optind], "all"))
				found = st[p].marked = 1;
		if (found)
			continue;
		fprintf(stderr, "dcinstall: there is no program %s. There are", argv[optind]);
		for (int p = 0; p < N; p++)
			fprintf(stderr, " %s", progs[p].name);
		fprintf(stderr, "\n");
		return 2;
	}

	dk_load(&shared);
	dk_own_path(own, sizeof own, "dcinstall");
	/* Its name was dcinst until version 0.5. */
	dk_own_path(v, sizeof v, "dcinst");
	if (access(own, F_OK) && !access(v, F_OK)) {
		char *a = strrchr(v, '/'), *b = strrchr(own, '/');
		*a = *b = 0;
		o = rename(v, own);
		*a = *b = '/';
		if (o)
			fmt(own, sizeof own, "%s", v);
	}
	default_dir();
	take(&sets[1], "/usr/local");
	take(&sets[2], SERVER);
	for (int i = 0; i < LEN(sets); i++) {
		if (dk_get(own, sets[i].key, v, sizeof v) && (bad = take(&sets[i], v)))
			say(1, "%s: %s %s", tilde(own), sets[i].key, bad);
		if (given[i] && *given[i] != '/' && *given[i] != '~' && i == 0 && getcwd(v, sizeof v)) {
			size_t n = strlen(v);
			fmt(v + n, sizeof v - n, "/%s", given[i]);
			given[i] = v;
		}
		if (given[i] && (bad = take(&sets[i], given[i]))) {
			fprintf(stderr, "dcinstall: %s %s\n", sets[i].key, bad);
			return 2;
		}
	}
	if (sync)
		return sync_kits();
	use_theme(dk_choice_own(own));
	if (theme && dk_choice_find(theme) == DK_NO_THEME) {
		fprintf(stderr, "dcinstall: there is no theme %s\n", theme);
		return 2;
	}
	if (theme)
		use_theme(dk_choice_find(theme));
	bits = shared.color >= 0 ? shared.color : dk_color_bits();
	paint = shared.background != 0;
	mouse = mouse && shared.mouse != 0;
	unicode = shared.ascii != 1 && !strcmp(nl_langinfo(CODESET), "UTF-8");

	/* Nobody is there to answer questions, and nothing from outside may
	 * lead git or make to another place. */
	for (int i = 0; i < LEN(env_reset); i++)
		unsetenv(env_reset[i]);
	setenv("GIT_TERMINAL_PROMPT", "0", 1);
	setenv("GCM_INTERACTIVE", "never", 1);
	setenv("GIT_SSH_COMMAND", "ssh -o BatchMode=yes", 0);
	phase = mmap(NULL, 2 * sizeof *phase, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	tty_out = stdout;
	if (phase == MAP_FAILED) {
		perror("dcinstall");
		return 1;
	}
	answered = phase + 1;
	setup_signals();
	if (only_list)
		return list(check, json);
	if (renew || add)
		return update(add);
	run();
	return 0;
}
