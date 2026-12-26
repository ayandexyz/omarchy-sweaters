// User settings: ~/.config/omarchy-sweaters/settings.conf.
//
// The file is the whole control surface. The CLI rewrites it atomically and
// the daemon watches the directory (see watch.h) and applies every change
// within a frame, so a hand edit and `omarchy-sweaters pause` behave the same
// and there is no control socket to keep in step. The same settings the macOS
// menu bar offered, minus stitch size and anchor:
//
//   enabled  = yes            # no = paused: nothing drawn, nothing lost
//   width    = 12             # band width, logical px (2..64)
//   pattern  = atelier-slack  # by-app | none | any chart name
//   colours  = theme          # theme (the Omarchy theme's) | app (the originals)
//   inactive = colour         # colour | dim | grey, for unfocused windows
//   apps     = on             # the default for every app...
//   off      = kitty          # ...except these Wayland classes
//   on       = firefox        # (an `on` line matters when apps = off)
//   bar      = off            # knit the Omarchy bar too
//   bar-pattern = same        # same (follow `pattern`), none (plain) or a chart
//   titlebar = on             # knit floating windows' titlebars (hyprbars)
//
// Per-app lines name the window's raw Wayland class, matched
// case-insensitively, as `omarchy-sweaters --track` prints it: a Chromium
// web app is its own class, so turning chromium off leaves web apps alone.

#pragma once

#include <stdbool.h>
#include <stddef.h>

enum sw_inactive { SW_INACTIVE_COLOUR, SW_INACTIVE_DIM, SW_INACTIVE_GREY };

#define SW_CLASS_MAX 128

struct sw_exception {
  char cls[SW_CLASS_MAX];
  bool on;
};

struct sw_settings {
  bool enabled;
  float width;
  char pattern[64];
  bool theme_colours;           // knit in the Omarchy theme's palette
  enum sw_inactive inactive;
  bool apps_on;                 // default for apps with no exception
  bool bar;                     // knit the Omarchy bar's background
  char bar_pattern[64];         // "same", "none" or a chart name
  // The bar background (`omarchy bar background`) that `bar on` replaced
  // with "none", for `bar off` and uninstall to put back. Empty = untouched.
  char bar_restore[16];
  bool titlebar;                // knit hyprbars titlebars, buttons redrawn on the wool
  struct sw_exception *exceptions;
  int exception_count, exception_cap;
};

// Defaults: the macOS app's, except the pattern: Slack's sweater on every app.
void sw_settings_init(struct sw_settings *s);
void sw_settings_free(struct sw_settings *s);

// Parses settings text over the current values. Unknown keys and malformed
// values are skipped, never fatal: a typo must not hide every sweater.
// Returns the number of lines that were skipped as invalid.
int sw_settings_parse(struct sw_settings *s, const char *text);

// The file form of `s`, malloc'd. Comments explain each key.
char *sw_settings_format(const struct sw_settings *s);

// Should a window of this class wear a sweater (ignoring `enabled`)?
// The chart the bar knits: bar-pattern, with "same" following `pattern`.
// by-app is plain there ("none"): the bar belongs to no app.
const char *sw_settings_bar_chart(const struct sw_settings *s);

bool sw_settings_app_on(const struct sw_settings *s, const char *cls);

// Turn one class on or off. Returns true if anything changed. Exceptions that
// merely restate the default are dropped, so the file stays short.
bool sw_settings_set_app(struct sw_settings *s, const char *cls, bool on);

// Every app on (or off), with all exceptions cleared — like the macOS menu's
// "Turn On for All Apps", which also covers apps opened later.
void sw_settings_set_all(struct sw_settings *s, bool on);

// ---- files -------------------------------------------------------------------

// $XDG_CONFIG_HOME/omarchy-sweaters, or ~/.config/omarchy-sweaters. Created on
// first use. "" if neither variable is set.
const char *sw_config_dir(void);
// sw_config_dir() + "/settings.conf" and "/charts".
const char *sw_settings_path(void);
const char *sw_charts_dir(void);

// Loads the file over defaults; a missing file is just defaults. Returns false
// only on a read error other than "does not exist".
bool sw_settings_load(struct sw_settings *s);

// Writes atomically (temp file + rename), so the daemon never reads half a
// file. Returns false with errno set on failure.
bool sw_settings_save(const struct sw_settings *s);
