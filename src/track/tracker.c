#include "track/tracker.h"

#include <json-c/json.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "track/appid.h"

// ---- JSON helpers -----------------------------------------------------------

static int get_int(json_object *o, const char *key, int fallback) {
  json_object *v;
  return json_object_object_get_ex(o, key, &v) ? json_object_get_int(v) : fallback;
}

static double get_double(json_object *o, const char *key, double fallback) {
  json_object *v;
  return json_object_object_get_ex(o, key, &v) ? json_object_get_double(v) : fallback;
}

static bool get_bool(json_object *o, const char *key, bool fallback) {
  json_object *v;
  return json_object_object_get_ex(o, key, &v) ? json_object_get_boolean(v) : fallback;
}

static const char *get_string(json_object *o, const char *key) {
  json_object *v;
  if (!json_object_object_get_ex(o, key, &v)) return "";
  const char *s = json_object_get_string(v);
  return s ? s : "";
}

// {"workspace": {"id": 3, ...}} -> 3. A missing id (Hyprland omits it for an
// unset special workspace) reads as 0.
static int get_workspace_id(json_object *o, const char *key) {
  json_object *ws;
  return json_object_object_get_ex(o, key, &ws) ? get_int(ws, "id", 0) : 0;
}

// [x, y] pairs: "at" and "size".
static bool get_pair(json_object *o, const char *key, int *a, int *b) {
  json_object *v;
  if (!json_object_object_get_ex(o, key, &v) || !json_object_is_type(v, json_type_array)
      || json_object_array_length(v) != 2) return false;
  *a = json_object_get_int(json_object_array_get_idx(v, 0));
  *b = json_object_get_int(json_object_array_get_idx(v, 1));
  return true;
}

// Addresses arrive as "0x56041574b1b0" in JSON and bare hex in events.
static uint64_t parse_address(const char *s) {
  if (!s || !*s) return 0;
  return strtoull(s, NULL, 16);
}

static void copy_str(char *dst, size_t cap, const char *src) {
  snprintf(dst, cap, "%s", src);
}

// ---- lookup -----------------------------------------------------------------

static struct sw_window *find(struct sw_tracker *t, uint64_t address) {
  for (int i = 0; i < t->count; i++)
    if (t->windows[i].address == address) return &t->windows[i];
  return NULL;
}

const struct sw_window *sw_tracker_find(const struct sw_tracker *t, uint64_t address) {
  return find((struct sw_tracker *)t, address);
}

const struct sw_monitor *sw_tracker_monitor(const struct sw_tracker *t, int id) {
  for (int i = 0; i < t->monitor_count; i++)
    if (t->monitors[i].id == id) return &t->monitors[i];
  return NULL;
}

// ---- derived state ------------------------------------------------------------

static bool workspace_visible(const struct sw_tracker *t, int ws) {
  for (int i = 0; i < t->monitor_count; i++) {
    const struct sw_monitor *m = &t->monitors[i];
    // An open special workspace covers the monitor's normal one; those
    // windows sit dimmed behind it and must not wear sweaters over it.
    if (m->special_ws) {
      if (m->special_ws == ws) return true;
    } else if (m->active_ws == ws) {
      return true;
    }
  }
  return false;
}

// Any fullscreen mode, maximized included, covers the rest of the workspace.
static bool covered_by_fullscreen(const struct sw_tracker *t, const struct sw_window *w) {
  for (int i = 0; i < t->count; i++) {
    const struct sw_window *o = &t->windows[i];
    if (o != w && o->mapped && !o->hidden && o->workspace == w->workspace
        && o->fullscreen != SW_FS_NONE) return true;
  }
  return false;
}

static bool has_titlebar(const struct sw_tracker *t, const struct sw_window *w) {
  const struct sw_hypr_options *o = &t->options;
  if (!o->bar_enabled || o->bar_height <= 0) return false;
  if (!o->bar_tag[0]) return true;           // stock hyprbars: every window
  // Omarchy: floating and tagged, but not the ones its rules keep bare.
  return w->floating && w->tagged && !w->no_bar;
}

static struct sw_rect frame_of(const struct sw_tracker *t, const struct sw_window *w) {
  struct sw_rect f = w->rect;
  if (has_titlebar(t, w)) {
    f.y -= t->options.bar_height;
    f.h += t->options.bar_height;
  }
  return f;
}

static bool compute_shown(const struct sw_tracker *t, const struct sw_window *w) {
  if (!w->mapped || w->hidden || w->resizing) return false;
  if (w->rect.w <= 0 || w->rect.h <= 0) return false;
  // True fullscreen leaves no room for a band; maximized keeps one.
  if (w->fullscreen == SW_FS_FULLSCREEN || w->fullscreen == SW_FS_BOTH) return false;
  if (!w->pinned && !workspace_visible(t, w->workspace)) return false;
  if (covered_by_fullscreen(t, w)) return false;
  return true;
}

// Recompute shown/focused for every window and report what flipped. `extra`
// carries per-window bits already known (geometry, app, monitor), indexed like
// t->windows; NULL means none.
static void refresh(struct sw_tracker *t, const unsigned *extra) {
  for (int i = 0; i < t->count; i++) {
    struct sw_window *w = &t->windows[i];
    unsigned what = extra ? extra[i] : 0;
    bool shown = compute_shown(t, w);
    bool focused = t->active_known && w->address == t->active;
    if (shown != w->shown) what |= SW_CHANGE_SHOWN;
    if (focused != w->focused) what |= SW_CHANGE_FOCUS;
    w->shown = shown;
    w->focused = focused;
    if (what && t->listener.changed) t->listener.changed(t->listener.ctx, w, what);
  }
}

// ---- lifecycle ------------------------------------------------------------------

void sw_tracker_init(struct sw_tracker *t, struct sw_tracker_listener listener) {
  memset(t, 0, sizeof *t);
  t->listener = listener;
}

void sw_tracker_free(struct sw_tracker *t) {
  free(t->windows);
  memset(t, 0, sizeof *t);
}

static void remove_at(struct sw_tracker *t, int i) {
  uint64_t address = t->windows[i].address;
  t->windows[i] = t->windows[--t->count];
  if (t->listener.removed) t->listener.removed(t->listener.ctx, address);
}

// ---- monitors ---------------------------------------------------------------------

bool sw_tracker_apply_monitors(struct sw_tracker *t, const char *json) {
  json_object *root = json_tokener_parse(json);
  if (!root || !json_object_is_type(root, json_type_array)) {
    json_object_put(root);
    return false;
  }
  struct sw_monitor next[SW_MONITORS_MAX];
  int n = 0;
  size_t len = json_object_array_length(root);
  for (size_t i = 0; i < len && n < SW_MONITORS_MAX; i++) {
    json_object *o = json_object_array_get_idx(root, i);
    if (!json_object_is_type(o, json_type_object) || get_bool(o, "disabled", false)) continue;
    struct sw_monitor *m = &next[n++];
    memset(m, 0, sizeof *m);
    m->id = get_int(o, "id", -1);
    copy_str(m->name, sizeof m->name, get_string(o, "name"));
    m->scale = (float)get_double(o, "scale", 1.0);
    if (m->scale <= 0.f) m->scale = 1.f;
    int pw = get_int(o, "width", 0), ph = get_int(o, "height", 0);
    // Odd wl_output transforms rotate by 90 or 270 degrees.
    if (get_int(o, "transform", 0) & 1) { int s = pw; pw = ph; ph = s; }
    m->area = (struct sw_rect){ get_int(o, "x", 0), get_int(o, "y", 0),
                                (int)(pw / m->scale + .5f), (int)(ph / m->scale + .5f) };
    m->active_ws = get_workspace_id(o, "activeWorkspace");
    m->special_ws = get_workspace_id(o, "specialWorkspace");
  }
  json_object_put(root);
  memcpy(t->monitors, next, sizeof next);
  t->monitor_count = n;
  t->monitors_stale = false;
  refresh(t, NULL);
  return true;
}

// ---- clients ------------------------------------------------------------------------

// Tags arrive as "omarchy-titlebar*": a trailing star marks a dynamic tag.
static bool has_tag(json_object *o, const char *tag) {
  json_object *tags;
  if (!tag[0] || !json_object_object_get_ex(o, "tags", &tags)
      || !json_object_is_type(tags, json_type_array)) return false;
  size_t want = strlen(tag);
  for (size_t i = 0; i < json_object_array_length(tags); i++) {
    const char *s = json_object_get_string(json_object_array_get_idx(tags, i));
    if (s && strncmp(s, tag, want) == 0 && (s[want] == '\0' || strcmp(s + want, "*") == 0))
      return true;
  }
  return false;
}

// The windows Omarchy's workspace-modes.lua gives `hyprbars:no_bar`, though
// they carry the titlebar tag like every other: picture-in-picture and webcam
// overlays stay bare. j/clients cannot tell, so the rules are mirrored here;
// Hyprland matches a rule's class as a whole string. (The Hermes HUD is
// matched by title too, which the tracker does not keep; it is a
// fullscreen-like overlay anyway.)
//
// Chromium-family browsers are not here: their rule is no_bar = "csd", a bar
// exactly when the browser asks the compositor to draw its frame, and Omarchy
// sets them to the system title bar, which asks. A browser switched back to
// its own frame shows no bar, and its sweater then sits a bar's height high;
// the request is Hyprland's alone, with no IPC to read it.
#define SW_NO_BAR_CLASS "^WebcamOverlay-(small|medium|large)$"

static bool omarchy_no_bar(json_object *o, const char *cls) {
  static regex_t re;
  static int compiled = 0;   // 1 ok, -1 failed
  if (!compiled) compiled = regcomp(&re, SW_NO_BAR_CLASS, REG_EXTENDED | REG_NOSUB) == 0 ? 1 : -1;
  if (has_tag(o, "pip")) return true;
  return compiled > 0 && cls[0] && regexec(&re, cls, 0, NULL, 0) == 0;
}

static void read_client(const struct sw_tracker *t, json_object *o, struct sw_window *w) {
  w->address = parse_address(get_string(o, "address"));
  copy_str(w->cls, sizeof w->cls, get_string(o, "class"));
  // Some windows set their class late; the initial one is better than none.
  if (!w->cls[0]) copy_str(w->cls, sizeof w->cls, get_string(o, "initialClass"));
  sweater_app_name(w->cls, w->app, sizeof w->app);
  get_pair(o, "at", &w->rect.x, &w->rect.y);
  get_pair(o, "size", &w->rect.w, &w->rect.h);
  w->workspace = get_workspace_id(o, "workspace");
  w->monitor = get_int(o, "monitor", -1);
  w->fullscreen = get_int(o, "fullscreen", 0);
  w->focus_history = get_int(o, "focusHistoryID", 0);
  w->floating = get_bool(o, "floating", false);
  w->pinned = get_bool(o, "pinned", false);
  w->hidden = get_bool(o, "hidden", false);
  w->mapped = get_bool(o, "mapped", true);
  w->tagged = has_tag(o, t->options.bar_tag);
  w->no_bar = omarchy_no_bar(o, w->cls);
  w->frame = frame_of(t, w);
  w->titlebar = has_titlebar(t, w);
}

bool sw_tracker_apply_clients(struct sw_tracker *t, const char *json, double now) {
  json_object *root = json_tokener_parse(json);
  if (!root || !json_object_is_type(root, json_type_array)) {
    json_object_put(root);
    return false;
  }
  size_t len = json_object_array_length(root);
  struct sw_window *seen = calloc(len + 1, sizeof *seen);
  if (!seen) {
    json_object_put(root);
    return false;
  }
  int n = 0;
  uint64_t first_focus = 0;
  for (size_t i = 0; i < len; i++) {
    json_object *o = json_object_array_get_idx(root, i);
    if (!json_object_is_type(o, json_type_object)) continue;
    read_client(t, o, &seen[n]);
    if (!seen[n].address) continue;
    if (get_int(o, "focusHistoryID", -1) == 0) first_focus = seen[n].address;
    n++;
  }
  json_object_put(root);

  // Gone from the snapshot: the event was missed, or never sent.
  for (int i = t->count; i-- > 0;) {
    bool present = false;
    for (int k = 0; k < n && !present; k++) present = seen[k].address == t->windows[i].address;
    if (!present) remove_at(t, i);
  }

  // Before any event has said otherwise, the head of the focus history is the
  // focused window. After that, events own focus: a snapshot's history can
  // lag an activewindowv2 that has already arrived.
  if (!t->active_known && first_focus) {
    t->active = first_focus;
    t->active_known = true;
  }

  if (t->count + n > t->cap) {
    int cap = t->cap ? t->cap : 16;
    while (cap < t->count + n) cap *= 2;
    struct sw_window *grown = realloc(t->windows, (size_t)cap * sizeof *grown);
    if (!grown) {
      free(seen);
      return false;
    }
    t->windows = grown;
    t->cap = cap;
  }
  unsigned *extra = calloc((size_t)t->count + (size_t)n + 1, sizeof *extra);
  if (!extra) {
    free(seen);
    return false;
  }

  for (int k = 0; k < n; k++) {
    struct sw_window *in = &seen[k];
    struct sw_window *w = find(t, in->address);
    if (!w) {
      // New: report it before any change so listeners can create state for
      // it. shown/focused start false and refresh() below raises them.
      w = &t->windows[t->count++];
      *w = *in;
      w->shown = w->focused = false;
      if (t->listener.added) t->listener.added(t->listener.ctx, w);
      continue;
    }
    unsigned what = 0;
    bool resized = in->rect.w != w->rect.w || in->rect.h != w->rect.h;
    if (resized || in->rect.x != w->rect.x || in->rect.y != w->rect.y
        || memcmp(&in->frame, &w->frame, sizeof in->frame) != 0) what |= SW_CHANGE_GEOMETRY;
    if (strcmp(in->cls, w->cls) != 0) what |= SW_CHANGE_APP;
    if (in->monitor != w->monitor) what |= SW_CHANGE_MONITOR;
    if (in->floating != w->floating || in->focus_history != w->focus_history)
      what |= SW_CHANGE_STACK;
    if (what & SW_CHANGE_GEOMETRY) t->last_geometry_change = now;
    bool resizing = w->resizing, focused = w->focused, shown = w->shown;
    double resize_at = w->resize_at;
    *w = *in;
    w->shown = shown;
    w->focused = focused;
    w->resizing = resizing || resized;
    w->resize_at = resized ? now : resize_at;
    extra[w - t->windows] = what;
  }
  free(seen);
  t->clients_stale = false;
  refresh(t, extra);
  free(extra);
  return true;
}

// ---- layers -------------------------------------------------------------------------

// {"eDP-1": {"levels": {"2": [{"namespace": "omarchy-bar", "x": 0, ...}]}}}
bool sw_tracker_apply_layers(struct sw_tracker *t, const char *json) {
  json_object *root = json_tokener_parse(json);
  if (!root || !json_object_is_type(root, json_type_object)) {
    json_object_put(root);
    return false;
  }
  struct sw_bar next[SW_MONITORS_MAX];
  int n = 0;
  json_object_object_foreach(root, monitor, mon) {
    json_object *levels;
    if (n >= SW_MONITORS_MAX || !json_object_object_get_ex(mon, "levels", &levels)
        || !json_object_is_type(levels, json_type_object)) continue;
    bool found = false;
    json_object_object_foreach(levels, level, list) {
      (void)level;
      if (found || !json_object_is_type(list, json_type_array)) continue;
      for (size_t i = 0; i < json_object_array_length(list) && !found; i++) {
        json_object *l = json_object_array_get_idx(list, i);
        if (strcmp(get_string(l, "namespace"), SW_BAR_NAMESPACE) != 0) continue;
        struct sw_bar *b = &next[n];
        copy_str(b->monitor, sizeof b->monitor, monitor);
        b->rect = (struct sw_rect){ get_int(l, "x", 0), get_int(l, "y", 0),
                                    get_int(l, "w", 0), get_int(l, "h", 0) };
        if (b->rect.w > 0 && b->rect.h > 0) { n++; found = true; }
      }
    }
  }
  json_object_put(root);
  memcpy(t->bars, next, sizeof next);
  t->bar_count = n;
  t->layers_stale = false;
  return true;
}

const struct sw_bar *sw_tracker_bar(const struct sw_tracker *t, const char *monitor) {
  for (int i = 0; i < t->bar_count; i++)
    if (strcmp(t->bars[i].monitor, monitor) == 0) return &t->bars[i];
  return NULL;
}

// ---- options ----------------------------------------------------------------------------

void sw_tracker_set_options(struct sw_tracker *t, const struct sw_hypr_options *o) {
  // A new titlebar look (a theme switch recolours it) moves no window, but
  // every knitted titlebar has to be drawn again.
  bool restyled = t->options.bar_color != o->bar_color || t->options.bar_text != o->bar_text
                  || t->options.bar_padding != o->bar_padding
                  || t->options.bar_button_padding != o->bar_button_padding
                  || t->options.bar_buttons_right != o->bar_buttons_right
                  || t->options.bar_app_icon != o->bar_app_icon;
  t->options = *o;
  t->options_stale = false;
  unsigned *extra = calloc((size_t)t->count + 1, sizeof *extra);
  for (int i = 0; i < t->count; i++) {
    struct sw_window *w = &t->windows[i];
    // `tagged` was read against the old tag name; the next snapshot rereads
    // it, and a new tag name is rare enough to wait for that.
    struct sw_rect f = frame_of(t, w);
    if (memcmp(&f, &w->frame, sizeof f) != 0 && extra) extra[i] = SW_CHANGE_GEOMETRY;
    w->frame = f;
    w->titlebar = has_titlebar(t, w);
    if (restyled && w->titlebar && extra) extra[i] |= SW_CHANGE_GEOMETRY;
  }
  t->clients_stale = true;
  refresh(t, extra);
  free(extra);
}

// ---- events ---------------------------------------------------------------------------

// Event data fields are comma-separated, but titles and workspace names can
// contain commas, so only the leading fields are ever split off.
static const char *field_end(const char *s) {
  const char *c = strchr(s, ',');
  return c ? c : s + strlen(s);
}

void sw_tracker_apply_event(struct sw_tracker *t, const char *event,
                            const char *data, double now) {
  (void)now;
  if (strcmp(event, "closewindow") == 0) {
    uint64_t address = parse_address(data);
    for (int i = 0; i < t->count; i++)
      if (t->windows[i].address == address) {
        remove_at(t, i);
        break;
      }
    if (t->active == address) t->active = 0;
    // A closed window can uncover others (fullscreen) or reflow the layout.
    t->clients_stale = true;
    refresh(t, NULL);
    return;
  }
  if (strcmp(event, "activewindowv2") == 0) {
    // Empty data: nothing is focused (an empty workspace).
    t->active = parse_address(data);
    t->active_known = true;
    refresh(t, NULL);
    return;
  }
  if (strcmp(event, "movewindowv2") == 0) {
    // ADDRESS,WORKSPACEID,WORKSPACENAME: apply the workspace now so the
    // sweater leaves with the window; geometry follows in the snapshot.
    const char *end = field_end(data);
    char address[32];
    snprintf(address, sizeof address, "%.*s", (int)(end - data), data);
    struct sw_window *w = find(t, parse_address(address));
    if (w && *end == ',') w->workspace = atoi(end + 1);
    t->clients_stale = true;
    refresh(t, NULL);
    return;
  }
  static const char *const monitor_events[] = {
    "workspacev2", "focusedmonv2", "activespecialv2", "moveworkspacev2",
    "monitoraddedv2", "monitorremovedv2", "destroyworkspacev2",
  };
  if ((strcmp(event, "openlayer") == 0 || strcmp(event, "closelayer") == 0)) {
    // Only the bar matters; every other layer (launchers, notifications,
    // the sweaters' own) comes and goes without changing anything here.
    if (strcmp(data, SW_BAR_NAMESPACE) == 0) t->layers_stale = true;
    return;
  }
  for (size_t i = 0; i < sizeof monitor_events / sizeof *monitor_events; i++)
    if (strcmp(event, monitor_events[i]) == 0) {
      t->monitors_stale = true;
      t->layers_stale = true;   // a monitor change moves or recreates its bar
      // Windows on the workspace that just appeared were already tracked,
      // but a monitor change can also move windows between outputs.
      if (strncmp(event, "monitor", 7) == 0 || strcmp(event, "moveworkspacev2") == 0)
        t->clients_stale = true;
      return;
    }
  static const char *const client_events[] = {
    "openwindow", "fullscreen", "changefloatingmode", "pin", "minimized",
    "togglegroup", "moveintogroup", "moveoutofgroup", "windowtitlev2",
  };
  for (size_t i = 0; i < sizeof client_events / sizeof *client_events; i++)
    if (strcmp(event, client_events[i]) == 0) {
      // windowtitlev2 matters only because some apps set their class with
      // their first title; a cheap snapshot settles it.
      t->clients_stale = true;
      return;
    }
  if (strcmp(event, "configreloaded") == 0) {
    t->clients_stale = t->monitors_stale = t->options_stale = t->layers_stale = true;
  }
}

// ---- time ---------------------------------------------------------------------------------

bool sw_tracker_tick(struct sw_tracker *t, double now) {
  bool settled = false, pending = false;
  for (int i = 0; i < t->count; i++) {
    struct sw_window *w = &t->windows[i];
    if (!w->resizing) continue;
    if (now - w->resize_at >= SW_RESIZE_SETTLE_MS) {
      w->resizing = false;
      settled = true;
    } else {
      pending = true;
    }
  }
  if (settled) refresh(t, NULL);
  return pending;
}
