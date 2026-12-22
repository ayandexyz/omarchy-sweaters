#include "config/theme.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "knit/knit.h"

const char *sw_theme_current_dir(void) {
  static char dir[1024];
  const char *state = getenv("XDG_STATE_HOME");
  if (state && *state) {
    snprintf(dir, sizeof dir, "%s/omarchy/current", state);
  } else {
    const char *home = getenv("HOME");
    snprintf(dir, sizeof dir, "%s/.local/state/omarchy/current", home ? home : "");
  }
  return dir;
}

// "#rrggbb" (quotes optional) -> 0xffRRGGBB. False for anything else.
static bool parse_hex(const char *v, uint32_t *out) {
  while (*v == ' ' || *v == '\t' || *v == '"' || *v == '\'') v++;
  if (*v != '#') return false;
  v++;
  for (int i = 0; i < 6; i++)
    if (!isxdigit((unsigned char)v[i])) return false;
  if (isxdigit((unsigned char)v[6])) return false;   // #rrggbbaa: not a bar colour here
  char hex[7];
  memcpy(hex, v, 6);
  hex[6] = '\0';
  *out = 0xff000000u | (uint32_t)strtoul(hex, NULL, 16);
  return true;
}

// The value of `key` in TOML `section` ("" = top level), as a colour.
static bool find_colour(const char *toml, const char *section, const char *key, uint32_t *out) {
  if (!toml) return false;
  bool in = section[0] == '\0';
  size_t klen = strlen(key);
  for (const char *p = toml; *p;) {
    const char *nl = strchr(p, '\n');
    size_t len = nl ? (size_t)(nl - p) : strlen(p);
    const char *line = p;
    p += len + (nl ? 1 : 0);
    while (len && (*line == ' ' || *line == '\t')) { line++; len--; }
    if (len && *line == '[') {
      const char *end = memchr(line, ']', len);
      in = end && (size_t)(end - line - 1) == strlen(section)
           && strncmp(line + 1, section, strlen(section)) == 0;
      continue;
    }
    if (!in || len <= klen || strncmp(line, key, klen) != 0) continue;
    const char *rest = line + klen;
    while (*rest == ' ' || *rest == '\t') rest++;
    if (*rest != '=') continue;          // "background-alpha" is not "background"
    if (parse_hex(rest + 1, out)) return true;
  }
  return false;
}

// The shell's own fallbacks: [bar] keys default to the theme's top-level
// colours (see Commons/Color.qml), which default to Omarchy's dark bar.
void sw_theme_parse_bar(const char *shell_toml, const char *colors_toml,
                        struct sw_bar_colours *out) {
  uint32_t bg = SW_THEME_FALLBACK, fg = SW_THEME_FALLBACK_TEXT;
  find_colour(colors_toml, "", "background", &bg);
  find_colour(colors_toml, "", "foreground", &fg);
  out->contrast = bg;
  out->background = bg;
  out->text = fg;
  find_colour(shell_toml, "bar", "background", &out->background);
  find_colour(shell_toml, "bar", "text", &out->text);
}

static char *slurp(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f) return NULL;
  char *buf = malloc(65536);
  if (buf) {
    size_t n = fread(buf, 1, 65535, f);
    buf[n] = '\0';
  }
  fclose(f);
  return buf;
}

void sw_theme_bar(struct sw_bar_colours *out) {
  char path[1100];
  snprintf(path, sizeof path, "%s/theme/shell.toml", sw_theme_current_dir());
  char *shell = slurp(path);
  snprintf(path, sizeof path, "%s/theme/colors.toml", sw_theme_current_dir());
  char *colors = slurp(path);
  sw_theme_parse_bar(shell, colors, out);
  free(shell);
  free(colors);
}

uint32_t sw_theme_yarn_for_answer(const struct sw_bar_colours *c, const char *answer) {
  uint32_t text;
  if (answer && parse_hex(answer, &text) && text == c->contrast && c->contrast != c->text)
    return c->text;           // dark text: light yarn
  return c->background;       // light text or mist: dark yarn
}

// Runs argv[0] (no shell), returning the first line of its output, or "" if
// it could not run, failed, or outlived `timeout_ms` (it is killed).
static void run_capture(char *const argv[], char *out, size_t cap, int timeout_ms) {
  out[0] = '\0';
  int fds[2];
  if (pipe(fds) < 0) return;
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return;
  }
  if (pid == 0) {
    dup2(fds[1], 1);
    close(fds[0]);
    close(fds[1]);
    execvp(argv[0], argv);
    _exit(127);
  }
  close(fds[1]);
  char buf[256];
  size_t len = 0;
  struct timespec start;
  clock_gettime(CLOCK_MONOTONIC, &start);
  for (;;) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int left = timeout_ms - (int)((now.tv_sec - start.tv_sec) * 1000
                                  + (now.tv_nsec - start.tv_nsec) / 1000000);
    if (left <= 0) {
      kill(pid, SIGKILL);
      len = 0;
      break;
    }
    struct pollfd p = { .fd = fds[0], .events = POLLIN };
    int ready = poll(&p, 1, left);
    if (ready < 0 && errno != EINTR) break;
    if (ready <= 0) continue;   // timed out or interrupted: recheck the clock
    ssize_t r = read(fds[0], buf + len, sizeof buf - 1 - len);
    if (r <= 0) break;
    len += (size_t)r;
    if (len >= sizeof buf - 1) break;
  }
  close(fds[0]);
  int status;
  waitpid(pid, &status, 0);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) len = 0;
  buf[len] = '\0';
  size_t n = strcspn(buf, "\n");
  if (n >= cap) n = cap - 1;
  memcpy(out, buf, n);
  out[n] = '\0';
}

// WCAG relative luminance and contrast ratio.
static double channel(uint32_t v) {
  double c = v / 255.0;
  return c <= 0.03928 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
static double luminance(uint32_t c) {
  return 0.2126 * channel((c >> 16) & 255) + 0.7152 * channel((c >> 8) & 255)
       + 0.0722 * channel(c & 255);
}
static double ratio(uint32_t a, uint32_t b) {
  double x = luminance(a) + 0.05, y = luminance(b) + 0.05;
  return x > y ? x / y : y / x;
}
static uint32_t mix(uint32_t a, uint32_t b, double t) {
  uint32_t out = 0xff000000u;
  for (int shift = 0; shift <= 16; shift += 8) {
    double v = ((a >> shift) & 255) * (1 - t) + ((b >> shift) & 255) * t;
    out |= (uint32_t)lround(v) << shift;
  }
  return out;
}

// ---- the theme's yarns ---------------------------------------------------------

// The background comes first so that sw_theme_yarn can skip it.
static const char *const k_yarns[] = {
  "background", "foreground", "muted", "accent", "red", "orange", "yellow",
  "green", "cyan", "blue", "magenta", "brown",
};
enum { YARNS = sizeof k_yarns / sizeof *k_yarns };
static uint32_t g_palette[YARNS];   // 0 = the theme does not name it
static bool g_palette_on;

// Hue counts for more than lightness: a dark red app is the theme's red, not
// its darkest colour.
static double distance(uint32_t a, uint32_t b) {
  double d[3];
  for (int i = 0; i < 3; i++)
    d[i] = (double)((a >> (16 - 8 * i)) & 255) - (double)((b >> (16 - 8 * i)) & 255);
  double y = 0.299 * d[0] + 0.587 * d[1] + 0.114 * d[2];
  return y * y / 4 + (d[0] - y) * (d[0] - y) + (d[2] - y) * (d[2] - y);
}

void sw_theme_set_palette(const char *colors_toml) {
  memset(g_palette, 0, sizeof g_palette);
  g_palette_on = false;
  for (int i = 0; i < YARNS; i++)
    if (find_colour(colors_toml, "", k_yarns[i], &g_palette[i]) && i > 0) g_palette_on = true;
  g_knit_contrast = g_palette_on ? sw_theme_contrast : NULL;
  knit_flush_cache();
}

void sw_theme_use_palette(bool on) {
  char path[1100];
  snprintf(path, sizeof path, "%s/theme/colors.toml", sw_theme_current_dir());
  char *colors = on ? slurp(path) : NULL;
  sw_theme_set_palette(colors);
  free(colors);
}

uint32_t sw_theme_palette_id(void) {
  uint32_t hash = 2166136261u;   // FNV-1a
  for (int i = 0; i < YARNS; i++) hash = (hash ^ g_palette[i]) * 16777619u;
  return g_palette_on ? hash : 0;
}

uint32_t sw_theme_yarn(uint32_t colour) {
  uint32_t best = colour;
  double best_d = INFINITY;
  for (int i = 1; g_palette_on && i < YARNS; i++) {
    double d = distance(colour, g_palette[i]);
    if (g_palette[i] && d < best_d) { best = g_palette[i]; best_d = d; }
  }
  return best;
}

uint32_t sw_theme_contrast(uint32_t colour, uint32_t base) {
  const double visible = 1.6;   // WCAG ratio below which a motif is lost in the wool
  uint32_t best = 0, strongest = colour;
  double best_d = INFINITY, strongest_r = 0;
  for (int i = 0; g_palette_on && i < YARNS; i++) {
    if (!g_palette[i]) continue;
    double r = ratio(g_palette[i], base), d = distance(colour, g_palette[i]);
    if (r > strongest_r) { strongest = g_palette[i]; strongest_r = r; }
    if (r >= visible && d < best_d) { best = g_palette[i]; best_d = d; }
  }
  return best ? best : strongest;
}

uint32_t sw_theme_middle(const struct sw_bar_colours *c) {
  uint32_t dark = luminance(c->text) < luminance(c->contrast) ? c->text : c->contrast;
  uint32_t light = dark == c->text ? c->contrast : c->text;
  double lo = 0, hi = 1;
  for (int i = 0; i < 40; i++) {
    double t = (lo + hi) / 2;
    uint32_t f = mix(dark, light, t);
    if (ratio(f, dark) < ratio(f, light)) lo = t; else hi = t;
  }
  return mix(dark, light, (lo + hi) / 2);
}

static char g_last_answer[96];

const char *sw_theme_last_answer(void) { return g_last_answer; }

uint32_t sw_theme_choose_yarn(const struct sw_bar_colours *c, const char *const *answers, int n) {
  int given = 0;
  bool agree = true;
  const char *first = NULL;
  for (int i = 0; i < n; i++) {
    if (!answers[i] || !answers[i][0]) continue;
    given++;
    if (!first) first = answers[i];
    else if (strcasecmp(first, answers[i]) != 0) agree = false;
    if (!strcmp(answers[i], "mist")) agree = false;
  }
  if (!given) {
    snprintf(g_last_answer, sizeof g_last_answer, "no sampler");
    return c->background;
  }
  if (agree && given == n) {
    snprintf(g_last_answer, sizeof g_last_answer, "agreed %s", first);
    return sw_theme_yarn_for_answer(c, first);
  }
  int len = snprintf(g_last_answer, sizeof g_last_answer, "uncertain (");
  for (int i = 0; i < n && len > 0 && (size_t)len < sizeof g_last_answer; i++)
    len += snprintf(g_last_answer + len, sizeof g_last_answer - (size_t)len, "%s%s",
                    i ? " " : "", answers[i] && answers[i][0] ? answers[i] : "-");
  if (len > 0 && (size_t)len < sizeof g_last_answer - 1) strcat(g_last_answer, ")");
  return sw_theme_middle(c);
}

int sw_theme_sampler_timeout_ms = 8000;

uint32_t sw_theme_bar_yarn(const struct sw_bar_colours *c, const char *edge, int size) {
  char text[8], contrast[8], px[16];
  snprintf(text, sizeof text, "#%06x", c->text & 0xffffffu);
  snprintf(contrast, sizeof contrast, "#%06x", c->contrast & 0xffffffu);
  snprintf(px, sizeof px, "%d", size > 0 ? size : 24);
  const char *bin = getenv("SW_BAR_TEXT_COLOR");     // tests replace the sampler
  bin = bin && *bin ? bin : "omarchy-bar-text-color";
  // The whole strip, and its thirds searched for busy patches, in one run:
  // each run decodes the whole wallpaper. The sampler picks one colour for the
  // strip and says "mist" for a patch in any span, so asking about each third
  // separately, as this once did, learns nothing more.
  char *argv[] = { (char *)bin, (char *)edge, px, text, contrast,
                   "--spans", "0-0.34,0.33-0.67,0.66-1", NULL };
  char answer[32];
  run_capture(argv, answer, sizeof answer, sw_theme_sampler_timeout_ms);
  const char *list[] = { answer };
  return sw_theme_choose_yarn(c, list, 1);
}

// ---- without waiting -----------------------------------------------------------

struct yarn_answer {   // well under PIPE_BUF: written and read whole
  uint32_t yarn;
  char text[sizeof g_last_answer];
};

static void job_end(struct sw_yarn_job *j) {
  close(j->fd);
  while (waitpid(j->pid, NULL, 0) < 0 && errno == EINTR) {}
  *j = SW_YARN_JOB_NONE;
}

void sw_yarn_job_cancel(struct sw_yarn_job *j) {
  if (!j->pid) return;
  kill(j->pid, SIGKILL);   // a sampler it started ends by itself, unread
  job_end(j);
}

bool sw_yarn_job_start(struct sw_yarn_job *j, const struct sw_bar_colours *c,
                       const char *edge, int size) {
  sw_yarn_job_cancel(j);
  int fds[2];
  if (pipe2(fds, O_CLOEXEC) < 0) return false;
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return false;
  }
  if (pid == 0) {
    // Keep only the pipe: not the Wayland socket, nor the instance lock,
    // which would outlive a daemon that is being restarted.
    int out = fds[1];
    if (out != 3) dup2(out, 3);
    closefrom(4);
    fcntl(3, F_SETFD, FD_CLOEXEC);
    setpriority(PRIO_PROCESS, 0, 10);
    // A theme switch comes as several events: let the last one win before
    // decoding a wallpaper for any of them.
    nanosleep(&(struct timespec){ .tv_nsec = 250 * 1000000L }, NULL);
    struct yarn_answer a = { .yarn = sw_theme_bar_yarn(c, edge, size) };
    memcpy(a.text, g_last_answer, sizeof a.text);
    _exit(write(3, &a, sizeof a) == (ssize_t)sizeof a ? 0 : 1);
  }
  close(fds[1]);
  *j = (struct sw_yarn_job){ .pid = pid, .fd = fds[0] };
  return true;
}

bool sw_yarn_job_finish(struct sw_yarn_job *j, uint32_t *yarn) {
  if (!j->pid) return false;
  struct yarn_answer a;
  ssize_t n;
  while ((n = read(j->fd, &a, sizeof a)) < 0 && errno == EINTR) {}
  job_end(j);
  if (n != (ssize_t)sizeof a) return false;
  *yarn = a.yarn;
  memcpy(g_last_answer, a.text, sizeof g_last_answer);
  return true;
}
