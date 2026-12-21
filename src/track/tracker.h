// Window tracking: which windows exist, where they are, which is focused, and
// whether each should be wearing a sweater right now.
//
// The tracker is a pure state machine. It never touches a socket: the daemon
// feeds it Hyprland's JSON snapshots (j/clients, j/monitors) and event lines,
// and it reports what changed through a listener. That is what lets tests
// drive it from fixtures with no compositor running.
//
// Snapshots are the source of truth. Hyprland 0.57 sends no event when a
// window moves or resizes within its workspace (there is no `resizewindow`),
// so geometry only ever arrives in a snapshot, and the daemon polls for one.
// Events make the tracker react sooner: a closed window is dropped at once, a
// focus change is applied at once, and anything else marks the snapshot stale
// so the daemon fetches a fresh one without waiting for the next poll. This is
// the job reconcile.c did on macOS: events for speed, snapshots to recover
// whatever the events missed.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Global layout coordinates, in logical pixels, as Hyprland reports them.
struct sw_rect { int x, y, w, h; };

#define SW_MONITORS_MAX 16

struct sw_monitor {
  int id;
  char name[32];
  struct sw_rect area;   // logical size: pixels / scale, swapped when rotated
  float scale;
  int active_ws;         // workspace id shown on this monitor
  int special_ws;        // open special workspace id (negative), 0 = none
};

// Hyprland fullscreen modes (the client's "fullscreen" field).
enum { SW_FS_NONE = 0, SW_FS_MAXIMIZED = 1, SW_FS_FULLSCREEN = 2, SW_FS_BOTH = 3 };

struct sw_window {
  uint64_t address;
  char cls[128];        // Wayland class
  char app[64];         // rule lookup name, see appid.h
  struct sw_rect rect;
  int workspace;
  int monitor;
  int fullscreen;
  bool floating, pinned, hidden, mapped;

  // Derived by the tracker.
  bool shown;           // draw a sweater now
  bool focused;
  bool resizing;        // size changed recently; hidden until it settles
  double resize_at;     // ms timestamp of the last size change
};

// What a `changed` notification is about. Several bits can be set at once.
enum {
  SW_CHANGE_GEOMETRY = 1 << 0,   // rect moved or resized
  SW_CHANGE_SHOWN    = 1 << 1,   // shown flipped
  SW_CHANGE_FOCUS    = 1 << 2,   // focused flipped
  SW_CHANGE_APP      = 1 << 3,   // class (so app, so sweater) changed
  SW_CHANGE_MONITOR  = 1 << 4,   // moved to another output
};

struct sw_tracker_listener {
  void *ctx;
  void (*added)(void *ctx, const struct sw_window *w);
  void (*removed)(void *ctx, uint64_t address);
  void (*changed)(void *ctx, const struct sw_window *w, unsigned what);
};

// How long a window must keep one size before its sweater comes back. The
// macOS app hides sweaters while a window is live-resized, because redrawing a
// band for every intermediate size is wasted work and visibly lags behind.
#define SW_RESIZE_SETTLE_MS 150.0

struct sw_tracker {
  struct sw_window *windows;
  int count, cap;
  struct sw_monitor monitors[SW_MONITORS_MAX];
  int monitor_count;

  uint64_t active;        // focused window address, 0 = none
  bool active_known;      // an event or snapshot has told us

  // Set by events whose effect only a fresh snapshot can show. The daemon
  // fetches one and clears them; tests read them directly.
  bool clients_stale, monitors_stale;

  struct sw_tracker_listener listener;
};

void sw_tracker_init(struct sw_tracker *t, struct sw_tracker_listener listener);
void sw_tracker_free(struct sw_tracker *t);

// Apply a j/monitors reply. Returns false, leaving state untouched, if the
// JSON is not an array of monitors.
bool sw_tracker_apply_monitors(struct sw_tracker *t, const char *json);

// Apply a j/clients reply taken at `now` (ms, any monotonic clock). Windows
// absent from it are removed. Returns false, leaving state untouched, if the
// JSON is not an array of clients.
bool sw_tracker_apply_clients(struct sw_tracker *t, const char *json, double now);

// Apply one event from the event socket.
void sw_tracker_apply_event(struct sw_tracker *t, const char *event,
                            const char *data, double now);

// Lets resizes settle. Call whenever time passes; cheap when nothing is
// resizing. Returns true while any window is still settling, so the daemon
// knows to call again soon.
bool sw_tracker_tick(struct sw_tracker *t, double now);

const struct sw_window *sw_tracker_find(const struct sw_tracker *t, uint64_t address);
const struct sw_monitor *sw_tracker_monitor(const struct sw_tracker *t, int id);
