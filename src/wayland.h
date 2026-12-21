// Wayland connection and global registry for Omarchy Sweaters.
//
// Phase 0 scope: connect to the compositor, enumerate the registry, and bind
// the globals the overlay backend will need. No surfaces are created here —
// that is phase 4.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wl_display;
struct wl_registry;
struct wl_compositor;
struct wl_shm;
struct zwlr_layer_shell_v1;

#define SW_MAX_GLOBALS 96
#define SW_INTERFACE_LEN 64

struct sw_global {
  uint32_t name;
  char interface[SW_INTERFACE_LEN];
  uint32_t version;
};

struct sw_wayland {
  struct wl_display *display;
  struct wl_registry *registry;
  struct wl_compositor *compositor;
  struct wl_shm *shm;
  struct zwlr_layer_shell_v1 *layer_shell;

  struct sw_global globals[SW_MAX_GLOBALS];
  int global_count;
};

// Connects and binds the required globals. Returns false and fills `err` on
// failure; `err` is always NUL-terminated when `errlen` > 0.
bool sw_wayland_connect(struct sw_wayland *w, char *err, size_t errlen);

// Releases everything. Safe on a zeroed struct.
void sw_wayland_disconnect(struct sw_wayland *w);

// Looks up a registry entry by interface name, or NULL.
const struct sw_global *sw_wayland_find(const struct sw_wayland *w,
                                        const char *interface);
