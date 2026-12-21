// Watches the config directory so changes apply without a restart.
//
// inotify on ~/.config/omarchy-sweaters and its charts/ folder. Editors save
// in different ways (write in place, write a temp file and rename it over),
// so both close-after-write and move-into-place count, and temp files —
// including the CLI's own settings.conf.tmp.* — are ignored by name.

#pragma once

#include <stdbool.h>

enum {
  SW_WATCH_SETTINGS = 1 << 0,   // settings.conf
  SW_WATCH_APPS     = 1 << 1,   // apps.conf
  SW_WATCH_CHARTS   = 1 << 2,   // any .png in charts/, or the folder itself
  SW_WATCH_THEME    = 1 << 3,   // Omarchy switched theme or wallpaper
};

struct sw_watch {
  int fd;
  int config_wd, charts_wd, theme_wd;
  char config_dir[1024];
  char charts_name[64];   // the charts folder's name inside the config dir
};

// Starts watching `config_dir` and `charts_dir`, and Omarchy's
// `theme_current_dir` (may be NULL) for theme switches. Returns false with
// errno set if inotify is unavailable; a missing charts folder is watched once
// created, a missing theme folder is simply not watched.
bool sw_watch_open(struct sw_watch *w, const char *config_dir, const char *charts_dir,
                   const char *theme_current_dir);
void sw_watch_close(struct sw_watch *w);

// Reads every pending event and returns the SW_WATCH_* bits for what changed.
// The fd is non-blocking; 0 means nothing relevant.
unsigned sw_watch_read(struct sw_watch *w);
