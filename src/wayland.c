#include "wayland.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wayland-client.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface,
                            uint32_t version) {
  struct sw_wayland *w = data;

  if (w->global_count < SW_MAX_GLOBALS) {
    struct sw_global *g = &w->globals[w->global_count++];
    g->name = name;
    g->version = version;
    snprintf(g->interface, sizeof(g->interface), "%s", interface);
  } else {
    fprintf(stderr, "omarchy-sweaters: registry full, ignoring %s\n", interface);
  }

  if (strcmp(interface, wl_compositor_interface.name) == 0) {
    w->compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
                                     version < 4 ? version : 4);
  } else if (strcmp(interface, wl_shm_interface.name) == 0) {
    w->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
  } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
    // Bind the version the compositor advertises, capped at what the vendored
    // XML describes. Requesting more than the compositor supports is a fatal
    // protocol error.
    w->layer_shell = wl_registry_bind(registry, name,
                                      &zwlr_layer_shell_v1_interface,
                                      version < 5 ? version : 5);
  }
}

static void registry_global_remove(void *data, struct wl_registry *registry,
                                   uint32_t name) {
  (void)data;
  (void)registry;
  (void)name;
  // Phase 4 owns per-global teardown; for now nothing is bound that must be
  // dropped when the compositor removes a global.
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void set_err(char *err, size_t errlen, const char *msg) {
  if (err && errlen > 0) {
    snprintf(err, errlen, "%s", msg);
  }
}

bool sw_wayland_connect(struct sw_wayland *w, char *err, size_t errlen) {
  memset(w, 0, sizeof(*w));

  w->display = wl_display_connect(NULL);
  if (!w->display) {
    set_err(err, errlen, "cannot connect to a Wayland compositor "
                        "(is WAYLAND_DISPLAY set?)");
    return false;
  }

  w->registry = wl_display_get_registry(w->display);
  if (!w->registry) {
    set_err(err, errlen, "wl_display_get_registry failed");
    sw_wayland_disconnect(w);
    return false;
  }

  wl_registry_add_listener(w->registry, &registry_listener, w);

  // Two round trips: the first delivers the globals, the second delivers
  // anything bound during the first.
  if (wl_display_roundtrip(w->display) < 0) {
    set_err(err, errlen, "round trip to the compositor failed");
    sw_wayland_disconnect(w);
    return false;
  }
  if (wl_display_roundtrip(w->display) < 0) {
    set_err(err, errlen, "second round trip to the compositor failed");
    sw_wayland_disconnect(w);
    return false;
  }

  if (!w->compositor) {
    set_err(err, errlen, "compositor does not advertise wl_compositor");
    sw_wayland_disconnect(w);
    return false;
  }
  if (!w->layer_shell) {
    set_err(err, errlen, "compositor does not support wlr-layer-shell "
                        "(zwlr_layer_shell_v1); overlay drawing is impossible");
    sw_wayland_disconnect(w);
    return false;
  }

  return true;
}

void sw_wayland_disconnect(struct sw_wayland *w) {
  if (!w) return;

  if (w->layer_shell) zwlr_layer_shell_v1_destroy(w->layer_shell);
  if (w->shm) wl_shm_destroy(w->shm);
  if (w->compositor) wl_compositor_destroy(w->compositor);
  if (w->registry) wl_registry_destroy(w->registry);
  if (w->display) wl_display_disconnect(w->display);

  memset(w, 0, sizeof(*w));
}

const struct sw_global *sw_wayland_find(const struct sw_wayland *w,
                                        const char *interface) {
  for (int i = 0; i < w->global_count; i++) {
    if (strcmp(w->globals[i].interface, interface) == 0) return &w->globals[i];
  }
  return NULL;
}
