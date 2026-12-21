#include "config/watch.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

#define EVENTS (IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE | IN_DELETE)

static bool ends_with(const char *s, const char *suffix) {
  size_t a = strlen(s), b = strlen(suffix);
  return a >= b && strcmp(s + a - b, suffix) == 0;
}

bool sw_watch_open(struct sw_watch *w, const char *config_dir, const char *charts_dir,
                   const char *theme_current_dir) {
  memset(w, 0, sizeof *w);
  w->config_wd = w->charts_wd = w->theme_wd = -1;
  w->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (w->fd < 0) return false;
  w->config_wd = inotify_add_watch(w->fd, config_dir, EVENTS);
  if (w->config_wd < 0) {
    int saved = errno;
    close(w->fd);
    w->fd = -1;
    errno = saved;
    return false;
  }
  snprintf(w->config_dir, sizeof w->config_dir, "%s", config_dir);
  const char *slash = strrchr(charts_dir, '/');
  snprintf(w->charts_name, sizeof w->charts_name, "%s", slash ? slash + 1 : charts_dir);
  w->charts_wd = inotify_add_watch(w->fd, charts_dir, EVENTS);
  if (theme_current_dir) w->theme_wd = inotify_add_watch(w->fd, theme_current_dir, EVENTS);
  return true;
}

void sw_watch_close(struct sw_watch *w) {
  if (w->fd >= 0) close(w->fd);
  w->fd = -1;
}

unsigned sw_watch_read(struct sw_watch *w) {
  unsigned changed = 0;
  char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
  for (;;) {
    ssize_t n = read(w->fd, buf, sizeof buf);
    if (n <= 0) break;   // EAGAIN: drained
    for (char *p = buf; p < buf + n;) {
      struct inotify_event *e = (struct inotify_event *)p;
      p += sizeof *e + e->len;
      const char *name = e->len ? e->name : "";
      if (e->wd == w->config_wd) {
        if (strcmp(name, "settings.conf") == 0) changed |= SW_WATCH_SETTINGS;
        else if (strcmp(name, "apps.conf") == 0) changed |= SW_WATCH_APPS;
        else if (strcmp(name, w->charts_name) == 0 && (e->mask & IN_ISDIR)) {
          // The charts folder appeared (or came back): watch it, and reload
          // either way, since its PNGs came or went with it.
          if (e->mask & (IN_CREATE | IN_MOVED_TO)) {
            char path[1100];
            snprintf(path, sizeof path, "%s/%s", w->config_dir, w->charts_name);
            w->charts_wd = inotify_add_watch(w->fd, path, EVENTS);
          }
          changed |= SW_WATCH_CHARTS;
        }
      } else if (e->wd == w->theme_wd) {
        // `omarchy theme set` rewrites theme.generation once the new theme is
        // in place; a new wallpaper re-points the background link.
        if (strcmp(name, "theme.generation") == 0 || strcmp(name, "background") == 0)
          changed |= SW_WATCH_THEME;
      } else if (e->wd == w->charts_wd) {
        if (e->mask & IN_IGNORED) w->charts_wd = -1;   // folder deleted
        else if (ends_with(name, ".png")) changed |= SW_WATCH_CHARTS;
      }
    }
  }
  return changed;
}
