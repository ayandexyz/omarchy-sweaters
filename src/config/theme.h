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
// `omarchy theme set` rewrites current/theme.generation and a new wallpaper
// re-points current/background; both mean asking again.

#pragma once

#include <stdint.h>

// $XDG_STATE_HOME/omarchy/current (default ~/.local/state/omarchy/current).
const char *sw_theme_current_dir(void);

struct sw_bar_colours {
  uint32_t background;   // [bar] background: the yarn under light text
  uint32_t text;         // [bar] text: the bar's own text colour, and the yarn under dark text
  uint32_t contrast;     // colors.toml background: the bar's text colour on a light wallpaper
};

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

// Asks `omarchy-bar-text-color` for a bar on `edge` ("top", "bottom", "left",
// "right") that is `size` px across, and returns the yarn. Without the sampler,
// or if it fails or takes over two seconds, the dark bar colour.
uint32_t sw_theme_bar_yarn(const struct sw_bar_colours *c, const char *edge, int size);
