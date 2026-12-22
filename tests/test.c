/* Tests of dckit.h. Everything is written below a new directory in /tmp. */
#define DCKIT_IMPLEMENTATION
#include "../dckit.h"
#include <math.h>

static int bad;
#define CHECK(x) do { if (!(x)) { bad++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

static char dir[] = "/tmp/dckit-XXXXXX", path[PATH_MAX], buf[4096];

static const char *in(const char *name)
{
	snprintf(path, sizeof path, "%s/%s", dir, name);
	return path;
}

static void put(const char *name, const char *text)
{
	FILE *f = fopen(in(name), "w");
	if (!f || fputs(text, f) < 0 || fclose(f))
		abort();
}

static const char *get(const char *name)
{
	FILE *f = fopen(in(name), "r");
	size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
	buf[n] = 0;
	if (f)
		fclose(f);
	return buf;
}

static double luminance(uint32_t c)
{
	double s = 0, w[3] = { .2126, .7152, .0722 };
	for (int i = 0; i < 3; i++) {
		double v = (c >> (16 - 8 * i) & 255) / 255.0;
		s += w[i] * (v <= .03928 ? v / 12.92 : pow((v + .055) / 1.055, 2.4));
	}
	return s;
}

static double contrast(uint32_t a, uint32_t b)
{
	double x = luminance(a), y = luminance(b);
	return x > y ? (x + .05) / (y + .05) : (y + .05) / (x + .05);
}

static void test_themes(void)
{
	static const int reads[][2] = {
		{ DK_TEXT, 45 }, { DK_BRIGHT, 70 }, { DK_DIM, 30 }, { DK_ACCENT, 30 },
		{ DK_GOOD, 27 }, { DK_WARN, 27 }, { DK_BAD, 30 }
	};
	CHECK(!strcmp(dk_theme_get(0)->name, "default"));
	CHECK(dk_theme_find("nord") == dk_theme_find("NORD") && dk_theme_find("nord") > 0);
	CHECK(dk_theme_find("light") == dk_theme_find("snow"));
	CHECK(dk_theme_find("phosphor") == dk_theme_find("green"));
	CHECK(dk_theme_find("no such") == -1 && dk_theme_find("") == -1);
	CHECK(dk_theme_get(-1) == dk_theme_get(0) && dk_theme_get(999) == dk_theme_get(0));
	for (int i = 0; i < DK_NBUILTIN; i++) {
		const struct dk_theme *t = dk_theme_get(i);
		CHECK(dk_theme_find(t->name) == i);
		if (t->kind == DK_TERMINAL)
			continue;
		for (size_t k = 0; k < sizeof reads / sizeof *reads; k++) {
			double r = contrast(t->c[reads[k][0]], t->c[DK_BG]);
			if (r * 10 < reads[k][1]) {
				bad++;
				printf("%s: %s has contrast %.1f\n", t->name, dk_roles[reads[k][0]], r);
			}
		}
		if (contrast(t->c[DK_SEL_FG], t->c[DK_SEL_BG]) < 4.5) {
			bad++;
			printf("%s: selection %.1f\n", t->name, contrast(t->c[DK_SEL_FG], t->c[DK_SEL_BG]));
		}
		CHECK(dk_256(t->c[DK_GOOD]) != dk_256(t->c[DK_WARN]));
		CHECK(dk_256(t->c[DK_WARN]) != dk_256(t->c[DK_BAD]));
		CHECK(dk_256(t->c[DK_GOOD]) != dk_256(t->c[DK_BAD]));
	}
}

static void test_set(void)
{
	struct stat st;
	char v[64];

	CHECK(!dk_set(in("a/b/new"), "theme", "nord"));
	CHECK(!strcmp(get("a/b/new"), "theme = nord\n"));
	put("s", "# theme = old\ntheme = x\nk = 1\ntheme = y # why\nno-gpu");
	CHECK(!dk_set(in("s"), "theme", "mono"));
	CHECK(!strcmp(get("s"), "# theme = old\ntheme = x\nk = 1\ntheme = mono\nno-gpu"));
	CHECK(!dk_set(in("s"), "color", "256"));
	CHECK(!strcmp(get("s") + 48, "no-gpu\ncolor = 256\n") || strstr(buf, "no-gpu\ncolor = 256\n"));
	put("crlf", "a = 1\r\n--theme=nord\r\n");
	CHECK(!dk_set(in("crlf"), "theme", "green"));
	CHECK(!strcmp(get("crlf"), "a = 1\r\ntheme = green\r\n"));
	put("coins", "coin = night hold=5 theme=no\nthemes = 3\n");
	CHECK(!dk_get(in("coins"), "theme", v, sizeof v));
	/* permissions and links stay */
	CHECK(!chmod(in("s"), 0600) && !dk_set(path, "theme", "nord"));
	CHECK(!stat(in("s"), &st) && (st.st_mode & 0777) == 0600);
	CHECK(!symlink("s", in("link")) && !dk_set(in("link"), "theme", "snow"));
	CHECK(!lstat(in("link"), &st) && S_ISLNK(st.st_mode));
	CHECK(dk_get(in("s"), "theme", v, sizeof v) && !strcmp(v, "snow"));
	CHECK(dk_set(dir, "theme", "nord") == -1);
	put("q", "a = \"two words\"\nb = #ff8800\nc = 1 # x\nd\ne =\n");
	CHECK(dk_get(in("q"), "a", v, sizeof v) && !strcmp(v, "two words"));
	CHECK(dk_get(in("q"), "b", v, sizeof v) && !strcmp(v, "#ff8800"));
	CHECK(dk_get(in("q"), "c", v, sizeof v) && !strcmp(v, "1"));
	CHECK(dk_get(in("q"), "e", v, sizeof v) && !*v);
	put("empty", "");
	CHECK(!dk_set(in("empty"), "theme", "nord") && !strcmp(get("empty"), "theme = nord\n"));
}

static void test_config(void)
{
	struct dk_config c;
	char msg[128], own[PATH_MAX];

	setenv("XDG_CONFIG_HOME", dir, 1);
	dk_load(&c);
	CHECK(!c.found && c.theme == -1 && c.color == -1 && c.mouse == -1);
	/* without shared settings the choice stays in the program's own file */
	snprintf(own, sizeof own, "%s/prog/config", dir);
	CHECK(!dk_save_theme(own, "nord", msg, sizeof msg) && !strcmp(msg, "saved"));
	CHECK(!strcmp(get("prog/config"), "theme = nord\n") && access(in("dc"), F_OK));

	CHECK(!mkdir(in("dc"), 0755) && !mkdir(in("dc/themes"), 0755));
	put("dc/config", "theme = Dracula\nbackground = terminal\ncolor = 256\n"
	    "mouse = no\nascii = on\nfrom_the_future = 7\n");
	put("dc/themes/mine.theme", "background = #ffffff\ntext = 101010\ngood = red\n");
	put("dc/themes/nord.theme", "text = 101010\n");
	put("dc/themes/b\033d.theme", "text = 101010\n");
	dk_load(&c);
	CHECK(c.found && c.theme == dk_theme_find("dracula") && !c.background);
	CHECK(c.color == 8 && !c.mouse && c.ascii == 1);
	CHECK(dk_theme_count() == DK_NBUILTIN + 1);
	const struct dk_theme *t = dk_theme_get(dk_theme_find("mine"));
	CHECK(t->kind == DK_LIGHT && t->c[DK_BG] == 0xffffff && t->c[DK_TEXT] == 0x101010);
	CHECK(t->c[DK_GOOD] == dk_builtin[1].c[DK_GOOD]);

	/* the program has a theme of its own: only that changes */
	CHECK(!dk_save_theme(own, "mono", msg, sizeof msg) && !strcmp(msg, "saved"));
	CHECK(!strcmp(get("prog/config"), "theme = mono\n"));
	put("prog/config", "speed = 3\n");
	CHECK(!dk_save_theme(own, "mine", msg, sizeof msg) && strstr(msg, "all dc"));
	CHECK(!strcmp(get("prog/config"), "speed = 3\n") && !strncmp(get("dc/config"), "theme = mine\n", 13));
	put("dc/config", "theme = nonsense\ncolor = pink\nmouse = maybe\n");
	dk_load(&c);
	CHECK(c.found && c.theme == -1 && c.color == -1 && c.mouse == -1);
}

int main(void)
{
	char cmd[64], b[32];

	if (!mkdtemp(dir))
		return 1;
	test_themes();
	test_set();
	test_config();
	CHECK(dk_256(0xffffff) == 231 && dk_256(0x5fd7d7) == 80 && dk_256(0x8a8a8a) == 245);
	CHECK(!strcmp(dk_sgr(b, sizeof b, 0x010203, 1, 24), "48;2;1;2;3"));
	CHECK(!strcmp(dk_sgr(b, sizeof b, 0x5fd7d7, 0, 8), "38;5;80"));
	CHECK(dk_mix(0, 0xffffff, 0) == 0 && dk_mix(0, 0xffffff, 1) == 0xffffff);
	snprintf(cmd, sizeof cmd, "rm -r %s", dir);
	if (system(cmd))
		return 1;
	puts(bad ? "FAILED" : "all tests passed");
	return bad != 0;
}
