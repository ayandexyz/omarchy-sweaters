#include "cli.h"

#include <errno.h>
#include <json-c/json.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

#include "config/settings.h"
#include "daemon.h"
#include "hypr/ipc.h"
#include "knit/chart.h"

const char *const sw_cli_usage =
  "  status                  show the settings and whether the daemon runs\n"
  "  pause | resume | toggle stop or restart drawing, without quitting\n"
  "  width [PX]              show or set the band width (2 to 64)\n"
  "  pattern [NAME]          list patterns, or set by-app, none or a chart\n"
  "  inactive [LOOK]         unfocused windows: colour, dim or grey\n"
  "  app on|off|toggle [CLASS]  one app; no CLASS = the focused window\n"
  "  apps on|off             every app, clearing per-app exceptions\n"
  "  bar on [PATTERN] | off  knit the Omarchy bar (plain, or a chart)\n"
  "  bar pattern NAME        the bar's chart, none for plain, same to follow pattern\n";

static const char *const k_looks[] = { "colour", "dim", "grey" };

static int load(struct sw_settings *s) {
  sw_settings_init(s);
  if (!sw_settings_load(s)) {
    fprintf(stderr, "omarchy-sweaters: cannot read %s: %s\n", sw_settings_path(), strerror(errno));
    return 1;
  }
  return 0;
}

// Save, then say whether it is live.
static int save(struct sw_settings *s, const char *what) {
  int status = 0;
  if (!sw_settings_save(s)) {
    fprintf(stderr, "omarchy-sweaters: cannot write %s: %s\n", sw_settings_path(), strerror(errno));
    status = 1;
  } else {
    printf("%s%s\n", what, sw_daemon_running() ? "" : " (applies when omarchy-sweaters starts)");
  }
  sw_settings_free(s);
  return status;
}

// The focused window's class, for `app off` with no argument. `quiet` skips
// the error messages, for `status`, where no Hyprland is not an error.
static bool focused_class_q(char *out, size_t cap, bool quiet) {
  char err[256];
  char *reply = hypr_request("j/activewindow", err, sizeof err);
  if (!reply) {
    if (!quiet) fprintf(stderr, "omarchy-sweaters: %s\n", err);
    return false;
  }
  json_object *root = json_tokener_parse(reply), *v;
  bool ok = root && json_object_object_get_ex(root, "class", &v)
            && json_object_get_string(v) && *json_object_get_string(v);
  if (ok) snprintf(out, cap, "%s", json_object_get_string(v));
  else if (!quiet) fprintf(stderr, "omarchy-sweaters: no focused window; name a class\n");
  json_object_put(root);
  free(reply);
  return ok;
}

static bool focused_class(char *out, size_t cap) { return focused_class_q(out, cap, false); }

// Runs `omarchy ARGS...` directly (no shell), capturing the first line of its
// output into `out` when given. SW_OMARCHY replaces `omarchy`, for tests.
// Returns its exit status, or -1 if it could not run.
static int omarchy(const char *const *args, char *out, size_t cap) {
  const char *bin = getenv("SW_OMARCHY");
  if (!bin || !*bin) bin = "omarchy";
  int pipefd[2];
  if (pipe(pipefd) < 0) return -1;
  pid_t pid = fork();
  if (pid < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    return -1;
  }
  if (pid == 0) {
    dup2(pipefd[1], 1);
    close(pipefd[0]);
    close(pipefd[1]);
    const char *argv[8] = { bin };
    for (int i = 0; args[i] && i < 6; i++) argv[i + 1] = args[i];
    execvp(bin, (char *const *)argv);
    _exit(127);
  }
  close(pipefd[1]);
  char buf[256];
  size_t len = 0;
  ssize_t r;
  while ((r = read(pipefd[0], buf + len, sizeof buf - 1 - len)) > 0) len += (size_t)r;
  close(pipefd[0]);
  buf[len] = '\0';
  if (out && cap) {
    // First line only, cut to fit: the caller wants a one-word answer.
    size_t n = strcspn(buf, "\n");
    if (n >= cap) n = cap - 1;
    memcpy(out, buf, n);
    out[n] = '\0';
  }
  int status;
  if (waitpid(pid, &status, 0) < 0) return -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int cmd_status(void) {
  struct sw_settings s;
  if (load(&s)) return 1;
  printf("daemon:   %s\n", sw_daemon_running() ? "running" : "not running");
  printf("enabled:  %s\n", s.enabled ? "yes" : "no (paused)");
  printf("width:    %g\n", (double)s.width);
  printf("pattern:  %s\n", s.pattern);
  printf("inactive: %s\n", k_looks[s.inactive]);
  printf("bar:      %s%s%s\n", s.bar ? "knitted" : "off",
         s.bar && strcmp(sw_settings_bar_chart(&s), "none") ? ", " : "",
         s.bar && strcmp(sw_settings_bar_chart(&s), "none") ? sw_settings_bar_chart(&s) : "");
  printf("apps:     %s by default\n", s.apps_on ? "on" : "off");
  for (int i = 0; i < s.exception_count; i++)
    printf("          %-3s %s\n", s.exceptions[i].on ? "on" : "off", s.exceptions[i].cls);
  // The bar widget reads this line to label its "this app" switch.
  char cls[SW_CLASS_MAX];
  if (focused_class_q(cls, sizeof cls, true))
    printf("focused:  %s %s\n", sw_settings_app_on(&s, cls) ? "on" : "off", cls);
  printf("config:   %s\n", sw_config_dir());
  sw_settings_free(&s);
  return 0;
}

static int cmd_enabled(int mode) {   // 0 pause, 1 resume, 2 toggle
  struct sw_settings s;
  if (load(&s)) return 1;
  s.enabled = mode == 2 ? !s.enabled : mode == 1;
  return save(&s, s.enabled ? "resumed" : "paused");
}

static int cmd_width(int argc, char **argv) {
  struct sw_settings s;
  if (load(&s)) return 1;
  if (argc < 2) {
    printf("%g\n", (double)s.width);
    sw_settings_free(&s);
    return 0;
  }
  char *end;
  float w = strtof(argv[1], &end);
  if (*end || !isfinite(w) || w < 2.f || w > 64.f) {
    fprintf(stderr, "omarchy-sweaters: width wants a number from 2 to 64, got '%s'\n", argv[1]);
    sw_settings_free(&s);
    return 2;
  }
  s.width = w;
  char what[64];
  snprintf(what, sizeof what, "width %g", (double)s.width);
  return save(&s, what);
}

static int cmd_pattern(int argc, char **argv) {
  struct sw_settings s;
  if (load(&s)) return 1;
  int count = knit_charts_load(sw_charts_dir());
  if (argc < 2) {
    printf("%s by-app   each app's own sweater\n", strcmp(s.pattern, "by-app") ? " " : "*");
    printf("%s none     plain knit\n", strcmp(s.pattern, "none") ? " " : "*");
    for (int i = 0; i < count; i++)
      printf("%s %s%s\n", strcmp(s.pattern, g_charts[i].name) ? " " : "*", g_charts[i].name,
             g_charts[i].custom ? "   (yours)" : "");
    sw_settings_free(&s);
    return 0;
  }
  const char *name = argv[1];
  if (strcmp(name, "by-app") && strcmp(name, "none") && knit_chart_index(name) < 0) {
    fprintf(stderr, "omarchy-sweaters: no pattern '%s'; `omarchy-sweaters pattern` lists them\n", name);
    sw_settings_free(&s);
    return 2;
  }
  snprintf(s.pattern, sizeof s.pattern, "%s", name);
  char what[96];
  snprintf(what, sizeof what, "pattern %s", name);
  return save(&s, what);
}

static int cmd_inactive(int argc, char **argv) {
  struct sw_settings s;
  if (load(&s)) return 1;
  if (argc < 2) {
    printf("%s\n", k_looks[s.inactive]);
    sw_settings_free(&s);
    return 0;
  }
  char line[64];
  snprintf(line, sizeof line, "inactive = %.40s", argv[1]);
  if (sw_settings_parse(&s, line)) {
    fprintf(stderr, "omarchy-sweaters: inactive wants colour, dim or grey, got '%s'\n", argv[1]);
    sw_settings_free(&s);
    return 2;
  }
  char what[64];
  snprintf(what, sizeof what, "inactive windows: %s", k_looks[s.inactive]);
  return save(&s, what);
}

static int cmd_app(int argc, char **argv) {
  if (argc < 2 || (strcmp(argv[1], "on") && strcmp(argv[1], "off") && strcmp(argv[1], "toggle"))) {
    fprintf(stderr, "usage: omarchy-sweaters app on|off|toggle [CLASS]\n");
    return 2;
  }
  char cls[SW_CLASS_MAX];
  if (argc >= 3) {
    if (strlen(argv[2]) >= sizeof cls) {
      fprintf(stderr, "omarchy-sweaters: class name too long\n");
      return 2;
    }
    snprintf(cls, sizeof cls, "%s", argv[2]);
  } else if (!focused_class(cls, sizeof cls)) {
    return 1;
  }
  struct sw_settings s;
  if (load(&s)) return 1;
  bool on = !strcmp(argv[1], "toggle") ? !sw_settings_app_on(&s, cls) : !strcmp(argv[1], "on");
  sw_settings_set_app(&s, cls, on);
  char what[SW_CLASS_MAX + 16];
  snprintf(what, sizeof what, "%s: %s", cls, on ? "on" : "off");
  return save(&s, what);
}

static int cmd_apps(int argc, char **argv) {
  if (argc < 2 || (strcmp(argv[1], "on") && strcmp(argv[1], "off"))) {
    fprintf(stderr, "usage: omarchy-sweaters apps on|off\n");
    return 2;
  }
  struct sw_settings s;
  if (load(&s)) return 1;
  sw_settings_set_all(&s, !strcmp(argv[1], "on"));
  return save(&s, s.apps_on ? "every app on" : "every app off");
}

static bool known_pattern(const char *name) {
  knit_charts_load(sw_charts_dir());
  return !strcmp(name, "none") || knit_chart_index(name) >= 0;
}

// `bar on` also makes the Omarchy bar's own background transparent, or the
// wool underneath would never show; the old background is remembered once
// (a second `bar on` must not remember "none") for `bar off` to restore.
static int cmd_bar(int argc, char **argv) {
  struct sw_settings s;
  if (load(&s)) return 1;
  const char *verb = argc >= 2 ? argv[1] : "";
  if (!*verb) {
    printf("%s %s\n", s.bar ? "on" : "off", s.bar_pattern);
    sw_settings_free(&s);
    return 0;
  }
  if (!strcmp(verb, "pattern") || !strcmp(verb, "on")) {
    const char *pattern = argc >= 3 ? argv[2] : NULL;
    if (!strcmp(verb, "pattern") && !pattern) {
      fprintf(stderr, "usage: omarchy-sweaters bar pattern NAME\n");
      sw_settings_free(&s);
      return 2;
    }
    if (pattern && strcmp(pattern, "same") && !known_pattern(pattern)) {
      fprintf(stderr, "omarchy-sweaters: no pattern '%s'; `omarchy-sweaters pattern` lists them\n", pattern);
      sw_settings_free(&s);
      return 2;
    }
    if (pattern) snprintf(s.bar_pattern, sizeof s.bar_pattern, "%s", pattern);
  }
  if (!strcmp(verb, "on")) {
    if (!s.bar_restore[0]) {
      char current[16] = "";
      const char *get[] = { "bar", "background", NULL };
      if (omarchy(get, current, sizeof current) == 0
          && (!strcmp(current, "opaque") || !strcmp(current, "glassy")))
        snprintf(s.bar_restore, sizeof s.bar_restore, "%s", current);
    }
    if (s.bar_restore[0]) {
      const char *set[] = { "bar", "background", "none", NULL };
      if (omarchy(set, NULL, 0) != 0)
        fprintf(stderr, "omarchy-sweaters: could not make the bar transparent; "
                        "run: omarchy bar background none\n");
    }
    s.bar = true;
  } else if (!strcmp(verb, "off")) {
    if (s.bar_restore[0]) {
      const char *set[] = { "bar", "background", s.bar_restore, NULL };
      if (omarchy(set, NULL, 0) != 0)
        fprintf(stderr, "omarchy-sweaters: could not restore the bar; "
                        "run: omarchy bar background %s\n", s.bar_restore);
      s.bar_restore[0] = '\0';
    }
    s.bar = false;
  } else if (strcmp(verb, "pattern") != 0) {
    fprintf(stderr, "usage: omarchy-sweaters bar on [PATTERN] | off | pattern NAME\n");
    sw_settings_free(&s);
    return 2;
  }
  char what[96];
  snprintf(what, sizeof what, "bar %s%s%s", s.bar ? "knitted" : "off",
           strcmp(sw_settings_bar_chart(&s), "none") ? ", " : "",
           strcmp(sw_settings_bar_chart(&s), "none") ? sw_settings_bar_chart(&s) : "");
  return save(&s, what);
}

int sw_cli_run(int argc, char **argv) {
  const char *c = argv[0];
  if (!strcmp(c, "status")) return cmd_status();
  if (!strcmp(c, "pause")) return cmd_enabled(0);
  if (!strcmp(c, "resume")) return cmd_enabled(1);
  if (!strcmp(c, "toggle")) return cmd_enabled(2);
  if (!strcmp(c, "width")) return cmd_width(argc, argv);
  if (!strcmp(c, "pattern")) return cmd_pattern(argc, argv);
  if (!strcmp(c, "inactive")) return cmd_inactive(argc, argv);
  if (!strcmp(c, "app")) return cmd_app(argc, argv);
  if (!strcmp(c, "apps")) return cmd_apps(argc, argv);
  if (!strcmp(c, "bar")) return cmd_bar(argc, argv);
  return -1;
}
