// Omarchy Sweaters — entry point.
//
// Phase 3: window tracking works (--track); sweaters are not drawn on screen
// until phase 4. --probe still reports what the compositor offers.

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "knit/apps.h"
#include "track/live.h"
#include "wayland.h"

#define SW_VERSION "0.0.3-phase3"

static void usage(FILE *out) {
  fprintf(out,
          "omarchy-sweaters %s\n"
          "\n"
          "usage: omarchy-sweaters [options]\n"
          "\n"
          "  -h, --help      show this help and exit\n"
          "  -V, --version   show the version and exit\n"
          "  --probe         connect, report compositor globals, exit\n"
          "  --track         follow Hyprland's windows and print every change\n"
          "\n"
          "Sweaters are not drawn on screen yet (phase 4).\n",
          SW_VERSION);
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
    static const char *const names[] = {"geometry", "shown", "focus", "app", "monitor"};
    for (int i = 0; i < 5; i++)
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

static int track(void) {
  knit_apps_load();
  struct sigaction sa = { .sa_handler = on_signal };
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);

  struct sw_tracker t;
  sw_tracker_init(&t, (struct sw_tracker_listener){
      .added = track_added, .removed = track_removed, .changed = track_changed });
  int status = sw_live_run(&t, &g_stop);
  sw_tracker_free(&t);
  return status;
}

int main(int argc, char **argv) {
  bool do_probe = false, do_track = false;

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
    fprintf(stderr, "omarchy-sweaters: unknown option '%s'\n\n", a);
    usage(stderr);
    return 2;
  }

  if (do_probe) return probe();
  if (do_track) return track();
  fprintf(stderr, "omarchy-sweaters: nothing to do yet; try --track.\n\n");
  usage(stderr);
  return 2;
}
