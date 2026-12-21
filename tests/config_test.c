// Phase 5: settings, live reload and the control commands, in a temporary
// config home. The watcher runs on real inotify; nothing touches the user's
// ~/.config or needs a compositor.

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cli.h"
#include "config/settings.h"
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
  assert(s.enabled && s.width == 12.f && !strcmp(s.pattern, "by-app"));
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
  assert(sw_watch_open(&w, dir, sw_charts_dir()));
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
  sw_watch_close(&w);
  sw_settings_free(&s);
  puts("PASS: settings save atomically; inotify sees settings, apps.conf and charts, not temp files");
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
  assert(cli("pattern", "atelier-figma", NULL) == 0);
  assert(cli("pattern", "no-such-chart", NULL) == 2);
  assert(cli("pattern", "none", NULL) == 0);
  assert(cli("app", "off", "kitty") == 0);
  assert(strstr(slurp(sw_settings_path()), "off = kitty"));
  assert(cli("app", "toggle", "kitty") == 0);                     // back on: line gone
  assert(!strstr(slurp(sw_settings_path()), "kitty"));
  assert(cli("app", "sideways", "kitty") == 2);
  assert(cli("apps", "off", NULL) == 0 && cli("app", "on", "firefox") == 0);
  struct sw_settings s;
  sw_settings_init(&s);
  assert(sw_settings_load(&s));
  assert(s.enabled && s.width == 14.f && s.inactive == SW_INACTIVE_DIM);
  assert(!strcmp(s.pattern, "none") && !s.apps_on && sw_settings_app_on(&s, "firefox"));
  sw_settings_free(&s);
  assert(cli("status", NULL, NULL) == 0 && cli("pattern", NULL, NULL) == 0);
  assert(cli("frobnicate", NULL, NULL) == -1);                    // not a command
  puts("PASS: commands edit settings.conf, reject bad values, leave the file intact");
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
  test_instance();
  char cmd[256];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_home);
  assert(system(cmd) == 0);
  puts("Config tests passed.");
  return 0;
}
