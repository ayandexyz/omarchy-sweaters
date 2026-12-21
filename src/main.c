// Omarchy Sweaters — entry point.
//
// Phase 0: prove the toolchain, the vendored layer-shell protocol and the
// Wayland connection. There is no renderer and no window tracking yet; this
// connects, reports what the compositor offers, and exits.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wayland.h"

#define SW_VERSION "0.0.1-phase0"

static void usage(FILE *out) {
  fprintf(out,
          "omarchy-sweaters %s\n"
          "\n"
          "usage: omarchy-sweaters [options]\n"
          "\n"
          "  -h, --help      show this help and exit\n"
          "  -V, --version   show the version and exit\n"
          "  --probe         connect, report compositor globals, exit\n"
          "\n"
          "Phase 0 has no renderer: --probe is the only working mode.\n",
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

int main(int argc, char **argv) {
  bool do_probe = false;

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
    fprintf(stderr, "omarchy-sweaters: unknown option '%s'\n\n", a);
    usage(stderr);
    return 2;
  }

  if (!do_probe) {
    fprintf(stderr, "omarchy-sweaters: nothing to do yet (phase 0).\n\n");
    usage(stderr);
    return 2;
  }

  return probe();
}
