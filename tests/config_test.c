// Phase 5: settings, live reload and the control commands, in a temporary
// config home. The watcher runs on real inotify; nothing touches the user's
// ~/.config or needs a compositor.

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cli.h"
#include "config/settings.h"
#include "config/theme.h"
#include "knit/knit.h"
#include "config/watch.h"
#include "daemon.h"

static char g_home[] = "/tmp/sweaters-config-XXXXXX";

static char *slurp(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f) return NULL;
  static char buf[8192];
  size_t n = fread(buf, 1, sizeof buf - 1, f);
  buf[n] = '\0';
  fclose(f);
  return buf;
}

static void write_file(const char *path, const char *text) {
  FILE *f = fopen(path, "w");
  assert(f);
  fputs(text, f);
  fclose(f);
}

// ---- parsing --------------------------------------------------------------------

static void test_parse(void) {
  struct sw_settings s;
  sw_settings_init(&s);
  assert(s.enabled && s.width == 12.f && !strcmp(s.pattern, "atelier-slack"));
  assert(s.inactive == SW_INACTIVE_COLOUR && s.apps_on && s.exception_count == 0);

  int skipped = sw_settings_parse(&s,
      "# a comment\n"
      "\n"
      "  Enabled = No   # trailing comment\n"
      "width=18\n"
      "pattern = atelier-figma\n"
      "inactive = gray\n"
      "off = kitty\n"
      "off = Alacritty\n"
      "bogus = 1\n"            // unknown key
      "width = 900\n"          // out of range
      "width = twelve\n"       // not a number
      "inactive = sepia\n"     // not a look
      "pattern = two words\n"  // not a name
      "no equals sign\n"
      "enabled =\n");          // empty value
  assert(skipped == 7);
  assert(!s.enabled && s.width == 18.f && !strcmp(s.pattern, "atelier-figma"));
  assert(s.inactive == SW_INACTIVE_GREY);
  assert(!sw_settings_app_on(&s, "kitty") && !sw_settings_app_on(&s, "KITTY"));
  assert(!sw_settings_app_on(&s, "alacritty") && sw_settings_app_on(&s, "firefox"));
  assert(sw_settings_app_on(&s, "") && sw_settings_app_on(&s, NULL));

  // Line order does not matter: an `on` above `apps = off` still counts, and
  // the later line for a class wins.
  sw_settings_free(&s);
  sw_settings_init(&s);
  sw_settings_parse(&s, "on = firefox\noff = kitty\napps = off\non = kitty\n");
  assert(!s.apps_on && sw_settings_app_on(&s, "firefox") && sw_settings_app_on(&s, "kitty"));
  assert(!sw_settings_app_on(&s, "chromium"));
  assert(s.exception_count == 2);              // nothing restating the default
  sw_settings_free(&s);
  puts("PASS: settings parse every key, skip bad lines, ignore line order");
}

static void test_toggles_and_roundtrip(void) {
  struct sw_settings s;
  sw_settings_init(&s);
  assert(sw_settings_set_app(&s, "kitty", false));
  assert(!sw_settings_set_app(&s, "kitty", false));       // no change
  assert(sw_settings_set_app(&s, "chrome-web.whatsapp.com__-Default", false));
  assert(!sw_settings_app_on(&s, "chrome-web.whatsapp.com__-Default"));
  assert(sw_settings_app_on(&s, "chromium"));             // the browser itself stays on
  assert(sw_settings_set_app(&s, "KITTY", true));         // back to default: dropped
  assert(s.exception_count == 1 && sw_settings_app_on(&s, "kitty"));
  assert(!sw_settings_set_app(&s, "", false) && !sw_settings_set_app(&s, NULL, false));

  s.enabled = false;
  s.width = 8.5f;
  snprintf(s.pattern, sizeof s.pattern, "zigzag");
  s.inactive = SW_INACTIVE_DIM;
  char *text = sw_settings_format(&s);
  struct sw_settings back;
  sw_settings_init(&back);
  assert(sw_settings_parse(&back, text) == 0);           // its own output is valid
  assert(!back.enabled && back.width == 8.5f && !strcmp(back.pattern, "zigzag"));
  assert(back.inactive == SW_INACTIVE_DIM && back.exception_count == 1);
  assert(!sw_settings_app_on(&back, "chrome-web.whatsapp.com__-Default"));
  free(text);

  sw_settings_set_all(&back, false);
  assert(!back.apps_on && back.exception_count == 0 && !sw_settings_app_on(&back, "firefox"));
  sw_settings_free(&back);
  sw_settings_free(&s);
  puts("PASS: per-app toggles by exact class, all-apps reset, format/parse round trip");
}

// ---- files and the watcher --------------------------------------------------------

static void test_files_and_watch(void) {
  const char *dir = sw_config_dir();
  char expect[256];
  snprintf(expect, sizeof expect, "%s/omarchy-sweaters", g_home);
  assert(!strcmp(dir, expect));

  struct sw_settings s;
  sw_settings_init(&s);
  assert(sw_settings_load(&s) && s.enabled);              // missing file: defaults
  struct sw_watch w;
  char theme[256];
  snprintf(theme, sizeof theme, "%s/state-current", g_home);
  assert(mkdir(theme, 0755) == 0);
  assert(sw_watch_open(&w, dir, sw_charts_dir(), theme));
  assert(sw_watch_read(&w) == 0);

  // The CLI's way: temp file + rename. One SETTINGS change, temp ignored.
  s.width = 20.f;
  assert(sw_settings_save(&s));
  assert(sw_watch_read(&w) == SW_WATCH_SETTINGS);
  struct sw_settings back;
  sw_settings_init(&back);
  assert(sw_settings_load(&back) && back.width == 20.f);
  sw_settings_free(&back);
  char listing[512];
  snprintf(listing, sizeof listing, "%s/settings.conf.tmp.%d", dir, (int)getpid());
  assert(access(listing, F_OK) != 0);                     // no temp left behind

  // An editor writing in place.
  char path[512];
  snprintf(path, sizeof path, "%s/apps.conf", dir);
  write_file(path, "kitty = #336699\n");
  assert(sw_watch_read(&w) == SW_WATCH_APPS);
  // Unrelated files: nothing.
  snprintf(path, sizeof path, "%s/notes.txt", dir);
  write_file(path, "x");
  snprintf(path, sizeof path, "%s/settings.conf.swp", dir);
  write_file(path, "x");
  assert(sw_watch_read(&w) == 0);

  // Charts: a PNG appears; the folder is removed and recreated, and is still
  // watched afterwards.
  snprintf(path, sizeof path, "%s/mine.png", sw_charts_dir());
  write_file(path, "not really a png");
  assert(sw_watch_read(&w) == SW_WATCH_CHARTS);
  assert(unlink(path) == 0);
  assert(rmdir(sw_charts_dir()) == 0);
  assert(sw_watch_read(&w) & SW_WATCH_CHARTS);
  assert(mkdir(sw_charts_dir(), 0755) == 0);
  assert(sw_watch_read(&w) == SW_WATCH_CHARTS);
  write_file(path, "again");
  assert(sw_watch_read(&w) == SW_WATCH_CHARTS);
  unlink(path);
  sw_watch_read(&w);
  // A theme switch: Omarchy rewrites theme.generation; other files there
  // (the background link, icon caches) are not theme changes.
  snprintf(path, sizeof path, "%s/theme.generation", theme);
  write_file(path, "42");
  assert(sw_watch_read(&w) == SW_WATCH_THEME);
  snprintf(path, sizeof path, "%s/icons.revision", theme);
  write_file(path, "1");
  assert(sw_watch_read(&w) == 0);
  sw_watch_close(&w);
  sw_settings_free(&s);
  puts("PASS: settings save atomically; inotify sees settings, apps.conf, charts and theme switches");
}

// ---- commands -----------------------------------------------------------------------

static int cli(const char *a, const char *b, const char *c) {
  char *argv[4] = { (char *)a, (char *)b, (char *)c, NULL };
  int argc = c ? 3 : b ? 2 : 1;
  fflush(stdout);
  fflush(stderr);
  int out = dup(1), err = dup(2);
  int null = open("/dev/null", O_WRONLY);
  dup2(null, 1);                       // keep the commands' chatter, including
  dup2(null, 2);                       // the expected errors, out of the log
  int status = sw_cli_run(argc, argv);
  fflush(stdout);
  fflush(stderr);
  dup2(out, 1);
  dup2(err, 2);
  close(out);
  close(err);
  close(null);
  return status;
}

static void test_cli(void) {
  assert(cli("pause", NULL, NULL) == 0);
  assert(strstr(slurp(sw_settings_path()), "enabled = no"));
  assert(cli("toggle", NULL, NULL) == 0);
  assert(strstr(slurp(sw_settings_path()), "enabled = yes"));
  assert(cli("width", "14", NULL) == 0);
  assert(strstr(slurp(sw_settings_path()), "width = 14"));
  assert(cli("width", "1", NULL) == 2 && cli("width", "12px", NULL) == 2);
  assert(strstr(slurp(sw_settings_path()), "width = 14"));       // unchanged by errors
  assert(cli("inactive", "dim", NULL) == 0 && cli("inactive", "sepia", NULL) == 2);
  assert(cli("colours", "app", NULL) == 0 && cli("colours", "sepia", NULL) == 2);
  assert(strstr(slurp(sw_settings_path()), "colours = app"));
  assert(cli("colors", "theme", NULL) == 0);
  assert(strstr(slurp(sw_settings_path()), "colours = theme"));
  assert(cli("pattern", "atelier-figma", NULL) == 0);
  assert(cli("pattern", "no-such-chart", NULL) == 2);
  assert(cli("pattern", "none", NULL) == 0);
  assert(cli("app", "off", "kitty") == 0);
  assert(strstr(slurp(sw_settings_path()), "off = kitty"));
  assert(cli("app", "toggle", "kitty") == 0);                     // back on: line gone
  assert(!strstr(slurp(sw_settings_path()), "kitty"));
  assert(cli("app", "sideways", "kitty") == 2);
  assert(cli("apps", "off", NULL) == 0 && cli("app", "on", "firefox") == 0);
  assert(strstr(slurp(sw_settings_path()), "titlebar = on"));      // knitted by default
  assert(cli("titlebar", "off", NULL) == 0);
  assert(strstr(slurp(sw_settings_path()), "titlebar = off"));
  assert(cli("titlebar", "sideways", NULL) == 2 && cli("titlebar", NULL, NULL) == 0);
  assert(strstr(slurp(sw_settings_path()), "titlebar = off"));     // unchanged by errors
  struct sw_settings s;
  sw_settings_init(&s);
  assert(sw_settings_load(&s));
  assert(s.enabled && s.width == 14.f && s.inactive == SW_INACTIVE_DIM);
  assert(!strcmp(s.pattern, "none") && !s.apps_on && sw_settings_app_on(&s, "firefox"));
  assert(!s.titlebar);
  sw_settings_free(&s);
  assert(cli("titlebar", "on", NULL) == 0);
  assert(cli("status", NULL, NULL) == 0 && cli("pattern", NULL, NULL) == 0);
  assert(cli("frobnicate", NULL, NULL) == -1);                    // not a command
  puts("PASS: commands edit settings.conf, reject bad values, leave the file intact");
}

// Built-in colours swapped for the theme's, on a dark palette and none.
static void test_theme_yarns(void) {
  sw_theme_set_palette("accent = \"#88c0d0\"\nbackground = \"#2e3440\"\nforeground = \"#d8dee9\"\n"
                       "red = \"#bf616a\"\ngreen = \"#a3be8c\"\nblue = \"#81a1c1\"\n");
  assert(sw_theme_yarn(0xffe64e70u) == 0xff88c0d0u);          // every app: the accent
  assert(sw_theme_yarn(0xff497641u) == 0xff88c0d0u);
  assert(sw_theme_contrast(KNIT_CREAM, 0xffbf616au) == 0xffd8dee9u);
  uint32_t on_pale = sw_theme_contrast(KNIT_CREAM, 0xffd8dee9u);
  assert(on_pale != 0xffd8dee9u);                             // still shows on a pale yarn
  assert(g_knit_contrast == sw_theme_contrast);
  uint32_t id = sw_theme_palette_id();
  sw_theme_set_palette("background = \"#000000\"\nred = \"#ff0000\"\n");
  assert(sw_theme_palette_id() != id && id);
  assert(sw_theme_yarn(0xffe64e70u) == 0xffe64e70u);          // names no accent
  sw_theme_set_palette(NULL);                                 // no theme: originals
  assert(sw_theme_yarn(0xffe64e70u) == 0xffe64e70u);
  assert(!g_knit_contrast && !sw_theme_palette_id());
  assert(sw_theme_contrast(KNIT_CREAM, 0xffbf616au) == KNIT_CREAM);
  puts("PASS: yarns take the theme's accent, chart colours its closest visible ones");
}

static void test_bar_settings_and_theme(void) {
  struct sw_settings s;
  sw_settings_init(&s);
  assert(!s.bar && !strcmp(s.bar_pattern, "same") && !s.bar_restore[0]);
  // same follows the window pattern; by-app is plain on the bar.
  assert(!strcmp(sw_settings_bar_chart(&s), "atelier-slack"));
  snprintf(s.pattern, sizeof s.pattern, "by-app");
  assert(!strcmp(sw_settings_bar_chart(&s), "none"));
  snprintf(s.pattern, sizeof s.pattern, "zigzag");
  assert(!strcmp(sw_settings_bar_chart(&s), "zigzag"));
  snprintf(s.pattern, sizeof s.pattern, "none");
  assert(!strcmp(sw_settings_bar_chart(&s), "none"));
  snprintf(s.bar_pattern, sizeof s.bar_pattern, "hearts");
  assert(!strcmp(sw_settings_bar_chart(&s), "hearts"));
  snprintf(s.pattern, sizeof s.pattern, "by-app");
  snprintf(s.bar_pattern, sizeof s.bar_pattern, "same");
  assert(s.titlebar);                              // on unless turned off
  int skipped = sw_settings_parse(&s,
      "titlebar = off\ntitlebar = maybe\n"           // the bad line is skipped
      "bar = on\nbar-pattern = zigzag\nbar-restore = glassy\n"
      "bar-restore = sideways\n"        // not a bar background: never passed on
      "bar-pattern = two words\n");
  assert(skipped == 3 && !s.titlebar);
  assert(s.bar && !strcmp(s.bar_pattern, "zigzag") && !strcmp(s.bar_restore, "glassy"));
  char *text = sw_settings_format(&s);
  assert(strstr(text, "bar-restore = glassy"));
  struct sw_settings back;
  sw_settings_init(&back);
  assert(sw_settings_parse(&back, text) == 0);
  assert(back.bar && !strcmp(back.bar_pattern, "zigzag") && !strcmp(back.bar_restore, "glassy"));
  assert(!back.titlebar);
  free(text);
  back.bar_restore[0] = '\0';
  text = sw_settings_format(&back);
  assert(!strstr(text, "bar-restore"));            // nothing to restore: no line
  free(text);
  sw_settings_free(&back);
  sw_settings_free(&s);

  // The theme's bar colours, as the shell resolves them.
  struct sw_bar_colours c;
  sw_theme_parse_bar(
      "[font]\nbackground = \"#ffffff\"\n"       // another section's key
      "[bar]\n# comment\nbackground-alpha = 0.5\n" // a longer key
      "  background = '#2A2A37'\ntext = \"#DCD7BA\"\n",
      "accent = \"#000000\"\nbackground = \"#1f1f28\"\nforeground = \"#c8c093\"\n", &c);
  assert(c.background == 0xff2a2a37u && c.text == 0xffdcd7bau && c.contrast == 0xff1f1f28u);
  sw_theme_parse_bar(NULL, "background = \"#101010\"\nforeground = \"#eeeeee\"\n", &c);
  assert(c.background == 0xff101010u && c.text == 0xffeeeeeeu && c.contrast == 0xff101010u);
  sw_theme_parse_bar("[bar]\nbackground = \"#12345\"\n", "background = \"#1234567\"\n", &c);
  assert(c.background == SW_THEME_FALLBACK && c.text == SW_THEME_FALLBACK_TEXT);   // malformed
  sw_theme_parse_bar(NULL, NULL, &c);
  assert(c.background == SW_THEME_FALLBACK && c.contrast == SW_THEME_FALLBACK);

  // The yarn is whichever colour the bar's text is not.
  struct sw_bar_colours k = { .background = 0xff2a2a37u, .text = 0xffdcd7bau,
                              .contrast = 0xff1f1f28u };
  assert(sw_theme_yarn_for_answer(&k, "#1f1f28") == 0xffdcd7bau);   // dark text: light yarn
  assert(sw_theme_yarn_for_answer(&k, "#1F1F28") == 0xffdcd7bau);
  assert(sw_theme_yarn_for_answer(&k, "#dcd7ba") == 0xff2a2a37u);   // light text: dark yarn
  assert(sw_theme_yarn_for_answer(&k, "mist") == 0xff2a2a37u);      // mist is light text
  assert(sw_theme_yarn_for_answer(&k, "") == 0xff2a2a37u);          // no sampler
  assert(sw_theme_yarn_for_answer(&k, NULL) == 0xff2a2a37u);

  // The middle tone keeps both possible text colours readable, equally.
  uint32_t mid = sw_theme_middle(&k);
  assert(mid != k.text && mid != k.contrast);
  {
    const char *agree[] = { "#1f1f28", "#1f1f28", "#1f1f28", "#1f1f28" };
    const char *differ[] = { "#1f1f28", "#dcd7ba", "#1f1f28", "#1f1f28" };
    const char *misty[] = { "mist", "mist", "mist", "mist" };
    const char *partial[] = { "#1f1f28", "", "#1f1f28", "#1f1f28" };
    const char *none[] = { "" };
    assert(sw_theme_choose_yarn(&k, agree, 4) == 0xffdcd7bau);      // sure: theme yarn
    assert(sw_theme_choose_yarn(&k, differ, 4) == mid);             // uneven wallpaper
    assert(sw_theme_choose_yarn(&k, misty, 4) == mid);              // mist: unknowable
    assert(sw_theme_choose_yarn(&k, partial, 4) == mid);            // a third failed
    assert(sw_theme_choose_yarn(&k, none, 1) == 0xff2a2a37u);       // no sampler
    assert(strstr(sw_theme_last_answer(), "no sampler"));
  }

  // The sampler itself, replaced by stubs: agreement, disagreement by span,
  // a failure, a hang, a missing program.
  char stub[512];
  snprintf(stub, sizeof stub, "%s/sampler", g_home);
  write_file(stub, "#!/bin/sh\n[ \"$1 $2 $3 $4\" = 'top 24 #dcd7ba #1f1f28' ] && echo '#1f1f28'\n");
  assert(chmod(stub, 0755) == 0);
  setenv("SW_BAR_TEXT_COLOR", stub, 1);
  assert(sw_theme_bar_yarn(&k, "top", 24) == 0xffdcd7bau);
  assert(strstr(sw_theme_last_answer(), "agreed #1f1f28"));
  // argv: edge px text contrast --spans SPANS: every third, in one run.
  write_file(stub, "#!/bin/sh\n[ \"$6\" = 0-0.34,0.33-0.67,0.66-1 ] && echo mist || echo '#1f1f28'\n");
  assert(sw_theme_bar_yarn(&k, "top", 24) == mid);                  // a busy patch somewhere
  assert(strstr(sw_theme_last_answer(), "uncertain"));
  write_file(stub, "#!/bin/sh\necho '#1f1f28'\nexit 3\n");
  assert(sw_theme_bar_yarn(&k, "top", 24) == 0xff2a2a37u);         // failed: dark yarn
  write_file(stub, "#!/bin/sh\nexec sleep 30\n");
  sw_theme_sampler_timeout_ms = 1000;
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  assert(sw_theme_bar_yarn(&k, "top", 24) == 0xff2a2a37u);         // hung: killed
  clock_gettime(CLOCK_MONOTONIC, &t1);
  assert(t1.tv_sec - t0.tv_sec < 4);

  // As a job: starting never waits for the sampler, a newer question drops the
  // older one, and the answer arrives through the fd.
  struct sw_yarn_job job = SW_YARN_JOB_NONE;
  uint32_t yarn = 0;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  assert(sw_yarn_job_start(&job, &k, "top", 24));                  // hangs
  write_file(stub, "#!/bin/sh\necho '#1f1f28'\n");
  assert(sw_yarn_job_start(&job, &k, "top", 24));                  // replaces it
  clock_gettime(CLOCK_MONOTONIC, &t1);
  assert((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000 < 500);
  struct pollfd ready = { .fd = job.fd, .events = POLLIN };
  assert(poll(&ready, 1, 5000) == 1);
  assert(sw_yarn_job_finish(&job, &yarn) && yarn == 0xffdcd7bau);
  assert(strstr(sw_theme_last_answer(), "agreed #1f1f28"));
  assert(job.fd == -1 && !job.pid && !sw_yarn_job_finish(&job, &yarn));
  assert(waitpid(-1, NULL, WNOHANG) < 0);                          // no zombies

  setenv("SW_BAR_TEXT_COLOR", "/nonexistent/sampler", 1);
  assert(sw_theme_bar_yarn(&k, "top", 24) == 0xff2a2a37u);         // missing
  unsetenv("SW_BAR_TEXT_COLOR");
  puts("PASS: bar settings round trip; yarn contrasts with sure text, middle tone when unsure; failures fall back");
}

// `bar on` makes the Omarchy bar transparent and remembers its background
// once; `bar off` restores it. A stub stands in for `omarchy`.
static void test_cli_bar(void) {
  char stub[512], log[512], current[512];
  snprintf(stub, sizeof stub, "%s/omarchy-stub", g_home);
  snprintf(log, sizeof log, "%s/omarchy.log", g_home);
  snprintf(current, sizeof current, "%s/bar-background", g_home);
  char script[2048];
  snprintf(script, sizeof script,
      "#!/bin/sh\n"
      "echo \"$*\" >>'%s'\n"
      "if [ \"$*\" = 'bar background' ]; then cat '%s'; exit 0; fi\n"
      "if [ \"$1 $2\" = 'bar background' ]; then echo \"$3\" >'%s'; fi\n",
      log, current, current);
  write_file(stub, script);
  assert(chmod(stub, 0755) == 0);
  setenv("SW_OMARCHY", stub, 1);
  write_file(current, "glassy\n");

  assert(cli("bar", "on", NULL) == 0);
  assert(strstr(slurp(current), "none"));                         // made transparent
  assert(strstr(slurp(sw_settings_path()), "bar = on"));
  assert(strstr(slurp(sw_settings_path()), "bar-restore = glassy"));
  // A second `bar on` must not remember "none" over "glassy".
  assert(cli("bar", "on", "zigzag") == 0);
  assert(strstr(slurp(sw_settings_path()), "bar-restore = glassy"));
  assert(strstr(slurp(sw_settings_path()), "bar-pattern = zigzag"));
  assert(cli("bar", "pattern", "no-such-chart") == 2 && cli("bar", "pattern", NULL) == 2);
  assert(cli("bar", "pattern", "none") == 0 && cli("bar", "sideways", NULL) == 2);
  assert(cli("bar", NULL, NULL) == 0);
  assert(cli("bar", "off", NULL) == 0);
  assert(strstr(slurp(current), "glassy"));                       // put back
  assert(strstr(slurp(sw_settings_path()), "bar = off"));
  assert(!strstr(slurp(sw_settings_path()), "bar-restore"));

  // A bar that was already transparent: nothing to remember or restore.
  write_file(current, "none\n");
  write_file(log, "");
  assert(cli("bar", "on", NULL) == 0 && cli("bar", "off", NULL) == 0);
  assert(!strstr(slurp(log), "bar background none") && !strstr(slurp(log), "bar background glassy"));
  unsetenv("SW_OMARCHY");
  puts("PASS: bar on makes the bar transparent and remembers it once; bar off restores it");
}

static void test_instance(void) {
  assert(!sw_daemon_running());
  char path[512];
  snprintf(path, sizeof path, "%s/omarchy-sweaters.lock", g_home);
  int fd = open(path, O_RDWR | O_CREAT, 0600);
  assert(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0);  // what a daemon holds
  assert(sw_daemon_running());
  close(fd);
  assert(!sw_daemon_running());
  puts("PASS: a running daemon is detected through its lock, and only then");
}

int main(void) {
  assert(mkdtemp(g_home));
  setenv("XDG_CONFIG_HOME", g_home, 1);
  setenv("XDG_RUNTIME_DIR", g_home, 1);
  test_parse();
  test_toggles_and_roundtrip();
  test_files_and_watch();
  test_cli();
  test_theme_yarns();
  test_bar_settings_and_theme();
  test_cli_bar();
  test_instance();
  char cmd[256];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_home);
  assert(system(cmd) == 0);
  puts("Config tests passed.");
  return 0;
}
