// The live loop: connects the tracker to a running Hyprland.
//
// Reads the event socket as lines arrive, fetches snapshots when an event says
// they are stale, and polls j/clients on a fixed interval because window
// geometry has no event of its own. Phase 4 will run its drawing from the same
// loop through the listener.

#pragma once

#include <signal.h>

#include "track/tracker.h"

// Same cadence as the macOS app's reconcile snapshot.
#define SW_POLL_MS 50

// Runs until `*stop` becomes non-zero or Hyprland goes away. Returns 0 on a
// requested stop, 1 on an IPC failure (reported on stderr).
int sw_live_run(struct sw_tracker *t, volatile sig_atomic_t *stop);
