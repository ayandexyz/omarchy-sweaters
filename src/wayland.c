#include "wayland.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wayland-client.h>

#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

// Outputs are bound for their name; geometry, mode and scale come from
// Hyprland's monitor list and the overlay's own fractional-scale object.
static void output_name(void *data, struct wl_output *output, const char *name) {
  struct sw_wayland *w = data;
  for (int i = 0; i < w->output_count; i++)
    if (w->outputs[i].output == output)
      snprintf(w->outputs[i].name, sizeof w->outputs[i].name, "%s", name);
}
static void output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw,
                            int32_t ph, int32_t sub, const char *make, const char *model,
                            int32_t transform) {
  (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make;
  (void)model; (void)transform;
}
static void output_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w,
                        int32_t h, int32_t refresh) {
  (void)d; (void)o; (void)flags; (void)w; (void)h; (void)refresh;
}
static void output_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void output_scale(void *d, struct wl_output *o, int32_t f) { (void)d; (void)o; (void)f; }
static void output_description(void *d, struct wl_output *o, const char *desc) {
  (void)d; (void)o; (void)desc;
}

static const struct wl_output_listener output_listener = {
  .geometry = output_geometry,
  .mode = output_mode,
  .done = output_done,
  .scale = output_scale,
  .name = output_name,
  .description = output_description,
};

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
  } else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
    w->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
  } else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
    w->fractional_scale = wl_registry_bind(registry, name,
                                           &wp_fractional_scale_manager_v1_interface, 1);
  } else if (strcmp(interface, wl_output_interface.name) == 0) {
    // v4 adds the output's name ("eDP-1"), which is how a wl_output is
    // matched to a Hyprland monitor.
    if (version < 4) {
      fprintf(stderr, "omarchy-sweaters: wl_output v%u lacks names, ignoring it\n", version);
      return;
    }
    if (w->output_count >= SW_MAX_OUTPUTS) {
      fprintf(stderr, "omarchy-sweaters: too many outputs, ignoring one\n");
      return;
    }
    struct wl_output *output = wl_registry_bind(registry, name, &wl_output_interface, 4);
    wl_output_add_listener(output, &output_listener, w);
    w->outputs[w->output_count++] = (struct sw_wayland_output){ output, name, "" };
    if (w->hooks.output_added) w->hooks.output_added(w->hooks.ctx, output, name);
  }
}

static void registry_global_remove(void *data, struct wl_registry *registry,
                                   uint32_t name) {
  (void)registry;
  struct sw_wayland *w = data;
  // Only outputs come and go in practice (monitor unplugged).
  for (int i = 0; i < w->output_count; i++) {
    if (w->outputs[i].global != name) continue;
    if (w->hooks.output_removed) w->hooks.output_removed(w->hooks.ctx, name);
    wl_output_release(w->outputs[i].output);
    w->outputs[i] = w->outputs[--w->output_count];
    return;
  }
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

  for (int i = 0; i < w->output_count; i++) wl_output_release(w->outputs[i].output);
  if (w->fractional_scale) wp_fractional_scale_manager_v1_destroy(w->fractional_scale);
  if (w->viewporter) wp_viewporter_destroy(w->viewporter);
  if (w->layer_shell) zwlr_layer_shell_v1_destroy(w->layer_shell);
  if (w->shm) wl_shm_destroy(w->shm);
  if (w->compositor) wl_compositor_destroy(w->compositor);
  if (w->registry) wl_registry_destroy(w->registry);
  if (w->display) wl_display_disconnect(w->display);

  memset(w, 0, sizeof(*w));
}

const char *sw_wayland_output_name(const struct sw_wayland *w, uint32_t global) {
  for (int i = 0; i < w->output_count; i++)
    if (w->outputs[i].global == global) return w->outputs[i].name;
  return "";
}

const struct sw_global *sw_wayland_find(const struct sw_wayland *w,
                                        const char *interface) {
  for (int i = 0; i < w->global_count; i++) {
    if (strcmp(w->globals[i].interface, interface) == 0) return &w->globals[i];
  }
  return NULL;
}
