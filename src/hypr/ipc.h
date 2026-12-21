// Hyprland IPC: the request socket and the event socket.
//
// Hyprland serves two Unix sockets under
// $XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/:
//
//   .socket.sock   one request per connection: write a command such as
//                  "j/clients", read the reply until EOF.
//   .socket2.sock  a stream of "EVENT>>DATA\n" lines, forever.
//
// Nothing here parses replies or interprets events; that is the tracker's job.
// Keeping this layer dumb is what lets the tracker be tested without a
// compositor.

#pragma once

#include <stdbool.h>
#include <stddef.h>

// Fills `out` with the socket path for `name` (".socket.sock" or
// ".socket2.sock"). Returns false, with a reason in `err`, when the instance
// signature is unset or the path does not fit a sockaddr_un.
bool hypr_socket_path(const char *name, char *out, size_t outlen,
                      char *err, size_t errlen);

// Sends `command` on a fresh request connection and returns the whole reply,
// NUL-terminated, in a malloc'd buffer the caller frees. NULL on failure, with
// a reason in `err`.
char *hypr_request(const char *command, char *err, size_t errlen);

// Opens the event socket. Returns a non-blocking fd, or -1 with `err` set.
int hypr_events_open(char *err, size_t errlen);

// Event lines arrive in arbitrary chunks: a read can end mid-line or hold
// several lines. The splitter buffers the tail and hands complete lines, split
// into event name and data, to `on_event`. Lines longer than the buffer are
// dropped whole rather than delivered truncated.
#define HYPR_LINE_MAX 4096

typedef void (*hypr_event_fn)(void *ctx, const char *event, const char *data);

struct hypr_lines {
  char buf[HYPR_LINE_MAX];
  size_t len;
  bool overflow;   // discarding until the next newline
};

void hypr_lines_feed(struct hypr_lines *l, const char *chunk, size_t n,
                     hypr_event_fn on_event, void *ctx);
