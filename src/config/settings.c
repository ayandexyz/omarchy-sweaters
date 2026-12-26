#include "config/settings.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "knit/chart.h"

void sw_settings_init(struct sw_settings *s) {
  memset(s, 0, sizeof *s);
  s->enabled = true;
  s->width = 12.f;
  snprintf(s->pattern, sizeof s->pattern, "atelier-slack");
  s->theme_colours = true;
  s->inactive = SW_INACTIVE_COLOUR;
  s->apps_on = true;
  snprintf(s->bar_pattern, sizeof s->bar_pattern, "same");
  s->titlebar = true;
}

const char *sw_settings_bar_chart(const struct sw_settings *s) {
  if (strcmp(s->bar_pattern, "same") != 0) return s->bar_pattern;
  return strcmp(s->pattern, "by-app") ? s->pattern : "none";
}

void sw_settings_free(struct sw_settings *s) {
  free(s->exceptions);
  memset(s, 0, sizeof *s);
}

// ---- per-app ------------------------------------------------------------------

static int find_exception(const struct sw_settings *s, const char *cls) {
  for (int i = 0; i < s->exception_count; i++)
    if (strcasecmp(s->exceptions[i].cls, cls) == 0) return i;
  return -1;
}

bool sw_settings_app_on(const struct sw_settings *s, const char *cls) {
  int i = cls && *cls ? find_exception(s, cls) : -1;
  return i >= 0 ? s->exceptions[i].on : s->apps_on;
}

static bool append_exception(struct sw_settings *s, const char *cls, bool on) {
  if (s->exception_count == s->exception_cap) {
    int cap = s->exception_cap ? s->exception_cap * 2 : 8;
    struct sw_exception *grown = realloc(s->exceptions, (size_t)cap * sizeof *grown);
    if (!grown) return false;
    s->exceptions = grown;
    s->exception_cap = cap;
  }
  struct sw_exception *e = &s->exceptions[s->exception_count++];
  snprintf(e->cls, sizeof e->cls, "%s", cls);
  e->on = on;
  return true;
}

// Drop exceptions that say what the default already says.
static void normalise(struct sw_settings *s) {
  int kept = 0;
  for (int i = 0; i < s->exception_count; i++)
    if (s->exceptions[i].on != s->apps_on) s->exceptions[kept++] = s->exceptions[i];
  s->exception_count = kept;
}

bool sw_settings_set_app(struct sw_settings *s, const char *cls, bool on) {
  if (!cls || !*cls || strlen(cls) >= SW_CLASS_MAX) return false;
  int i = find_exception(s, cls);
  if (on == s->apps_on) {
    // Back to the default: the exception goes, keeping the others' order.
    if (i < 0) return false;
    memmove(&s->exceptions[i], &s->exceptions[i + 1],
            (size_t)(s->exception_count - i - 1) * sizeof *s->exceptions);
    s->exception_count--;
    return true;
  }
  if (i >= 0) {
    if (s->exceptions[i].on == on) return false;
    s->exceptions[i].on = on;
    return true;
  }
  return append_exception(s, cls, on);
}

void sw_settings_set_all(struct sw_settings *s, bool on) {
  s->apps_on = on;
  s->exception_count = 0;
}

// ---- text ---------------------------------------------------------------------

static char *trim(char *s) {
  while (isspace((unsigned char)*s)) s++;
  char *e = s + strlen(s);
  while (e > s && isspace((unsigned char)e[-1])) e--;
  *e = '\0';
  return s;
}

static int parse_bool(const char *v) {
  if (!strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcasecmp(v, "on") || !strcmp(v, "1"))
    return 1;
  if (!strcasecmp(v, "no") || !strcasecmp(v, "false") || !strcasecmp(v, "off") || !strcmp(v, "0"))
    return 0;
  return -1;
}

static bool apply_line(struct sw_settings *s, char *line) {
  char *hash = strchr(line, '#');
  if (hash) *hash = '\0';
  char *text = trim(line);
  if (!*text) return true;
  char *eq = strchr(text, '=');
  if (!eq) return false;
  *eq = '\0';
  char *key = trim(text), *value = trim(eq + 1);
  if (!*value) return false;

  if (!strcasecmp(key, "enabled")) {
    int b = parse_bool(value);
    if (b < 0) return false;
    s->enabled = b;
  } else if (!strcasecmp(key, "width")) {
    char *end;
    float w = strtof(value, &end);
    if (*end || !isfinite(w) || w < 2.f || w > 64.f) return false;
    s->width = w;
  } else if (!strcasecmp(key, "pattern")) {
    if (strlen(value) >= sizeof s->pattern || strpbrk(value, " \t")) return false;
    snprintf(s->pattern, sizeof s->pattern, "%s", value);
  } else if (!strcasecmp(key, "colours") || !strcasecmp(key, "colors")) {
    if (!strcasecmp(value, "theme")) s->theme_colours = true;
    else if (!strcasecmp(value, "app")) s->theme_colours = false;
    else return false;
  } else if (!strcasecmp(key, "inactive")) {
    if (!strcasecmp(value, "colour") || !strcasecmp(value, "color")) s->inactive = SW_INACTIVE_COLOUR;
    else if (!strcasecmp(value, "dim")) s->inactive = SW_INACTIVE_DIM;
    else if (!strcasecmp(value, "grey") || !strcasecmp(value, "gray")) s->inactive = SW_INACTIVE_GREY;
    else return false;
  } else if (!strcasecmp(key, "apps")) {
    int b = parse_bool(value);
    if (b < 0) return false;
    // Exceptions are kept verbatim while parsing and only compared with the
    // default at the end, so line order in the file does not matter.
    s->apps_on = b;
  } else if (!strcasecmp(key, "bar")) {
    int b = parse_bool(value);
    if (b < 0) return false;
    s->bar = b;
  } else if (!strcasecmp(key, "bar-pattern")) {
    if (strlen(value) >= sizeof s->bar_pattern || strpbrk(value, " \t")) return false;
    snprintf(s->bar_pattern, sizeof s->bar_pattern, "%s", value);
  } else if (!strcasecmp(key, "titlebar")) {
    int b = parse_bool(value);
    if (b < 0) return false;
    s->titlebar = b;
  } else if (!strcasecmp(key, "bar-restore")) {
    // Only the values `omarchy bar background` takes: it is passed to it.
    if (strcmp(value, "opaque") && strcmp(value, "glassy") && strcmp(value, "none")) return false;
    snprintf(s->bar_restore, sizeof s->bar_restore, "%s", value);
  } else if (!strcasecmp(key, "on") || !strcasecmp(key, "off")) {
    bool on = !strcasecmp(key, "on");
    if (strlen(value) >= SW_CLASS_MAX) return false;
    int i = find_exception(s, value);
    if (i >= 0) s->exceptions[i].on = on;   // the last line for a class wins
    else if (!append_exception(s, value, on)) return false;
  } else {
    return false;
  }
  return true;
}

int sw_settings_parse(struct sw_settings *s, const char *text) {
  int skipped = 0;
  const char *p = text;
  while (*p) {
    const char *nl = strchr(p, '\n');
    size_t len = nl ? (size_t)(nl - p) : strlen(p);
    char line[512];
    if (len < sizeof line) {
      memcpy(line, p, len);
      line[len] = '\0';
      if (!apply_line(s, line)) skipped++;
    } else {
      skipped++;
    }
    p += len + (nl ? 1 : 0);
  }
  normalise(s);
  return skipped;
}

char *sw_settings_format(const struct sw_settings *s) {
  static const char *const inactive[] = { "colour", "dim", "grey" };
  size_t cap = 2048 + (size_t)s->exception_count * (SW_CLASS_MAX + 16);
  char *out = malloc(cap);
  if (!out) return NULL;
  int n = snprintf(out, cap,
      "# Omarchy Sweaters settings. Written by `omarchy-sweaters`; safe to edit by\n"
      "# hand. The running daemon applies changes as soon as the file is saved.\n"
      "\n"
      "# no = paused: nothing is drawn, nothing is forgotten.\n"
      "enabled = %s\n"
      "# Band width in logical pixels, 2 to 64. The macOS presets: 6, 8, 12, 14, 18, 28.\n"
      "width = %g\n"
      "# by-app (each app's own sweater), none (plain knit), or one chart for\n"
      "# every app: `omarchy-sweaters pattern` lists them.\n"
      "pattern = %s\n"
      "# theme (the Omarchy theme's accent, following every switch) or app (each\n"
      "# app's original colours). Colours you set in apps.conf are always kept.\n"
      "colours = %s\n"
      "# Unfocused windows: colour, dim or grey.\n"
      "inactive = %s\n"
      "\n"
      "# Knit the Omarchy bar too. `omarchy-sweaters bar on` also makes the bar's\n"
      "# own background transparent so the wool shows, and `bar off` puts it back.\n"
      "bar = %s\n"
      "# same (follow `pattern`; by-app knits plain), none (plain knit in the theme's\n"
      "# bar colour, so text stays readable) or a chart.\n"
      "bar-pattern = %s\n"
      "%s%s%s"
      "# Knit the titlebar of floating windows too, its buttons drawn on the wool.\n"
      "titlebar = %s\n"
      "\n"
      "# Which apps wear sweaters: `apps` is the default, and each on/off line is an\n"
      "# exception, by Wayland class as `omarchy-sweaters --track` prints it.\n"
      "apps = %s\n",
      s->enabled ? "yes" : "no", (double)s->width, s->pattern,
      s->theme_colours ? "theme" : "app",
      inactive[s->inactive], s->bar ? "on" : "off", s->bar_pattern,
      s->bar_restore[0] ? "# Set by `bar on`: the bar background to restore.\nbar-restore = " : "",
      s->bar_restore, s->bar_restore[0] ? "\n" : "",
      s->titlebar ? "on" : "off",
      s->apps_on ? "on" : "off");
  for (int i = 0; i < s->exception_count && n > 0 && (size_t)n < cap; i++)
    n += snprintf(out + n, cap - (size_t)n, "%s = %s\n",
                  s->exceptions[i].on ? "on" : "off", s->exceptions[i].cls);
  return out;
}

// ---- files ----------------------------------------------------------------------

const char *sw_config_dir(void) {
  static char dir[900];
  const char *base = getenv("XDG_CONFIG_HOME");
  char parent[880];
  if (base && *base) {
    snprintf(parent, sizeof parent, "%s", base);
  } else {
    const char *home = getenv("HOME");
    if (!home || !*home) return "";
    snprintf(parent, sizeof parent, "%s/.config", home);
  }
  // ~/.config can be missing on a fresh account; mkdir one level at a time.
  mkdir(parent, 0755);
  snprintf(dir, sizeof dir, "%s/omarchy-sweaters", parent);
  mkdir(dir, 0755);
  return dir;
}

const char *sw_settings_path(void) {
  static char path[1024];
  const char *dir = sw_config_dir();
  if (!*dir) return "";
  snprintf(path, sizeof path, "%s/settings.conf", dir);
  return path;
}

const char *sw_charts_dir(void) {
  sw_config_dir();
  return knit_charts_dir();
}

bool sw_settings_load(struct sw_settings *s) {
  const char *path = sw_settings_path();
  if (!*path) return true;
  FILE *f = fopen(path, "r");
  if (!f) return errno == ENOENT;
  size_t cap = 4096, len = 0;
  char *text = malloc(cap);
  if (!text) {
    fclose(f);
    return false;
  }
  size_t r;
  while ((r = fread(text + len, 1, cap - len - 1, f)) > 0) {
    len += r;
    if (cap - len < 2) {
      char *grown = realloc(text, cap * 2);
      if (!grown) break;
      text = grown;
      cap *= 2;
    }
  }
  bool ok = !ferror(f);
  fclose(f);
  text[len] = '\0';
  sw_settings_parse(s, text);
  free(text);
  return ok;
}

bool sw_settings_save(const struct sw_settings *s) {
  const char *path = sw_settings_path();
  if (!*path) {
    errno = ENOENT;
    return false;
  }
  char tmp[1100];
  snprintf(tmp, sizeof tmp, "%s.tmp.%d", path, (int)getpid());
  char *text = sw_settings_format(s);
  if (!text) return false;
  FILE *f = fopen(tmp, "w");
  bool ok = f && fputs(text, f) >= 0;
  if (f && fclose(f) != 0) ok = false;
  free(text);
  if (ok && rename(tmp, path) == 0) return true;
  int saved = errno;
  unlink(tmp);
  errno = saved;
  return false;
}
