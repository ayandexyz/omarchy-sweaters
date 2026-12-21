#include "track/live.h"

#include <errno.h>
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

static void on_event(void *ctx, const char *event, const char *data) {
  sw_tracker_apply_event(ctx, event, data, now_ms());
}

int sw_live_run(struct sw_tracker *t, volatile sig_atomic_t *stop) {
  char err[256];
  // Subscribe before the first snapshot, so nothing that happens in between
  // is lost: an event for a window the snapshot already shows is harmless.
  int fd = hypr_events_open(err, sizeof err);
  if (fd < 0) {
    fprintf(stderr, "omarchy-sweaters: events: %s\n", err);
    return 1;
  }
  if (!refresh_monitors(t) || !refresh_clients(t)) {
    close(fd);
    return 1;
  }

  struct hypr_lines lines = {0};
  double next_poll = now_ms() + SW_POLL_MS;
  int status = 0;
  while (!*stop) {
    int timeout = (int)(next_poll - now_ms());
    if (timeout < 0) timeout = 0;
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int ready = poll(&pfd, 1, timeout);
    if (ready < 0) {
      if (errno == EINTR) continue;
      fprintf(stderr, "omarchy-sweaters: poll: %s\n", strerror(errno));
      status = 1;
      break;
    }
    if (ready > 0) {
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

    // Monitors first: which workspaces are visible decides what is shown.
    if (t->monitors_stale && !refresh_monitors(t)) { status = 1; break; }
    double now = now_ms();
    if (t->clients_stale || now >= next_poll) {
      if (!refresh_clients(t)) { status = 1; break; }
      next_poll = now + SW_POLL_MS;
    }
    sw_tracker_tick(t, now_ms());
  }
  close(fd);
  return status;
}
