// The live loop: connects the tracker to a running Hyprland.
//
// Reads the event socket as lines arrive, fetches snapshots when an event says
// they are stale, and polls j/clients on a fixed interval because window
// geometry has no event of its own. Phase 4 will run its drawing from the same
// loop through the listener.

#pragma once

#include <signal.h>

#include "track/tracker.h"

// Same cadence as the macOS app's reconcile snapshot, while the desktop is in
// use: SW_POLL_ACTIVE_FOR_MS after the last Hyprland event or geometry change.
#define SW_POLL_MS 50
#define SW_POLL_ACTIVE_FOR_MS 3000
// Quiet desktop: no event, nothing moving. Saves ~70% of the idle wakeups and
// Hyprland round trips; the cost is that a drag starting from quiet is picked
// up within this long instead of within SW_POLL_MS.
// ponytail: fixed tiers; a drag-start signal from Hyprland would remove the trade.
#define SW_POLL_IDLE_MS 150
// While a window is moving or resizing, poll at display rate so a sweater
// keeps up with a drag. SW_POLL_FAST_FOR_MS after the last geometry change
// the loop drops back to SW_POLL_MS.
#define SW_POLL_FAST_MS 16
#define SW_POLL_FAST_FOR_MS 500

// More fds to wait on besides Hyprland's event socket: the overlay's Wayland
// connection, the config watcher. Return false from any callback to end the
// loop with status 1.
#define SW_LIVE_SOURCES 4

// How long the loop sleeps before the next j/clients snapshot, given when the
// last geometry change and the last Hyprland event happened.
int sw_live_poll_interval(double last_geometry_change, double last_event, double now);

struct sw_live_source {
  int fd;
  void *ctx;
  bool (*readable)(void *ctx);
};

struct sw_live_hooks {
  struct sw_live_source sources[SW_LIVE_SOURCES];
  int source_count;
  void *ctx;
  bool (*before_wait)(void *ctx);  // state is settled: draw and flush now
};

// Runs until `*stop` becomes non-zero or Hyprland goes away. Returns 0 on a
// requested stop, 1 on an IPC failure (reported on stderr). `hooks` may be
// NULL.
int sw_live_run(struct sw_tracker *t, volatile sig_atomic_t *stop,
                const struct sw_live_hooks *hooks);
