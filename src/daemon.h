// The daemon: tracker + overlay + config, in one live loop.
//
// Settings, apps.conf and user charts are all reloaded the moment their files
// change (config/watch.h), so the CLI never needs to reach the daemon: it
// edits settings.conf and the daemon notices.

#pragma once

#include <signal.h>
#include <stdbool.h>

// Runs until `*stop` or Hyprland goes away. `width` > 0 overrides the
// settings file's width for this run only. Returns a process exit status.
int sw_daemon_run(float width, volatile sig_atomic_t *stop);

// Whether a daemon is running for this user (it holds the instance lock).
bool sw_daemon_running(void);
