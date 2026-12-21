// The live loop: connects the tracker to a running Hyprland.
//
// Reads the event socket as lines arrive, fetches snapshots when an event says
// they are stale, and polls j/clients on a fixed interval because window
// geometry has no event of its own. Phase 4 will run its drawing from the same
// loop through the listener.

#pragma once

#include <signal.h>

#include "track/tracker.h"

// Same cadence as the macOS app's reconcile snapshot when nothing is moving.
#define SW_POLL_MS 50
// While a window is moving or resizing, poll at display rate so a sweater
// keeps up with a drag. SW_POLL_FAST_FOR_MS after the last geometry change
// the loop drops back to SW_POLL_MS.
#define SW_POLL_FAST_MS 16
#define SW_POLL_FAST_FOR_MS 500

// A second source to wait on, for the overlay's Wayland connection. All
// optional; return false from either callback to end the loop with status 1.
struct sw_live_hooks {
  void *ctx;
  int fd;                          // -1 = none
  bool (*readable)(void *ctx);     // `fd` has input
  bool (*before_wait)(void *ctx);  // state is settled: draw and flush now
};

// Runs until `*stop` becomes non-zero or Hyprland goes away. Returns 0 on a
// requested stop, 1 on an IPC failure (reported on stderr). `hooks` may be
// NULL.
int sw_live_run(struct sw_tracker *t, volatile sig_atomic_t *stop,
                const struct sw_live_hooks *hooks);
