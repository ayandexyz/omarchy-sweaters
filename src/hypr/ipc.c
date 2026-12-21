#include "hypr/ipc.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

bool hypr_socket_path(const char *name, char *out, size_t outlen,
                      char *err, size_t errlen) {
  const char *sig = getenv("HYPRLAND_INSTANCE_SIGNATURE");
  if (!sig || !*sig) {
    snprintf(err, errlen, "HYPRLAND_INSTANCE_SIGNATURE is not set; is Hyprland running?");
    return false;
  }
  // Hyprland moved its sockets from /tmp/hypr to the runtime dir in 0.40.
  // Without XDG_RUNTIME_DIR there is nowhere sensible to look.
  const char *run = getenv("XDG_RUNTIME_DIR");
  if (!run || !*run) {
    snprintf(err, errlen, "XDG_RUNTIME_DIR is not set");
    return false;
  }
  struct sockaddr_un probe;
  size_t cap = outlen < sizeof probe.sun_path ? outlen : sizeof probe.sun_path;
  int n = snprintf(out, cap, "%s/hypr/%s/%s", run, sig, name);
  if (n < 0 || (size_t)n >= cap) {
    snprintf(err, errlen, "Hyprland socket path is too long");
    return false;
  }
  return true;
}

static int connect_to(const char *name, char *err, size_t errlen) {
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  if (!hypr_socket_path(name, addr.sun_path, sizeof addr.sun_path, err, errlen))
    return -1;
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    snprintf(err, errlen, "socket: %s", strerror(errno));
    return -1;
  }
  if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
    snprintf(err, errlen, "connect %s: %s", addr.sun_path, strerror(errno));
    close(fd);
    return -1;
  }
  return fd;
}

char *hypr_request(const char *command, char *err, size_t errlen) {
  int fd = connect_to(".socket.sock", err, errlen);
  if (fd < 0) return NULL;

  size_t len = strlen(command), sent = 0;
  while (sent < len) {
    ssize_t w = write(fd, command + sent, len - sent);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) {
      snprintf(err, errlen, "write: %s", strerror(errno));
      close(fd);
      return NULL;
    }
    sent += (size_t)w;
  }

  size_t cap = 8192, used = 0;
  char *reply = malloc(cap);
  if (!reply) {
    snprintf(err, errlen, "out of memory");
    close(fd);
    return NULL;
  }
  for (;;) {
    if (cap - used < 4096) {
      char *grown = realloc(reply, cap * 2);
      if (!grown) {
        snprintf(err, errlen, "out of memory");
        free(reply);
        close(fd);
        return NULL;
      }
      reply = grown;
      cap *= 2;
    }
    ssize_t r = read(fd, reply + used, cap - used - 1);
    if (r < 0 && errno == EINTR) continue;
    if (r < 0) {
      snprintf(err, errlen, "read: %s", strerror(errno));
      free(reply);
      close(fd);
      return NULL;
    }
    if (r == 0) break;
    used += (size_t)r;
  }
  close(fd);
  reply[used] = '\0';
  return reply;
}

int hypr_events_open(char *err, size_t errlen) {
  int fd = connect_to(".socket2.sock", err, errlen);
  if (fd < 0) return -1;
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    snprintf(err, errlen, "fcntl: %s", strerror(errno));
    close(fd);
    return -1;
  }
  return fd;
}

static void deliver(char *line, hypr_event_fn on_event, void *ctx) {
  char *sep = strstr(line, ">>");
  if (!sep) return;   // not an event line; Hyprland never sends these
  *sep = '\0';
  on_event(ctx, line, sep + 2);
}

void hypr_lines_feed(struct hypr_lines *l, const char *chunk, size_t n,
                     hypr_event_fn on_event, void *ctx) {
  for (size_t i = 0; i < n; i++) {
    char c = chunk[i];
    if (c == '\n') {
      if (!l->overflow && l->len > 0) {
        l->buf[l->len] = '\0';
        deliver(l->buf, on_event, ctx);
      }
      l->len = 0;
      l->overflow = false;
      continue;
    }
    if (l->overflow) continue;
    if (l->len + 1 >= sizeof l->buf) {
      l->overflow = true;
      l->len = 0;
      continue;
    }
    l->buf[l->len++] = c;
  }
}
