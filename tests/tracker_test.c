// Phase 3 gate: scripted IPC fixtures drive the tracker, and state follows
// windows opening, closing, moving and changing focus, with no compositor.
//
// tests/fixtures/{clients,monitors}.json are real Hyprland 0.57 replies with
// titles and identifiers replaced. The scenarios build smaller replies in the
// same shape. The last tests run the IPC client and the live loop against a
// fake Hyprland serving both sockets from a temporary directory.

#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "hypr/ipc.h"
#include "knit/apps.h"
#include "track/appid.h"
#include "track/live.h"
#include "track/tracker.h"

// ---- recording listener -------------------------------------------------------

#define LOG_MAX 64

struct log {
  int added, removed, changed;
  uint64_t removed_addr[LOG_MAX];
  struct { uint64_t addr; unsigned what; } change[LOG_MAX];
};

static void on_added(void *ctx, const struct sw_window *w) {
  (void)w;
  ((struct log *)ctx)->added++;
}

static void on_removed(void *ctx, uint64_t address) {
  struct log *l = ctx;
  if (l->removed < LOG_MAX) l->removed_addr[l->removed] = address;
  l->removed++;
}

static void on_changed(void *ctx, const struct sw_window *w, unsigned what) {
  struct log *l = ctx;
  if (l->changed < LOG_MAX) {
    l->change[l->changed].addr = w->address;
    l->change[l->changed].what = what;
  }
  l->changed++;
}

// All change bits reported for `addr` since the log was last cleared.
static unsigned changes_for(const struct log *l, uint64_t addr) {
  unsigned what = 0;
  for (int i = 0; i < l->changed && i < LOG_MAX; i++)
    if (l->change[i].addr == addr) what |= l->change[i].what;
  return what;
}

static void start(struct sw_tracker *t, struct log *l) {
  memset(l, 0, sizeof *l);
  sw_tracker_init(t, (struct sw_tracker_listener){
      .ctx = l, .added = on_added, .removed = on_removed, .changed = on_changed });
}

static void clear(struct log *l) { memset(l, 0, sizeof *l); }

// ---- JSON builders, same shape as Hyprland's replies ----------------------------

struct client {
  uint64_t addr;
  const char *cls;
  int x, y, w, h, ws, mon, fullscreen, history;
  bool floating, pinned, hidden;
  bool untagged;   // lacks Omarchy's titlebar tag (most windows carry it)
  bool pip;        // tagged picture-in-picture, which Omarchy keeps bare
};

static char *clients_json(const struct client *c, int n) {
  size_t cap = 512 + (size_t)n * 512;
  char *s = malloc(cap);
  assert(s);
  size_t len = (size_t)snprintf(s, cap, "[");
  for (int i = 0; i < n; i++)
    len += (size_t)snprintf(s + len, cap - len,
        "%s{\"address\":\"0x%llx\",\"mapped\":true,\"hidden\":%s,\"at\":[%d,%d],"
        "\"size\":[%d,%d],\"workspace\":{\"id\":%d,\"name\":\"%d\"},\"floating\":%s,"
        "\"pseudo\":false,\"monitor\":%d,\"class\":\"%s\",\"title\":\"t, with \\\"quotes\\\"\","
        "\"initialClass\":\"%s\",\"pinned\":%s,\"fullscreen\":%d,\"focusHistoryID\":%d,"
        "\"tags\":[%s]}",
        i ? "," : "", (unsigned long long)c[i].addr, c[i].hidden ? "true" : "false",
        c[i].x, c[i].y, c[i].w, c[i].h, c[i].ws, c[i].ws, c[i].floating ? "true" : "false",
        c[i].mon, c[i].cls, c[i].cls, c[i].pinned ? "true" : "false", c[i].fullscreen,
        c[i].history,
        c[i].untagged ? "\"terminal*\""
        : c[i].pip    ? "\"pip*\",\"omarchy-titlebar*\""
                      : "\"terminal*\",\"omarchy-titlebar*\"");
  snprintf(s + len, cap - len, "]");
  return s;
}

struct monitor { int id; int x, w, h; float scale; int transform, ws, special; };

static char *monitors_json(const struct monitor *m, int n) {
  char *s = malloc(4096);
  assert(s);
  size_t len = (size_t)snprintf(s, 4096, "[");
  for (int i = 0; i < n; i++) {
    char special[64] = "{\"address\":\"\",\"type\":\"\",\"name\":\"\"}";
    if (m[i].special)
      snprintf(special, sizeof special, "{\"id\":%d,\"name\":\"special:scratch\"}", m[i].special);
    len += (size_t)snprintf(s + len, 4096 - len,
        "%s{\"id\":%d,\"name\":\"OUT-%d\",\"x\":%d,\"y\":0,\"width\":%d,\"height\":%d,"
        "\"scale\":%.2f,\"transform\":%d,\"activeWorkspace\":{\"id\":%d,\"name\":\"%d\"},"
        "\"specialWorkspace\":%s,\"disabled\":false}",
        i ? "," : "", m[i].id, m[i].id, m[i].x, m[i].w, m[i].h, m[i].scale,
        m[i].transform, m[i].ws, m[i].ws, special);
  }
  snprintf(s + len, 4096 - len, "]");
  return s;
}

static void apply_clients(struct sw_tracker *t, const struct client *c, int n, double now) {
  char *json = clients_json(c, n);
  assert(sw_tracker_apply_clients(t, json, now));
  free(json);
}

static void apply_monitors(struct sw_tracker *t, const struct monitor *m, int n) {
  char *json = monitors_json(m, n);
  assert(sw_tracker_apply_monitors(t, json));
  free(json);
}

static char *read_file(const char *path) {
  FILE *f = fopen(path, "rb");
  assert(f);
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *s = malloc((size_t)n + 1);
  assert(s && fread(s, 1, (size_t)n, f) == (size_t)n);
  s[n] = '\0';
  fclose(f);
  return s;
}

static const struct sw_window *win(const struct sw_tracker *t, uint64_t addr) {
  const struct sw_window *w = sw_tracker_find(t, addr);
  assert(w);
  return w;
}

#define A 0xa1
#define B 0xb2
#define C 0xc3
#define D 0xd4
#define E 0xe5

static const struct monitor k_one[] = {{0, 0, 1920, 1080, 1.25f, 0, 1, 0}};

// ---- app names ----------------------------------------------------------------------

static void test_app_names(void) {
  static const struct { const char *cls, *app, *chart; } cases[] = {
    { "com.microsoft.VSCode",                 "Code",            "atelier-vscode" },
    { "code-oss",                             "Code",            "atelier-vscode" },
    { "chromium",                             "chromium",        "atelier-chrome" },
    { "google-chrome",                        "Google Chrome",   "atelier-chrome" },
    { "firefox",                              "firefox",         "atelier-firefox" },
    { "com.mitchellh.ghostty",                "ghostty",         "atelier-ghostty" },
    { "spotify",                              "spotify",         "atelier-spotify" },
    { "chrome-web.whatsapp.com__-Default",    "WhatsApp",        "atelier-whatsapp" },
    { "chrome-chatgpt.com__-Default",         "ChatGPT",         "atelier-chatgpt" },
    { "chrome-discord.com__channels_@me-Default", "Discord",     "checker" },
    { "chrome-open.spotify.com__-Default",    "Spotify",         "atelier-spotify" },
    { "chrome-app.zoom.us__wc_home-Default",  "zoom.us",         "atelier-zoom" },
    { "chrome-www.notion.so__-Default",       "Notion",          "atelier-notion" },
    { "brave-web.whatsapp.com__-Default",     "WhatsApp",        "atelier-whatsapp" },
  };
  for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    char app[64];
    sweater_app_name(cases[i].cls, app, sizeof app);
    if (strcmp(app, cases[i].app) != 0) {
      fprintf(stderr, "%s -> %s, want %s\n", cases[i].cls, app, cases[i].app);
      abort();
    }
    const struct app_rule *rule = knit_app_rule(app);
    assert(rule && strcmp(rule->chart, cases[i].chart) == 0);
  }
  // A web app without a sweater keeps its host and is NOT dressed as Chrome,
  // which a raw prefix match on "chrome-" would do.
  char app[64];
  sweater_app_name("chrome-maps.google.com__-Default", app, sizeof app);
  assert(strcmp(app, "maps.google.com") == 0 && knit_app_rule(app) == NULL);
  assert(knit_app_rule("chrome-maps.google.com__-Default") != NULL); // the trap
  // "notion.so" must not match "xnotion.so": subdomains only on a dot.
  sweater_app_name("chrome-xnotion.so__-Default", app, sizeof app);
  assert(strcmp(app, "xnotion.so") == 0);
  // Unknown classes pass through for user rules; no sweater by default.
  sweater_app_name("kitty", app, sizeof app);
  assert(strcmp(app, "kitty") == 0 && knit_app_rule(app) == NULL);
  sweater_app_name(NULL, app, sizeof app);
  assert(app[0] == '\0');
  sweater_app_name("chrome-__-Default", app, sizeof app); // empty host
  assert(strcmp(app, "chrome-__-Default") == 0);
  char tiny[4];
  sweater_app_name("com.microsoft.VSCode", tiny, sizeof tiny);
  assert(strcmp(tiny, "Cod") == 0);
  puts("PASS: Wayland classes and web apps map to the right sweaters");
}

// ---- real replies ---------------------------------------------------------------------

static void test_real_fixtures(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  char *monitors = read_file("tests/fixtures/monitors.json");
  char *clients = read_file("tests/fixtures/clients.json");
  assert(sw_tracker_apply_monitors(&t, monitors));
  assert(t.monitor_count == 1);
  const struct sw_monitor *m = sw_tracker_monitor(&t, 0);
  assert(m && strcmp(m->name, "eDP-1") == 0);
  assert(m->area.w == 1536 && m->area.h == 864);   // 1920x1080 at scale 1.25
  assert(m->active_ws == 1 && m->special_ws == 0); // unset special has no id
  struct sw_hypr_options omarchy = { .bar_enabled = true, .bar_height = 30,
                                     .bar_tag = "omarchy-titlebar" };
  sw_tracker_set_options(&t, &omarchy);
  assert(sw_tracker_apply_clients(&t, clients, 0));
  assert(t.count == 4 && l.added == 4);
  for (int i = 0; i < t.count; i++)          // all tagged, none floating
    assert(t.windows[i].tagged && t.windows[i].frame.y == t.windows[i].rect.y);
  const struct sw_window *code = win(&t, 0x5a0000000a10);
  assert(strcmp(code->app, "Code") == 0);
  assert(code->rect.x == 12 && code->rect.y == 36 && code->rect.w == 1512 && code->rect.h == 816);
  assert(code->shown && code->focused);             // ws 1 is active; history 0
  const struct sw_window *web = win(&t, 0x5a0000000b20);
  assert(strcmp(web->app, "WhatsApp") == 0 && !web->shown && !web->focused);
  assert(!win(&t, 0x5a0000000c30)->shown && !win(&t, 0x5a0000000d40)->shown);
  free(monitors);
  free(clients);
  sw_tracker_free(&t);
  puts("PASS: real Hyprland 0.57 replies: scaled monitor, four clients, focus, visibility");
}

// ---- scenarios --------------------------------------------------------------------------

static void test_open_close_focus(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  apply_monitors(&t, k_one, 1);
  struct client c[] = {
    { A, "code-oss", 10, 40, 700, 800, 1, 0, 0, 0, false, false, false, false, false },
    { B, "firefox", 720, 40, 700, 800, 1, 0, 0, 1, false, false, false, false, false },
  };
  apply_clients(&t, c, 2, 0);
  assert(l.added == 2 && win(&t, A)->focused && !win(&t, B)->focused);
  assert(win(&t, A)->shown && win(&t, B)->shown);

  // Focus follows the event at once, both windows told.
  clear(&l);
  sw_tracker_apply_event(&t, "activewindowv2", "b2", 10);
  assert(!win(&t, A)->focused && win(&t, B)->focused);
  assert(changes_for(&l, A) == SW_CHANGE_FOCUS && changes_for(&l, B) == SW_CHANGE_FOCUS);

  // A later snapshot's focus history must not undo the event.
  clear(&l);
  apply_clients(&t, c, 2, 20);   // history still says A
  assert(win(&t, B)->focused && l.changed == 0);

  // An empty activewindowv2: nothing focused.
  sw_tracker_apply_event(&t, "activewindowv2", "", 30);
  assert(!win(&t, A)->focused && !win(&t, B)->focused);
  sw_tracker_apply_event(&t, "activewindowv2", "a1", 35);

  // openwindow only asks for a snapshot; the snapshot brings the window.
  clear(&l);
  sw_tracker_apply_event(&t, "openwindow", "c3,1,kitty,~", 40);
  assert(t.clients_stale && l.added == 0);
  struct client c3[] = { c[0], c[1], { C, "kitty", 10, 440, 700, 400, 1, 0, 0, 2, false, false, false, false, false } };
  c3[0].h = 390;   // tiling reflows the window it split
  apply_clients(&t, c3, 3, 50);
  assert(!t.clients_stale && l.added == 1 && t.count == 3);
  assert(win(&t, C)->shown);

  // closewindow drops the window at once, before any snapshot.
  clear(&l);
  sw_tracker_apply_event(&t, "closewindow", "c3", 60);
  assert(t.count == 2 && l.removed == 1 && l.removed_addr[0] == C);
  assert(sw_tracker_find(&t, C) == NULL && t.clients_stale);

  // Closing the focused window leaves nothing focused.
  sw_tracker_apply_event(&t, "closewindow", "a1", 70);
  assert(t.active == 0 && t.count == 1 && !win(&t, B)->focused);
  sw_tracker_free(&t);
  puts("PASS: open, close and focus follow events immediately; snapshots do not undo focus");
}

static void test_missed_events(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  apply_monitors(&t, k_one, 1);
  struct client c[] = {
    { A, "code-oss", 10, 40, 700, 800, 1, 0, 0, 0, false, false, false, false, false },
    { B, "firefox", 720, 40, 700, 800, 1, 0, 0, 1, false, false, false, false, false },
  };
  apply_clients(&t, c, 2, 0);
  // Neither the closewindow for A nor the openwindow for C arrived.
  clear(&l);
  struct client next[] = { c[1], { C, "kitty", 10, 40, 700, 800, 1, 0, 0, 2, false, false, false, false, false } };
  apply_clients(&t, next, 2, 50);
  assert(l.removed == 1 && l.removed_addr[0] == A && l.added == 1);
  assert(t.count == 2 && sw_tracker_find(&t, A) == NULL && win(&t, C)->shown);
  // Malformed replies change nothing.
  clear(&l);
  assert(!sw_tracker_apply_clients(&t, "{\"not\":\"an array\"}", 60));
  assert(!sw_tracker_apply_clients(&t, "[{\"address\":", 60));
  assert(!sw_tracker_apply_monitors(&t, "garbage"));
  assert(t.count == 2 && t.monitor_count == 1 && l.added + l.removed + l.changed == 0);
  // Unknown events are ignored.
  sw_tracker_apply_event(&t, "bell", "", 70);
  sw_tracker_apply_event(&t, "submap", "resize", 70);
  assert(!t.clients_stale && !t.monitors_stale);
  sw_tracker_free(&t);
  puts("PASS: snapshots recover missed open and close events; bad replies change nothing");
}

static void test_move_and_resize(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  apply_monitors(&t, k_one, 1);
  struct client c[] = { { A, "firefox", 100, 100, 800, 600, 1, 0, 0, 0, .floating = true } };
  apply_clients(&t, c, 1, 0);

  // Dragging: position only. The sweater follows and stays on.
  clear(&l);
  c[0].x = 140; c[0].y = 120;
  apply_clients(&t, c, 1, 50);
  assert(changes_for(&l, A) == SW_CHANGE_GEOMETRY);
  assert(win(&t, A)->shown && !win(&t, A)->resizing);

  // Live resize: hidden while the size keeps changing...
  clear(&l);
  c[0].w = 820;
  apply_clients(&t, c, 1, 100);
  assert(changes_for(&l, A) == (SW_CHANGE_GEOMETRY | SW_CHANGE_SHOWN));
  assert(!win(&t, A)->shown && win(&t, A)->resizing);
  c[0].w = 860;
  apply_clients(&t, c, 1, 150);
  assert(sw_tracker_tick(&t, 249));          // 99 ms since the last change
  assert(!win(&t, A)->shown);
  // ...and back once it has held one size for the settle time.
  clear(&l);
  apply_clients(&t, c, 1, 200);              // same size: no new resize
  assert(!sw_tracker_tick(&t, 150 + SW_RESIZE_SETTLE_MS));
  assert(win(&t, A)->shown && !win(&t, A)->resizing);
  assert(changes_for(&l, A) == SW_CHANGE_SHOWN);
  assert(!sw_tracker_tick(&t, 1000));        // idle: nothing pending
  sw_tracker_free(&t);
  puts("PASS: moving keeps the sweater on; resizing hides it until the size settles");
}

static void test_workspaces(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  apply_monitors(&t, k_one, 1);
  struct client c[] = {
    { A, "code-oss", 10, 40, 700, 800, 1, 0, 0, 0, false, false, false, false, false },
    { B, "firefox", 10, 40, 700, 800, 2, 0, 0, 1, false, false, false, false, false },
    { C, "spotify", 900, 40, 400, 300, 3, 0, 0, 2, .floating = true, .pinned = true },
  };
  apply_clients(&t, c, 3, 0);
  assert(win(&t, A)->shown && !win(&t, B)->shown);
  assert(win(&t, C)->shown);                 // pinned: on every workspace

  // workspacev2 says "ask the monitors"; the monitors reply flips visibility.
  clear(&l);
  sw_tracker_apply_event(&t, "workspacev2", "2,2", 10);
  assert(t.monitors_stale && l.changed == 0);
  struct monitor m2 = k_one[0]; m2.ws = 2;
  apply_monitors(&t, &m2, 1);
  assert(!t.monitors_stale);
  assert(!win(&t, A)->shown && win(&t, B)->shown && win(&t, C)->shown);
  assert(changes_for(&l, A) == SW_CHANGE_SHOWN && changes_for(&l, B) == SW_CHANGE_SHOWN);
  assert(changes_for(&l, C) == 0);

  // movewindowv2: the sweater leaves with the window before the snapshot.
  clear(&l);
  sw_tracker_apply_event(&t, "movewindowv2", "b2,5,5", 20);
  assert(!win(&t, B)->shown && win(&t, B)->workspace == 5 && t.clients_stale);
  assert(changes_for(&l, B) == SW_CHANGE_SHOWN);

  // A special workspace covers the normal one on its monitor.
  clear(&l);
  c[1].ws = 2;
  struct client s[] = { c[0], c[1], c[2], { D, "kitty", 200, 100, 900, 600, -98, 0, 0, 3, false, false, false, false, false } };
  apply_clients(&t, s, 4, 30);
  assert(win(&t, B)->shown && !win(&t, D)->shown);
  struct monitor sp = m2; sp.special = -98;
  apply_monitors(&t, &sp, 1);
  assert(win(&t, D)->shown && !win(&t, B)->shown);
  apply_monitors(&t, &m2, 1);
  assert(!win(&t, D)->shown && win(&t, B)->shown);
  sw_tracker_free(&t);
  puts("PASS: workspace switches, window moves, pinned windows and special workspaces");
}

static void test_fullscreen_and_groups(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  apply_monitors(&t, k_one, 1);
  struct client c[] = {
    { A, "code-oss", 10, 40, 700, 800, 1, 0, 0, 0, false, false, false, false, false },
    { B, "firefox", 720, 40, 700, 800, 1, 0, 0, 1, false, false, false, false, false },
    { C, "spotify", 300, 300, 400, 300, 1, 0, 0, 2, .floating = true },
  };
  apply_clients(&t, c, 3, 0);
  assert(win(&t, A)->shown && win(&t, B)->shown && win(&t, C)->shown);

  // Maximized keeps its own sweater and covers everything else.
  c[0].fullscreen = SW_FS_MAXIMIZED;
  apply_clients(&t, c, 3, 10);
  assert(win(&t, A)->shown && !win(&t, B)->shown && !win(&t, C)->shown);
  // True fullscreen leaves no room for one at all.
  c[0].fullscreen = SW_FS_FULLSCREEN;
  apply_clients(&t, c, 3, 20);
  assert(!win(&t, A)->shown && !win(&t, B)->shown && !win(&t, C)->shown);
  c[0].fullscreen = SW_FS_NONE;
  apply_clients(&t, c, 3, 30);
  assert(win(&t, A)->shown && win(&t, B)->shown && win(&t, C)->shown);

  // Grouped (tabbed) windows: only the visible tab wears one.
  c[1].hidden = true;
  apply_clients(&t, c, 3, 40);
  assert(win(&t, A)->shown && !win(&t, B)->shown);

  // Fullscreen on another workspace does not reach this one.
  struct client d[] = { c[0], { D, "kitty", 0, 0, 1536, 864, 2, 0, SW_FS_FULLSCREEN, 3, false, false, false, false, false } };
  apply_clients(&t, d, 2, 50);
  assert(win(&t, A)->shown);
  sw_tracker_free(&t);
  puts("PASS: fullscreen and maximized windows cover their workspace; hidden tabs stay bare");
}

static void test_monitors(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  // A landscape laptop and a portrait monitor (transform 1) to its right.
  struct monitor m[] = {
    { 0, 0, 1920, 1080, 1.25f, 0, 1, 0 },
    { 1, 1536, 1920, 1080, 1.0f, 1, 4, 0 },
  };
  apply_monitors(&t, m, 2);
  const struct sw_monitor *portrait = sw_tracker_monitor(&t, 1);
  assert(portrait->area.x == 1536 && portrait->area.w == 1080 && portrait->area.h == 1920);
  struct client c[] = {
    { A, "code-oss", 10, 40, 700, 800, 1, 0, 0, 0, false, false, false, false, false },
    { B, "firefox", 1546, 40, 1000, 1800, 4, 1, 0, 1, false, false, false, false, false },
  };
  apply_clients(&t, c, 2, 0);
  assert(win(&t, A)->shown && win(&t, B)->shown);   // both outputs' workspaces
  // Moving a window to the other output says so.
  clear(&l);
  c[0].x = 1600; c[0].mon = 1; c[0].ws = 4;
  apply_clients(&t, c, 2, 10);
  assert(changes_for(&l, A) & SW_CHANGE_MONITOR);
  // Unplugging the portrait monitor: its workspace is no longer on screen.
  sw_tracker_apply_event(&t, "monitorremovedv2", "1,OUT-1,desc", 20);
  assert(t.monitors_stale && t.clients_stale);
  apply_monitors(&t, m, 1);
  assert(!win(&t, B)->shown);
  sw_tracker_free(&t);
  puts("PASS: two outputs, a rotated one, moving between them, and unplugging");
}

// ---- titlebars ----------------------------------------------------------------------

static void test_titlebars(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  apply_monitors(&t, k_one, 1);
  struct client c[] = {
    { A, "kitty", 200, 150, 640, 400, 1, 0, 0, 0, .floating = true },
    { B, "code-oss", 12, 36, 700, 800, 1, 0, 0, 1, false, false, false, false, false },
    { C, "chromium", 300, 300, 500, 300, 1, 0, 0, 2, .floating = true, .untagged = true },
  };
  apply_clients(&t, c, 3, 0);
  // No titlebar plugin known yet: frames are the client areas.
  assert(memcmp(&win(&t, A)->frame, &win(&t, A)->rect, sizeof(struct sw_rect)) == 0);

  // Omarchy's hyprbars: floating + tagged windows get a 30 px bar on top.
  clear(&l);
  struct sw_hypr_options o = { .rounding = 0, .bar_enabled = true, .bar_height = 30,
                               .bar_tag = "omarchy-titlebar" };
  sw_tracker_set_options(&t, &o);
  assert(t.clients_stale);                  // tags must be reread
  apply_clients(&t, c, 3, 10);
  const struct sw_window *a = win(&t, A);
  assert(a->frame.x == 200 && a->frame.y == 120 && a->frame.w == 640 && a->frame.h == 430);
  assert(changes_for(&l, A) & SW_CHANGE_GEOMETRY);
  assert(win(&t, B)->frame.y == 36);        // tiled: no bar
  assert(win(&t, C)->frame.y == 300);       // self-framed browser: no tag, no bar
  assert(changes_for(&l, B) == 0 && changes_for(&l, C) == 0);

  // Tiling the window takes its bar away; floating it brings it back.
  clear(&l);
  c[0].floating = false;
  apply_clients(&t, c, 3, 20);
  assert(win(&t, A)->frame.y == 150 && (changes_for(&l, A) & SW_CHANGE_STACK));
  c[0].floating = true;
  apply_clients(&t, c, 3, 30);
  assert(win(&t, A)->frame.y == 120);

  // Stock hyprbars has no tag option: every window has a bar.
  struct sw_hypr_options stock = { .bar_enabled = true, .bar_height = 24 };
  sw_tracker_set_options(&t, &stock);
  assert(win(&t, B)->frame.y == 12 && win(&t, C)->frame.y == 276);
  // Disabled: no bars at all, and the change is reported at once.
  clear(&l);
  struct sw_hypr_options off = { .rounding = 8 };
  sw_tracker_set_options(&t, &off);
  assert(win(&t, A)->frame.y == 150 && t.options.rounding == 8);
  assert(changes_for(&l, A) & SW_CHANGE_GEOMETRY);
  // A config reload asks for all three again.
  sw_tracker_apply_event(&t, "configreloaded", "", 40);
  assert(t.options_stale && t.clients_stale && t.monitors_stale);
  sw_tracker_free(&t);
  puts("PASS: hyprbars titlebars: floating tagged windows only, stock bars, toggles, reload");
}

// Windows Omarchy's rules give `hyprbars:no_bar` still carry the titlebar tag:
// the frame and the knitted titlebar must not assume a bar they do not have.
// Browsers are not among them: set to the system title bar, as Omarchy sets
// them, they ask for one and get it.
static void test_bare_windows(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  apply_monitors(&t, k_one, 1);
  struct sw_hypr_options o = { .bar_enabled = true, .bar_height = 30,
                               .bar_tag = "omarchy-titlebar", .bar_color = 0xff2c2c2cu,
                               .bar_text = 0xffc2c2b0u, .bar_padding = 10,
                               .bar_button_padding = 8, .bar_buttons_right = true };
  sw_tracker_set_options(&t, &o);
  struct client c[] = {
    { A, "com.microsoft.VSCode", 100, 100, 600, 400, 1, 0, 0, 0, .floating = true },
    { B, "chromium", 120, 120, 600, 400, 1, 0, 0, 1, .floating = true },
    { C, "Brave-browser", 140, 140, 600, 400, 1, 0, 0, 2, .floating = true },
    { D, "WebcamOverlay-small", 160, 160, 200, 150, 1, 0, 0, 3, .floating = true },
    { E, "mpv", 180, 180, 400, 300, 1, 0, 0, 4, .floating = true, .pip = true },
  };
  apply_clients(&t, c, 5, 0);
  const struct sw_window *a = win(&t, A);
  assert(a->titlebar && !a->no_bar && a->frame.y == 70 && a->frame.h == 430);
  const uint64_t browsers[] = { B, C };
  for (size_t i = 0; i < sizeof browsers / sizeof browsers[0]; i++) {
    const struct sw_window *w = win(&t, browsers[i]);
    assert(w->titlebar && !w->no_bar && w->frame.y == w->rect.y - 30);
  }
  const uint64_t bare[] = { D, E };
  for (size_t i = 0; i < sizeof bare / sizeof bare[0]; i++) {
    const struct sw_window *w = win(&t, bare[i]);
    assert(w->tagged && w->no_bar && !w->titlebar);
    assert(memcmp(&w->frame, &w->rect, sizeof w->frame) == 0);
  }
  // A whole-name match, as Hyprland's rules: a class that only starts like an
  // overlay keeps its bar.
  struct client lookalike[] = { { A, "WebcamOverlay-smallish", 100, 100, 600, 400, 1, 0, 0, 0, .floating = true } };
  apply_clients(&t, lookalike, 1, 10);
  assert(win(&t, A)->titlebar);

  // A theme switch recolours the bar: windows with one are redrawn, though
  // none of them moved.
  apply_clients(&t, c, 5, 20);
  clear(&l);
  o.bar_color = 0xff3b4252u;
  sw_tracker_set_options(&t, &o);
  assert(changes_for(&l, A) & SW_CHANGE_GEOMETRY);
  assert(changes_for(&l, B) & SW_CHANGE_GEOMETRY);         // a browser's bar too
  assert(changes_for(&l, D) == 0 && changes_for(&l, E) == 0);
  // Options unchanged: nothing to redraw.
  clear(&l);
  sw_tracker_set_options(&t, &o);
  assert(changes_for(&l, A) == 0);
  sw_tracker_free(&t);
  puts("PASS: windows Omarchy keeps bare (pip, webcam) get no titlebar, browsers on the system title bar do; a recolour redraws the rest");
}

// ---- the bar's layer ---------------------------------------------------------------

static void test_layers(void) {
  struct sw_tracker t; struct log l;
  start(&t, &l);
  // Hyprland 0.57's j/layers shape, trimmed: per monitor, per level.
  const char *json =
    "{\"eDP-1\":{\"levels\":{"
      "\"0\":[{\"address\":\"0x1\",\"x\":0,\"y\":0,\"w\":1536,\"h\":864,"
             "\"namespace\":\"omarchy-background\",\"pid\":1}],"
      "\"2\":[{\"address\":\"0x2\",\"x\":0,\"y\":0,\"w\":1536,\"h\":24,"
             "\"namespace\":\"omarchy-bar\",\"pid\":1},"
             "{\"address\":\"0x3\",\"x\":0,\"y\":0,\"w\":1536,\"h\":864,"
             "\"namespace\":\"omarchy-sweaters\",\"pid\":2}]}},"
    "\"HDMI-A-1\":{\"levels\":{\"2\":[{\"x\":1536,\"y\":0,\"w\":1920,\"h\":80,"
             "\"namespace\":\"omarchy-dock\"}]}}}";
  assert(sw_tracker_apply_layers(&t, json));
  assert(t.bar_count == 1);
  const struct sw_bar *b = sw_tracker_bar(&t, "eDP-1");
  assert(b && b->rect.x == 0 && b->rect.y == 0 && b->rect.w == 1536 && b->rect.h == 24);
  assert(sw_tracker_bar(&t, "HDMI-A-1") == NULL);   // a dock is not the bar
  assert(!sw_tracker_apply_layers(&t, "[1,2]") && !sw_tracker_apply_layers(&t, "{"));
  assert(t.bar_count == 1);                         // bad replies change nothing

  // Only the bar's own layer events matter.
  sw_tracker_apply_event(&t, "openlayer", "omarchy-sweaters", 0);
  sw_tracker_apply_event(&t, "closelayer", "omarchy-notifications", 0);
  assert(!t.layers_stale);
  sw_tracker_apply_event(&t, "closelayer", "omarchy-bar", 0);
  assert(t.layers_stale);
  assert(sw_tracker_apply_layers(&t, "{\"eDP-1\":{\"levels\":{}}}"));
  assert(!t.layers_stale && t.bar_count == 0);       // bar hidden: no fabric
  sw_tracker_apply_event(&t, "monitorremovedv2", "1,OUT-1,desc", 0);
  assert(t.layers_stale);
  sw_tracker_free(&t);
  puts("PASS: the Omarchy bar is found in j/layers; only its own layer events count");
}

// ---- event stream splitting ------------------------------------------------------------

struct seen { int n; char ev[8][32]; char data[8][64]; };

static void collect(void *ctx, const char *event, const char *data) {
  struct seen *s = ctx;
  if (s->n < 8) {
    snprintf(s->ev[s->n], sizeof s->ev[0], "%s", event);
    snprintf(s->data[s->n], sizeof s->data[0], "%s", data);
  }
  s->n++;
}

static void test_lines(void) {
  struct hypr_lines lines = {0};
  struct seen s = {0};
  const char *stream = "activewindowv2>>a1\nopenwindow>>c3,1,kitty,a, b>>c\nclosewindow>>c3\n";
  // Feed one byte at a time: every split point a read could produce.
  for (const char *p = stream; *p; p++) hypr_lines_feed(&lines, p, 1, collect, &s);
  assert(s.n == 3);
  assert(strcmp(s.ev[0], "activewindowv2") == 0 && strcmp(s.data[0], "a1") == 0);
  assert(strcmp(s.ev[1], "openwindow") == 0 && strcmp(s.data[1], "c3,1,kitty,a, b>>c") == 0);
  assert(strcmp(s.ev[2], "closewindow") == 0);
  // A partial line waits for its newline.
  memset(&s, 0, sizeof s);
  hypr_lines_feed(&lines, "workspacev2>>2,", 15, collect, &s);
  assert(s.n == 0);
  hypr_lines_feed(&lines, "2\nbell>>\n", 9, collect, &s);
  assert(s.n == 2 && strcmp(s.data[0], "2,2") == 0 && strcmp(s.ev[1], "bell") == 0);
  // An overlong line is dropped whole; the next line is intact.
  memset(&s, 0, sizeof s);
  char *big = malloc(HYPR_LINE_MAX * 2);
  assert(big);
  memset(big, 'x', HYPR_LINE_MAX * 2);
  memcpy(big, "windowtitlev2>>", 15);
  hypr_lines_feed(&lines, big, HYPR_LINE_MAX * 2, collect, &s);
  hypr_lines_feed(&lines, "\nclosewindow>>a1\nno separator\n", 30, collect, &s);
  assert(s.n == 1 && strcmp(s.ev[0], "closewindow") == 0);
  free(big);
  puts("PASS: event lines split correctly across any read boundary; overlong lines dropped");
}

// ---- a fake Hyprland ------------------------------------------------------------------------

static char g_dir[] = "/tmp/sweaters-ipc-XXXXXX";

static int listen_at(const char *name) {
  char err[256];
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  assert(hypr_socket_path(name, addr.sun_path, sizeof addr.sun_path, err, sizeof err));
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  assert(fd >= 0);
  assert(bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0);
  assert(listen(fd, 8) == 0);
  return fd;
}

static void write_all(int fd, const char *s, size_t n) {
  while (n) {
    ssize_t w = write(fd, s, n);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) return;
    s += w;
    n -= (size_t)w;
  }
}

// Serves j/monitors and j/clients on .socket.sock, and plays a script of
// events on .socket2.sock. Once closewindow is sent, clients stop listing B,
// as a real compositor would. Then it hangs up the event socket.
static void fake_hyprland(int req, int evl) {
  struct monitor m = k_one[0];
  struct client c[] = {
    { A, "code-oss", 10, 40, 700, 800, 1, 0, 0, 0, false, false, false, false, false },
    { B, "chrome-chatgpt.com__-Default", 720, 40, 700, 800, 1, 0, 0, 1, false, false, false, false, false },
  };
  int nclients = 2;
  int ev = accept(evl, NULL, NULL);
  const char *script[] = {
    "activewindowv2>>b2\n", "movewin", "dowv2>>b2,1,1\n", "closewindow>>b2\n",
  };
  int step = 0;
  double started = 0;
  for (int tick = 0; tick < 400; tick++) {
    struct pollfd p = { .fd = req, .events = POLLIN };
    if (poll(&p, 1, 5) > 0) {
      int fd = accept(req, NULL, NULL);
      char cmd[64] = {0};
      ssize_t n = read(fd, cmd, sizeof cmd - 1);
      (void)n;
      // What Hyprland would say: the bar-less layer map, and plain text
      // for options this fake does not have.
      char *reply = strcmp(cmd, "j/monitors") == 0 ? monitors_json(&m, 1)
                  : strcmp(cmd, "j/layers") == 0 ? strdup("{}")
                  : strncmp(cmd, "j/getoption", 11) == 0 ? strdup("no such option")
                  : clients_json(c, nclients);
      write_all(fd, reply, strlen(reply));
      free(reply);
      close(fd);
    }
    started += 5;
    // One script step every 50 ms; a step can be half a line.
    if (step < 4 && started >= 50.0 * (step + 1)) {
      write_all(ev, script[step], strlen(script[step]));
      if (step == 3) nclients = 1;
      step++;
    }
    if (step == 4 && started >= 400) break;
  }
  close(ev);
  // Keep answering requests briefly so the client can finish its last poll.
  for (int tick = 0; tick < 20; tick++) {
    struct pollfd p = { .fd = req, .events = POLLIN };
    if (poll(&p, 1, 5) > 0) {
      int fd = accept(req, NULL, NULL);
      char cmd[64] = {0};
      ssize_t n = read(fd, cmd, sizeof cmd - 1);
      (void)n;
      char *reply = clients_json(c, nclients);
      write_all(fd, reply, strlen(reply));
      free(reply);
      close(fd);
    }
  }
  _exit(0);
}

static void test_live_loop(void) {
  assert(mkdtemp(g_dir));
  char hypr[256];
  snprintf(hypr, sizeof hypr, "%s/hypr", g_dir);
  assert(mkdir(hypr, 0700) == 0);
  snprintf(hypr, sizeof hypr, "%s/hypr/test", g_dir);
  assert(mkdir(hypr, 0700) == 0);
  assert(setenv("XDG_RUNTIME_DIR", g_dir, 1) == 0);
  assert(setenv("HYPRLAND_INSTANCE_SIGNATURE", "test", 1) == 0);

  // Paths and failure reporting first.
  char path[108], err[256];
  assert(hypr_socket_path(".socket.sock", path, sizeof path, err, sizeof err));
  assert(strstr(path, "/hypr/test/.socket.sock"));
  assert(hypr_request("j/clients", err, sizeof err) == NULL && strstr(err, "connect"));
  unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
  assert(!hypr_socket_path(".socket.sock", path, sizeof path, err, sizeof err));
  assert(strstr(err, "HYPRLAND_INSTANCE_SIGNATURE"));
  setenv("HYPRLAND_INSTANCE_SIGNATURE", "test", 1);

  int req = listen_at(".socket.sock"), evl = listen_at(".socket2.sock");
  pid_t pid = fork();
  assert(pid >= 0);
  if (pid == 0) fake_hyprland(req, evl);
  close(req);
  close(evl);

  struct sw_tracker t; struct log l;
  start(&t, &l);
  volatile sig_atomic_t stop = 0;
  // The fake hangs up when its script ends, so the loop returns 1.
  assert(sw_live_run(&t, &stop, NULL) == 1);
  int status;
  assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status));

  assert(l.added == 2);                        // both from the first snapshot
  assert(l.removed == 1 && l.removed_addr[0] == B);
  assert(t.count == 1 && win(&t, A)->shown);
  assert(t.active == 0 && !win(&t, A)->focused); // focus went to B, then B closed
  assert(changes_for(&l, B) & SW_CHANGE_FOCUS);

  char sock[256];
  snprintf(sock, sizeof sock, "%s/hypr/test/.socket.sock", g_dir); unlink(sock);
  snprintf(sock, sizeof sock, "%s/hypr/test/.socket2.sock", g_dir); unlink(sock);
  snprintf(sock, sizeof sock, "%s/hypr/test", g_dir); rmdir(sock);
  snprintf(sock, sizeof sock, "%s/hypr", g_dir); rmdir(sock);
  rmdir(g_dir);
  sw_tracker_free(&t);
  puts("PASS: live loop against a fake Hyprland: snapshot, split events, focus, close, hang-up");
}

static void test_poll_interval(void) {
  double now = 100000;
  assert(sw_live_poll_interval(now - 10, now - 10, now) == SW_POLL_FAST_MS);
  assert(sw_live_poll_interval(now - 1000, now - 1000, now) == SW_POLL_MS);
  assert(sw_live_poll_interval(-1e9, now - 1000, now) == SW_POLL_MS);
  assert(sw_live_poll_interval(-1e9, now - SW_POLL_ACTIVE_FOR_MS - 1, now) == SW_POLL_IDLE_MS);
  assert(sw_live_poll_interval(0, 0, now) == SW_POLL_IDLE_MS);
  puts("PASS: poll fast while moving, normal while in use, slow when quiet");
}

int main(void) {
  test_app_names();
  test_real_fixtures();
  test_open_close_focus();
  test_missed_events();
  test_move_and_resize();
  test_workspaces();
  test_fullscreen_and_groups();
  test_monitors();
  test_titlebars();
  test_bare_windows();
  test_layers();
  test_lines();
  test_live_loop();
  test_poll_interval();
  puts("Tracker tests passed.");
  return 0;
}
