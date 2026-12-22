#include "daemon.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#include "config/settings.h"
#include "config/theme.h"
#include "config/watch.h"
#include "knit/apps.h"
#include "knit/chart.h"
#include "knit/knit.h"
#include "overlay/overlay.h"
#include "track/live.h"
#include "track/tracker.h"
#include "wayland.h"

// ---- single instance ------------------------------------------------------------

// Two daemons would each draw a full set of sweaters, one over the other.
// The lock is an flock, so it dies with the process: no stale-pidfile cleanup.
static int lock_path(char *out, size_t cap) {
  const char *run = getenv("XDG_RUNTIME_DIR");
  if (!run || !*run) return -1;
  return snprintf(out, cap, "%s/omarchy-sweaters.lock", run) < (int)cap ? 0 : -1;
}

static int take_lock(void) {
  char path[512];
  if (lock_path(path, sizeof path) < 0) return -1;
  int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0) return -1;
  if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
    close(fd);
    return -2;
  }
  return fd;
}

bool sw_daemon_running(void) {
  char path[512];
  if (lock_path(path, sizeof path) < 0) return false;
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  bool held = flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK;
  close(fd);
  return held;
}

// ---- config ----------------------------------------------------------------------

struct daemon {
  struct sw_settings settings;
  float width_override;
  struct sw_watch watch;
  struct sw_overlay *overlay;
  struct sw_live_hooks overlay_hooks;
  const struct sw_tracker *tracker;
  struct sw_bar_colours colours;   // the theme's bar colours
  uint32_t bar_yarn;               // the one that contrasts with the bar's text
  bool yarn_known;                 // chosen, or being chosen by yarn_job
  struct sw_yarn_job yarn_job;
  struct sw_live_source *yarn_source;
  const char *yarn_edge;
  int yarn_size;
  struct sw_bar yarn_bar;          // the bar the yarn was chosen for
};

// Ask which yarn keeps the bar's text readable (see config/theme.h). Only
// while the bar is knitted: the sampler runs ImageMagick, and a user who never
// knits the bar should never pay for it. The answer comes later, through
// yarn_ready; until then the bar keeps the yarn it has.
static void choose_yarn(struct daemon *d) {
  const struct sw_bar *b = d->tracker->bar_count ? &d->tracker->bars[0] : NULL;
  const char *edge = "top";
  int size = 24;
  if (b) {
    const struct sw_monitor *m = NULL;
    for (int i = 0; i < d->tracker->monitor_count; i++)
      if (!strcmp(d->tracker->monitors[i].name, b->monitor)) m = &d->tracker->monitors[i];
    bool across = b->rect.w >= b->rect.h;
    size = across ? b->rect.h : b->rect.w;
    if (m) {
      int y = b->rect.y - m->area.y, x = b->rect.x - m->area.x;
      edge = across ? (y + b->rect.h / 2 < m->area.h / 2 ? "top" : "bottom")
                    : (x + b->rect.w / 2 < m->area.w / 2 ? "left" : "right");
    }
    d->yarn_bar = *b;
  }
  d->yarn_edge = edge;
  d->yarn_size = size;
  d->yarn_known = true;
  if (!sw_yarn_job_start(&d->yarn_job, &d->colours, edge, size)) {
    fprintf(stderr, "omarchy-sweaters: cannot sample the wallpaper: %s\n", strerror(errno));
    d->bar_yarn = d->colours.background;
  }
}

static void log_yarn(const struct daemon *d) {
  // One line per choice (theme, wallpaper or bar change), so a bar whose text
  // went unreadable can be traced in `journalctl --user -u omarchy-sweaters`.
  const char *answer = sw_theme_last_answer();
  fprintf(stderr, "omarchy-sweaters: bar yarn #%06x: sampler %s (theme text #%06x, "
                  "contrast #%06x), %s bar %dpx\n",
          d->bar_yarn & 0xffffffu, answer, d->colours.text & 0xffffffu,
          d->colours.contrast & 0xffffffu, d->yarn_edge, d->yarn_size);
}

static bool wants(void *ctx, const struct sw_window *w) {
  const struct daemon *d = ctx;
  return d->settings.enabled && sw_settings_app_on(&d->settings, w->cls);
}

static void apply_pattern(const struct sw_settings *s) {
  if (!knit_pattern_select(s->pattern)) {
    fprintf(stderr, "omarchy-sweaters: no pattern '%s'; using by-app\n", s->pattern);
    knit_pattern_select("by-app");
  }
}

// The knitted bar: the theme's own bar colour as yarn, plain or charted. Off
// while paused, like every sweater.
static void apply_bar(struct daemon *d) {
  const struct sw_settings *s = &d->settings;
  const char *name = sw_settings_bar_chart(s);
  int chart = -1;
  if (strcmp(name, "none") != 0) {
    chart = knit_chart_index(name);
    if (chart < 0)
      fprintf(stderr, "omarchy-sweaters: no bar pattern '%s'; knitting it plain\n", name);
  }
  bool on = s->enabled && s->bar;
  if (on && !d->yarn_known) choose_yarn(d);
  sw_overlay_set_bar(d->overlay, on, d->bar_yarn, chart);
}

static void apply_settings(struct daemon *d) {
  const struct sw_settings *s = &d->settings;
  static const float dim[] = { 0.f, KNIT_INACTIVE_DIM, 0.f };
  static const float grey[] = { 0.f, 0.f, 1.f };
  struct sw_scene_style style = {
    .band = d->width_override > 0 ? d->width_override : s->width,
    .dim = dim[s->inactive],
    .grey = grey[s->inactive],
  };
  apply_pattern(s);
  sw_theme_use_palette(s->theme_colours);
  sw_overlay_set_style(d->overlay, style);
  sw_overlay_set_titlebars(d->overlay, s->titlebar);
  // Also marks every output dirty, so a pause or a toggle shows at once.
  sw_overlay_set_filter(d->overlay, wants, d);
  apply_bar(d);
}

static void reload_settings(struct daemon *d) {
  struct sw_settings next;
  sw_settings_init(&next);
  if (!sw_settings_load(&next)) {
    // Mid-save, or unreadable: keep what is on screen.
    sw_settings_free(&next);
    return;
  }
  sw_settings_free(&d->settings);
  d->settings = next;
  apply_settings(d);
}

static void reload_charts(struct daemon *d) {
  knit_charts_load(sw_charts_dir());
  // Chart indices can shift when a PNG is added or removed.
  knit_flush_cache();
  apply_pattern(&d->settings);
  apply_bar(d);   // a bar chart's index can move too
  sw_overlay_redraw(d->overlay);
}

static bool watch_readable(void *ctx) {
  struct daemon *d = ctx;
  unsigned changed = sw_watch_read(&d->watch);
  if (changed & SW_WATCH_CHARTS) reload_charts(d);
  if (changed & SW_WATCH_APPS) {
    knit_apps_load();
    sw_overlay_redraw(d->overlay);
  }
  if (changed & SW_WATCH_SETTINGS) reload_settings(d);
  if (changed & SW_WATCH_THEME) {
    // New theme colours, or a new wallpaper that may flip the bar's text.
    sw_theme_bar(&d->colours);
    sw_theme_use_palette(d->settings.theme_colours);
    d->yarn_known = false;
    apply_bar(d);
    sw_overlay_redraw(d->overlay);
  }
  return true;
}

static bool yarn_ready(void *ctx) {
  struct daemon *d = ctx;
  if (sw_yarn_job_finish(&d->yarn_job, &d->bar_yarn)) log_yarn(d);
  else d->bar_yarn = d->colours.background;
  apply_bar(d);
  return true;
}

static bool before_wait(void *ctx) {
  struct daemon *d = ctx;
  // The bar moved, resized or came back: the sampler's strip moved with it.
  const struct sw_tracker *t = d->tracker;
  if (d->yarn_known && t->bar_count
      && memcmp(&t->bars[0], &d->yarn_bar, sizeof d->yarn_bar) != 0) {
    d->yarn_known = false;
    apply_bar(d);
  }
  d->yarn_source->fd = d->yarn_job.fd;   // -1 while no job runs
  return d->overlay_hooks.before_wait(d->overlay_hooks.ctx);
}

// ---- run ---------------------------------------------------------------------------

int sw_daemon_run(float width, volatile sig_atomic_t *stop) {
  int lock = take_lock();
  if (lock == -2) {
    fprintf(stderr, "omarchy-sweaters: already running\n");
    return 1;
  }
  if (lock < 0) fprintf(stderr, "omarchy-sweaters: no instance lock (XDG_RUNTIME_DIR unset?)\n");

  struct sw_wayland w;
  char err[256] = {0};
  if (!sw_wayland_connect(&w, err, sizeof err)) {
    fprintf(stderr, "omarchy-sweaters: %s\n", err);
    if (lock >= 0) close(lock);
    return 1;
  }

  struct sw_tracker t = {0};
  struct daemon d = { .width_override = width, .tracker = &t, .yarn_job = SW_YARN_JOB_NONE };
  sw_theme_bar(&d.colours);
  d.bar_yarn = d.colours.background;      // until the sampler has answered
  sw_settings_init(&d.settings);
  sw_settings_load(&d.settings);
  knit_apps_load();                       // seeds apps.conf on first run
  knit_charts_load(sw_charts_dir());
  if (!sw_watch_open(&d.watch, sw_config_dir(), sw_charts_dir(), sw_theme_current_dir())) {
    // Still useful without live reload; say so rather than fail.
    fprintf(stderr, "omarchy-sweaters: cannot watch %s (%s); changes need a restart\n",
            sw_config_dir(), strerror(errno));
    d.watch.fd = -1;
  }

  d.overlay = sw_overlay_create(&w, &t, (struct sw_scene_style){ .band = d.settings.width });
  if (!d.overlay) {
    fprintf(stderr, "omarchy-sweaters: cannot create the overlay (no wl_shm?)\n");
    sw_watch_close(&d.watch);
    sw_settings_free(&d.settings);
    sw_wayland_disconnect(&w);
    if (lock >= 0) close(lock);
    return 1;
  }
  apply_settings(&d);
  sw_tracker_init(&t, sw_overlay_listener(d.overlay));

  d.overlay_hooks = sw_overlay_hooks(d.overlay);
  struct sw_live_hooks hooks = d.overlay_hooks;
  if (d.watch.fd >= 0)
    hooks.sources[hooks.source_count++] = (struct sw_live_source){ d.watch.fd, &d, watch_readable };
  d.yarn_source = &hooks.sources[hooks.source_count++];
  *d.yarn_source = (struct sw_live_source){ -1, &d, yarn_ready };
  hooks.ctx = &d;
  hooks.before_wait = before_wait;

  int status = sw_live_run(&t, stop, &hooks);
  sw_yarn_job_cancel(&d.yarn_job);

  sw_overlay_destroy(d.overlay);
  sw_tracker_free(&t);
  sw_watch_close(&d.watch);
  sw_settings_free(&d.settings);
  knit_flush_cache();
  sw_wayland_disconnect(&w);
  if (lock >= 0) close(lock);
  return status;
}
