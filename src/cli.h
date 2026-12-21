// The control commands: `omarchy-sweaters pause`, `app off`, `width 14`...
//
// Each one edits settings.conf; a running daemon applies the change within a
// frame (see daemon.h). They work whether or not the daemon is running, and
// say which.

#pragma once

#include <stdbool.h>

// Runs `argv[0]` (the command name) with its arguments. Returns an exit
// status, or -1 if `argv[0]` is not a command, so the caller can treat it as
// an unknown option.
int sw_cli_run(int argc, char **argv);

// One line per command, for --help.
extern const char *const sw_cli_usage;
