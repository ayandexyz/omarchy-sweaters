#include "track/live.h"

#include <errno.h>
#include <json-c/json.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "hypr/ipc.h"

static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static bool refresh_monitors(struct sw_tracker *t) {
  char err[256];
  char *reply = hypr_request("j/monitors", err, sizeof err);
  if (!reply) {
    fprintf(stderr, "omarchy-sweaters: monitors: %s\n", err);
    return false;
  }
  bool ok = sw_tracker_apply_monitors(t, reply);
  if (!ok) fprintf(stderr, "omarchy-sweaters: monitors: unexpected reply\n");
  free(reply);
  return ok;
}

static bool refresh_clients(struct sw_tracker *t) {
  char err[256];
  char *reply = hypr_request("j/clients", err, sizeof err);
  if (!reply) {
    fprintf(stderr, "omarchy-sweaters: clients: %s\n", err);
    return false;
  }
  bool ok = sw_tracker_apply_clients(t, reply, now_ms());
  if (!ok) fprintf(stderr, "omarchy-sweaters: clients: unexpected reply\n");
  free(reply);
  return ok;
}

// One j/getoption reply: {"option": ..., "int": 30} or "bool" or "str".
// Returns NULL when the option does not exist (Hyprland answers in plain text,
// e.g. without the titlebar plugin); the caller owns the result.
static json_object *get_option(const char *name) {
  char cmd[128], err[256];
  snprintf(cmd, sizeof cmd, "j/getoption %s", name);
  char *reply = hypr_request(cmd, err, sizeof err);
  if (!reply) return NULL;
  json_object *root = json_tokener_parse(reply);
  free(reply);
  if (root && !json_object_is_type(root, json_type_object)) {
    json_object_put(root);
    return NULL;
  }
  return root;
}

static int option_int(const char *name, int fallback) {
  json_object *root = get_option(name), *v;
  int r = fallback;
  if (root && json_object_object_get_ex(root, "int", &v)) r = json_object_get_int(v);
  else if (root && json_object_object_get_ex(root, "bool", &v)) r = json_object_get_boolean(v);
  json_object_put(root);
  return r;
}

// A colour, 0xAARRGGBB. Hyprland sends it as a plain integer, and most are
// past INT32_MAX, which json_object_get_int would clamp.
static uint32_t option_color(const char *name, uint32_t fallback) {
  json_object *root = get_option(name), *v;
  uint32_t r = fallback;
  if (root && json_object_object_get_ex(root, "int", &v)) r = (uint32_t)json_object_get_int64(v);
  json_object_put(root);
  return r;
}

static void option_str(const char *name, char *out, size_t cap) {
  json_object *root = get_option(name), *v;
  out[0] = '\0';
  if (root && json_object_object_get_ex(root, "str", &v))
    snprintf(out, cap, "%s", json_object_get_string(v));
  json_object_put(root);
}

static void refresh_options(struct sw_tracker *t) {
  struct sw_hypr_options o = {0};
  int rounding = option_int("decoration:rounding", 0);
  o.rounding = rounding > 0 ? (float)rounding : 0.f;
  o.bar_enabled = option_int("plugin:hyprbars:enabled", 0) != 0;
  o.bar_height = o.bar_enabled ? option_int("plugin:hyprbars:bar_height", 0) : 0;
  option_str("plugin:hyprbars:workspace_tag", o.bar_tag, sizeof o.bar_tag);
  // The fallbacks are the plugin's own defaults.
  o.bar_color = option_color("plugin:hyprbars:bar_color", 0xff1f1f1fu);
  o.bar_text = option_color("plugin:hyprbars:col.text", 0xffffffffu);
  o.bar_padding = option_int("plugin:hyprbars:bar_padding", 7);
  o.bar_button_padding = option_int("plugin:hyprbars:bar_button_padding", 5);
  char align[16];
  option_str("plugin:hyprbars:bar_buttons_alignment", align, sizeof align);
  o.bar_buttons_right = strcmp(align, "left") != 0;
  o.bar_app_icon = option_int("plugin:hyprbars:bar_app_icon", 0) != 0;
  sw_tracker_set_options(t, &o);
}

static bool refresh_layers(struct sw_tracker *t) {
  char err[256];
  char *reply = hypr_request("j/layers", err, sizeof err);
  if (!reply) {
    fprintf(stderr, "omarchy-sweaters: layers: %s\n", err);
    return false;
  }
  bool ok = sw_tracker_apply_layers(t, reply);
  if (!ok) fprintf(stderr, "omarchy-sweaters: layers: unexpected reply\n");
  free(reply);
  return ok;
}

static void on_event(void *ctx, const char *event, const char *data) {
  sw_tracker_apply_event(ctx, event, data, now_ms());
}

int sw_live_poll_interval(double last_geometry_change, double last_event, double now) {
  if (now - last_geometry_change < SW_POLL_FAST_FOR_MS) return SW_POLL_FAST_MS;
  double last = last_event > last_geometry_change ? last_event : last_geometry_change;
  return now - last < SW_POLL_ACTIVE_FOR_MS ? SW_POLL_MS : SW_POLL_IDLE_MS;
}

int sw_live_run(struct sw_tracker *t, volatile sig_atomic_t *stop,
                const struct sw_live_hooks *hooks) {
  struct sw_live_hooks none = {0};
  if (!hooks) hooks = &none;
  char err[256];
  // Subscribe before the first snapshot, so nothing that happens in between
  // is lost: an event for a window the snapshot already shows is harmless.
  int fd = hypr_events_open(err, sizeof err);
  if (fd < 0) {
    fprintf(stderr, "omarchy-sweaters: events: %s\n", err);
    return 1;
  }
  refresh_options(t);
  if (!refresh_monitors(t) || !refresh_layers(t) || !refresh_clients(t)) {
    close(fd);
    return 1;
  }

  struct hypr_lines lines = {0};
  double last_event = now_ms();
  double next_poll = last_event + SW_POLL_MS;
  int status = 0;
  while (!*stop) {
    if (hooks->before_wait && !hooks->before_wait(hooks->ctx)) { status = 1; break; }
    int timeout = (int)(next_poll - now_ms());
    if (timeout < 0) timeout = 0;
    struct pollfd pfd[1 + SW_LIVE_SOURCES] = { { .fd = fd, .events = POLLIN } };
    for (int i = 0; i < hooks->source_count; i++)
      pfd[1 + i] = (struct pollfd){ .fd = hooks->sources[i].fd, .events = POLLIN };
    int ready = poll(pfd, (nfds_t)(1 + hooks->source_count), timeout);
    if (ready < 0) {
      if (errno == EINTR) continue;
      fprintf(stderr, "omarchy-sweaters: poll: %s\n", strerror(errno));
      status = 1;
      break;
    }
    bool failed = false;
    for (int i = 0; i < hooks->source_count && !failed; i++)
      if (pfd[1 + i].revents & (POLLIN | POLLHUP | POLLERR))
        failed = !hooks->sources[i].readable(hooks->sources[i].ctx);
    if (failed) { status = 1; break; }
    if (pfd[0].revents & (POLLIN | POLLHUP | POLLERR)) {
      last_event = now_ms();
      char chunk[4096];
      ssize_t n;
      while ((n = read(fd, chunk, sizeof chunk)) > 0)
        hypr_lines_feed(&lines, chunk, (size_t)n, on_event, t);
      if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
        fprintf(stderr, "omarchy-sweaters: Hyprland closed the event socket\n");
        status = 1;
        break;
      }
    }

    if (t->options_stale) refresh_options(t);
    // Monitors first: which workspaces are visible decides what is shown.
    if (t->monitors_stale && !refresh_monitors(t)) { status = 1; break; }
    if (t->layers_stale && !refresh_layers(t)) { status = 1; break; }
    double now = now_ms();
    if (t->clients_stale || now >= next_poll) {
      if (!refresh_clients(t)) { status = 1; break; }
      now = now_ms();
      next_poll = now + sw_live_poll_interval(t->last_geometry_change, last_event, now);
    }
    sw_tracker_tick(t, now_ms());
  }
  close(fd);
  return status;
}
