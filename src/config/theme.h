// Which yarn to knit the Omarchy bar in, so its text stays readable.
//
// A bar with a transparent background does not look at what is behind it to
// colour its text: it asks `omarchy-bar-text-color`, which samples the
// *wallpaper* under the bar and answers with one of two colours, the theme's
// bar text colour or its contrast colour (the theme background), or "mist"
// (bar text colour, on a dark gradient). So the bar's text is always one of
// those two, and the knit must be the other: dark yarn under light text,
// light yarn under dark text. This module reads the theme's colours and asks
// the same sampler, with the same arguments the bar uses.
//
// The bar asks only about the wallpaper behind its widgets, and where those
// are is the shell's to know. So the daemon asks about the whole strip and
// each third of it: if every answer agrees, the wallpaper is even along the
// bar and the bar's answer must be the same, so the knit takes the contrasting
// theme colour. If they differ (or say "mist"), the bar's text could be either
// colour, and the knit takes a middle tone that both stay readable on. Checked
// over every installed theme and wallpaper with four widget layouts: no case
// left the text below 2.5:1, and 98 of 119 kept the theme yarn.
//
// `omarchy theme set` rewrites current/theme.generation and a new wallpaper
// re-points current/background; both mean asking again.

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

// $XDG_STATE_HOME/omarchy/current (default ~/.local/state/omarchy/current).
const char *sw_theme_current_dir(void);

struct sw_bar_colours {
  uint32_t background;   // [bar] background: the yarn under light text
  uint32_t text;         // [bar] text: the bar's own text colour, and the yarn under dark text
  uint32_t contrast;     // colors.toml background: the bar's text colour on a light wallpaper
};

// ---- the theme's yarns ---------------------------------------------------------
//
// With `colours = theme`, every window is knitted in the theme's accent, like
// Omarchy's own window border, and a pattern's colours are swapped for their
// closest relatives in the theme's colors.toml. (Matching each app's yarn that
// way was tried: VS Code's blue came out lavender on the all-warm ristretto.)

// Knit from this colors.toml text; NULL, or one with no colours, goes back to
// the original yarns. Drops cached tiles; the caller redraws.
void sw_theme_set_palette(const char *colors_toml);

// The same from the current theme, or back to the original yarns.
void sw_theme_use_palette(bool on);

// Identifies the palette in use, for cache keys; 0 for the original yarns.
uint32_t sw_theme_palette_id(void);

// The theme's yarn for a window: its accent, or `colour` unchanged when no
// palette is set or it names no accent.
uint32_t sw_theme_yarn(uint32_t colour);

// The theme's yarn for a chart colour, kept visible over `base`.
uint32_t sw_theme_contrast(uint32_t colour, uint32_t base);

// Fallbacks for a theme that names none: Omarchy's default dark bar.
#define SW_THEME_FALLBACK      0xff1f1f28u
#define SW_THEME_FALLBACK_TEXT 0xffdcd7bau

// Colours from the current theme's shell.toml ([bar] background and text) and
// colors.toml (top-level background and foreground). Either text may be NULL.
void sw_theme_parse_bar(const char *shell_toml, const char *colors_toml,
                        struct sw_bar_colours *out);

// Reads both files from the current theme.
void sw_theme_bar(struct sw_bar_colours *out);

// The yarn for a bar whose text the sampler answered `answer` for: the
// contrast colour means dark text, so light yarn; anything else (the text
// colour, "mist", no answer) means light text, so dark yarn.
uint32_t sw_theme_yarn_for_answer(const struct sw_bar_colours *c, const char *answer);

// The colour between the bar's two possible text colours whose contrast with
// each is the same (WCAG relative luminance), mixed from them so it keeps the
// theme's hue.
uint32_t sw_theme_middle(const struct sw_bar_colours *c);

// The yarn for a set of sampler answers about the same bar (whole strip and
// its thirds): one agreed colour -> sw_theme_yarn_for_answer; any
// disagreement or "mist" -> sw_theme_middle; no answers at all (no sampler)
// -> the dark bar colour, since the bar then falls back to its light text.
uint32_t sw_theme_choose_yarn(const struct sw_bar_colours *c, const char *const *answers, int n);

// Asks `omarchy-bar-text-color` about a bar on `edge` ("top", "bottom",
// "left", "right") that is `size` px across: the whole strip and each third.
// The sampler gets this long: more than the 5 s it gives
// ImageMagick, since only a background job waits for it. Tests shorten it.
extern int sw_theme_sampler_timeout_ms;
uint32_t sw_theme_bar_yarn(const struct sw_bar_colours *c, const char *edge, int size);

// How the last choice went, for the log: "agreed #rrggbb", "uncertain (...)",
// or "no sampler".
const char *sw_theme_last_answer(void);

// ---- without waiting -----------------------------------------------------------
//
// sw_theme_bar_yarn decodes the wallpaper: about a second for a large one,
// and every sweater would stand still meanwhile. A job runs it in a child at
// low priority; poll `fd`, then call sw_yarn_job_finish.
struct sw_yarn_job {
  pid_t pid;   // 0 = not running
  int fd;      // readable when done; -1 = not running, which poll() skips
};

#define SW_YARN_JOB_NONE ((struct sw_yarn_job){ .pid = 0, .fd = -1 })

// Starts a job, dropping one still running: its question is out of date.
bool sw_yarn_job_start(struct sw_yarn_job *j, const struct sw_bar_colours *c,
                       const char *edge, int size);

// The answer of a job whose fd is readable, also for sw_theme_last_answer.
// False, leaving `yarn` alone, if the child died without one.
bool sw_yarn_job_finish(struct sw_yarn_job *j, uint32_t *yarn);

void sw_yarn_job_cancel(struct sw_yarn_job *j);
