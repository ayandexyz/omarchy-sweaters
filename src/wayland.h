// Wayland connection and global registry for Omarchy Sweaters.
//
// Connects to the compositor, enumerates the registry, and binds the globals
// the overlay needs: compositor, shm, layer-shell, the scaling helpers, and
// every output. Surfaces are the overlay's business (overlay/overlay.c).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wl_display;
struct wl_registry;
struct wl_compositor;
struct wl_shm;
struct zwlr_layer_shell_v1;
struct wl_output;
struct wp_viewporter;
struct wp_fractional_scale_manager_v1;

#define SW_MAX_GLOBALS 96
#define SW_INTERFACE_LEN 64
#define SW_MAX_OUTPUTS 16

struct sw_global {
  uint32_t name;
  char interface[SW_INTERFACE_LEN];
  uint32_t version;
};

struct sw_wayland_output {
  struct wl_output *output;
  uint32_t global;        // registry name, to match global_remove
  // wl_output's name ("eDP-1"), which matches Hyprland's monitor name. The
  // listener lives here because the event arrives during the bind round
  // trip, before any later listener could see it. Empty until it arrives.
  char name[32];
};

// Told about outputs that appear or disappear after connecting (hotplug).
// Outputs present at connect time are in `outputs` and are not reported.
struct sw_wayland_hooks {
  void *ctx;
  void (*output_added)(void *ctx, struct wl_output *output, uint32_t global);
  void (*output_removed)(void *ctx, uint32_t global);
};

struct sw_wayland {
  struct wl_display *display;
  struct wl_registry *registry;
  struct wl_compositor *compositor;
  struct wl_shm *shm;
  struct zwlr_layer_shell_v1 *layer_shell;
  // Optional: without them the overlay draws at scale 1 and lets the
  // compositor scale it.
  struct wp_viewporter *viewporter;
  struct wp_fractional_scale_manager_v1 *fractional_scale;

  struct sw_wayland_output outputs[SW_MAX_OUTPUTS];
  int output_count;
  struct sw_wayland_hooks hooks;   // set after connecting

  struct sw_global globals[SW_MAX_GLOBALS];
  int global_count;
};

// Connects and binds the required globals. Returns false and fills `err` on
// failure; `err` is always NUL-terminated when `errlen` > 0.
bool sw_wayland_connect(struct sw_wayland *w, char *err, size_t errlen);

// Releases everything. Safe on a zeroed struct.
void sw_wayland_disconnect(struct sw_wayland *w);

// The name of the output bound as `global`, or "" if unknown.
const char *sw_wayland_output_name(const struct sw_wayland *w, uint32_t global);

// Looks up a registry entry by interface name, or NULL.
const struct sw_global *sw_wayland_find(const struct sw_wayland *w,
                                        const char *interface);
