// Omarchy Sweaters — entry point.
//
// Phase 4: with no options it dresses every window on screen. --track prints
// what the tracker sees; --probe reports what the compositor offers.

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "knit/apps.h"
#include "knit/chart.h"
#include "knit/knit.h"
#include "overlay/overlay.h"
#include "track/live.h"
#include "wayland.h"

#define SW_VERSION "0.0.4-phase4"

// The macOS app's default border width.
#define SW_DEFAULT_WIDTH 12.f

static void usage(FILE *out) {
  fprintf(out,
          "omarchy-sweaters %s\n"
          "\n"
          "usage: omarchy-sweaters [options]\n"
          "\n"
          "With no options, knits a sweater around every window until stopped.\n"
          "\n"
          "  -w, --width PX  band width in logical pixels (default %g)\n"
          "  -h, --help      show this help and exit\n"
          "  -V, --version   show the version and exit\n"
          "  --probe         connect, report compositor globals, exit\n"
          "  --track         follow Hyprland's windows and print every change\n",
          SW_VERSION, SW_DEFAULT_WIDTH);
}

// Prints the registry and the layer-shell version we bound. Useful for
// confirming that the vendored protocol matches the compositor.
static int probe(void) {
  struct sw_wayland w;
  char err[256] = {0};

  if (!sw_wayland_connect(&w, err, sizeof(err))) {
    fprintf(stderr, "omarchy-sweaters: %s\n", err);
    return 1;
  }

  printf("connected to a Wayland compositor\n");
  printf("globals (%d):\n", w.global_count);
  for (int i = 0; i < w.global_count; i++) {
    printf("  %-44s v%u\n", w.globals[i].interface, w.globals[i].version);
  }

  const struct sw_global *ls = sw_wayland_find(&w, "zwlr_layer_shell_v1");
  printf("\nwl_compositor: %s\n", w.compositor ? "bound" : "missing");
  printf("wl_shm:        %s\n", w.shm ? "bound" : "missing (buffers need another path)");
  printf("layer-shell:   %s", w.layer_shell ? "bound" : "missing");
  if (ls) printf(" (compositor offers v%u)", ls->version);
  printf("\n");
  printf("viewporter:    %s\n", w.viewporter ? "bound" : "missing");
  printf("fractional:    %s\n", w.fractional_scale ? "bound" : "missing (integer scale only)");
  printf("outputs:       %d\n", w.output_count);

  // Read the result before disconnecting: disconnect zeroes the struct.
  bool ok = w.layer_shell != NULL;
  sw_wayland_disconnect(&w);
  return ok ? 0 : 1;
}

// ---- --track ----------------------------------------------------------------

static volatile sig_atomic_t g_stop;

static void on_signal(int sig) {
  (void)sig;
  g_stop = 1;
}

static void print_window(char tag, const struct sw_window *w, unsigned what) {
  const struct app_rule *rule = knit_app_rule(w->app);
  printf("%c 0x%" PRIx64 " %-22s ws=%-3d mon=%d %dx%d+%d+%d%s%s%s sweater=%s",
         tag, w->address, w->app, w->workspace, w->monitor,
         w->rect.w, w->rect.h, w->rect.x, w->rect.y,
         w->shown ? " shown" : " hidden", w->focused ? " focused" : "",
         w->resizing ? " resizing" : "",
         rule ? (rule->chart[0] ? rule->chart : "plain") : "none");
  if (what) {
    printf("  [");
    const char *sep = "";
    static const char *const names[] = {"geometry", "shown", "focus", "app", "monitor", "stack"};
    for (int i = 0; i < 6; i++)
      if (what & (1u << i)) { printf("%s%s", sep, names[i]); sep = ","; }
    printf("]");
  }
  printf("\n");
  fflush(stdout);
}

static void track_added(void *ctx, const struct sw_window *w) {
  (void)ctx;
  print_window('+', w, 0);
}

static void track_removed(void *ctx, uint64_t address) {
  (void)ctx;
  printf("- 0x%" PRIx64 "\n", address);
  fflush(stdout);
}

static void track_changed(void *ctx, const struct sw_window *w, unsigned what) {
  (void)ctx;
  print_window('~', w, what);
}

static int run(float width) {
  struct sw_wayland w;
  char err[256] = {0};
  if (!sw_wayland_connect(&w, err, sizeof err)) {
    fprintf(stderr, "omarchy-sweaters: %s\n", err);
    return 1;
  }
  knit_apps_load();
  knit_charts_load(NULL);
  struct sigaction sa = { .sa_handler = on_signal };
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);

  struct sw_tracker t = {0};
  // The corner radius follows Hyprland's rounding; overlay.c reads it from
  // the tracker each frame, so a config reload reaches it.
  struct sw_scene_style style = { .band = width, .dim = g_knit_dim, .grey = g_knit_grey };
  struct sw_overlay *o = sw_overlay_create(&w, &t, style);
  if (!o) {
    fprintf(stderr, "omarchy-sweaters: cannot create the overlay (no wl_shm?)\n");
    sw_wayland_disconnect(&w);
    return 1;
  }
  sw_tracker_init(&t, sw_overlay_listener(o));
  struct sw_live_hooks hooks = sw_overlay_hooks(o);
  int status = sw_live_run(&t, &g_stop, &hooks);
  sw_overlay_destroy(o);
  sw_tracker_free(&t);
  knit_flush_cache();
  sw_wayland_disconnect(&w);
  return status;
}

static int track(void) {
  knit_apps_load();
  struct sigaction sa = { .sa_handler = on_signal };
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);

  struct sw_tracker t;
  sw_tracker_init(&t, (struct sw_tracker_listener){
      .added = track_added, .removed = track_removed, .changed = track_changed });
  int status = sw_live_run(&t, &g_stop, NULL);
  sw_tracker_free(&t);
  return status;
}

int main(int argc, char **argv) {
  bool do_probe = false, do_track = false;
  float width = SW_DEFAULT_WIDTH;

  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
      usage(stdout);
      return 0;
    }
    if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
      printf("%s\n", SW_VERSION);
      return 0;
    }
    if (strcmp(a, "--probe") == 0) {
      do_probe = true;
      continue;
    }
    if (strcmp(a, "--track") == 0) {
      do_track = true;
      continue;
    }
    if ((strcmp(a, "-w") == 0 || strcmp(a, "--width") == 0) && i + 1 < argc) {
      char *end;
      width = strtof(argv[++i], &end);
      // The renderer clamps below 2; the upper bound just keeps typos sane.
      if (*end || !(width >= 2.f && width <= 64.f)) {
        fprintf(stderr, "omarchy-sweaters: --width wants 2 to 64, got '%s'\n", argv[i]);
        return 2;
      }
      continue;
    }
    fprintf(stderr, "omarchy-sweaters: unknown option '%s'\n\n", a);
    usage(stderr);
    return 2;
  }

  if (do_probe) return probe();
  if (do_track) return track();
  return run(width);
}
