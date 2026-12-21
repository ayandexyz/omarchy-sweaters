# Omarchy Sweaters — build
#
# Builds the renderer core (build/libsweater-core.a) and the daemon. The daemon
# only probes Wayland so far; window tracking and overlay drawing arrive in
# later phases.
#
# Requirements: clang or gcc, make, pkg-config, wayland-scanner, and dev
# packages for wayland-client, cairo and libpng.

CC      ?= cc
PKG_CFG ?= pkg-config

BUILD := build
BIN   := $(BUILD)/omarchy-sweaters

# Vendored protocols. wlr-layer-shell is not shipped by every distro, so we
# generate the client glue from our own copy. xdg-shell is vendored too because
# the layer-shell glue references xdg_popup_interface, which only exists in
# generated code — relying on the system copy would make the build depend on
# whether that package happens to be installed.
PROTO_DIR  := vendor
PROTO_XML  := $(PROTO_DIR)/wlr-layer-shell-unstable-v1.xml $(PROTO_DIR)/xdg-shell.xml
PROTO_SRC  := $(BUILD)/wlr-layer-shell-unstable-v1-protocol.c $(BUILD)/xdg-shell-protocol.c
PROTO_HDR  := $(BUILD)/wlr-layer-shell-unstable-v1-client-protocol.h \
              $(BUILD)/xdg-shell-client-protocol.h

# wayland-scanner emits both files per protocol; grouped targets keep make from
# running it twice when both outputs are needed.
$(BUILD)/wlr-layer-shell-unstable-v1-protocol.c \
$(BUILD)/wlr-layer-shell-unstable-v1-client-protocol.h &: $(PROTO_DIR)/wlr-layer-shell-unstable-v1.xml
	@mkdir -p $(BUILD)
	wayland-scanner client-header $< $(BUILD)/wlr-layer-shell-unstable-v1-client-protocol.h
	wayland-scanner private-code $< $(BUILD)/wlr-layer-shell-unstable-v1-protocol.c

$(BUILD)/xdg-shell-protocol.c $(BUILD)/xdg-shell-client-protocol.h &: $(PROTO_DIR)/xdg-shell.xml
	@mkdir -p $(BUILD)
	wayland-scanner client-header $< $(BUILD)/xdg-shell-client-protocol.h
	wayland-scanner private-code $< $(BUILD)/xdg-shell-protocol.c

WAYLAND_CFLAGS := $(shell $(PKG_CFG) --cflags wayland-client)
WAYLAND_LIBS   := $(shell $(PKG_CFG) --libs wayland-client)
CAIRO_CFLAGS   := $(shell $(PKG_CFG) --cflags cairo)
CAIRO_LIBS     := $(shell $(PKG_CFG) --libs cairo)
PNG_CFLAGS     := $(shell $(PKG_CFG) --cflags libpng)
PNG_LIBS       := $(shell $(PKG_CFG) --libs libpng)

# CFLAGS stays overridable (make CFLAGS=-O0), but the flags this build needs
# live in ALL_CFLAGS so a command-line override cannot drop the include paths.
# Use EXTRA_CFLAGS for additions, e.g. make EXTRA_CFLAGS=-Werror.
CFLAGS       ?= -O2 -g
EXTRA_CFLAGS ?=
ALL_CFLAGS   := $(CFLAGS) $(EXTRA_CFLAGS) -std=c99 -D_GNU_SOURCE -Wall -Wextra \
                -Isrc -I$(BUILD)
ALL_CFLAGS   += $(WAYLAND_CFLAGS) $(CAIRO_CFLAGS) $(PNG_CFLAGS)
LDLIBS       += $(WAYLAND_LIBS) $(CAIRO_LIBS) $(PNG_LIBS)

# The renderer core: platform-neutral, no compositor, no window system. It is
# built as a static archive so both the daemon and the phase 2 preview CLI can
# link it without recompiling, and so `nm` can prove it references no macOS
# symbols.
GFX_SRC  := src/gfx/sw_cg.c
KNIT_SRC := src/knit/knit.c src/knit/chart.c src/knit/apps.c
CORE_OBJ := $(GFX_SRC:src/%.c=$(BUILD)/%.o) $(KNIT_SRC:src/%.c=$(BUILD)/%.o)
CORE_LIB := $(BUILD)/libsweater-core.a

DAEMON_SRC := src/main.c src/wayland.c
DAEMON_OBJ := $(DAEMON_SRC:src/%.c=$(BUILD)/%.o)

# Offline preview and verification, ported from the macOS tests/render.c and
# tests/collection_test.c. No compositor needed: they render to PNG and check
# pixels. The collection test runs under sanitizers, as it does upstream.
PREVIEW     := $(BUILD)/sweater-preview
COLL_TEST   := $(BUILD)/collection-test
TEST_CFLAGS := $(ALL_CFLAGS) -Itests
SAN_FLAGS   := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined
OUTPUTS     := outputs

.PHONY: all clean check-deps core preview catalogue bench test
.DEFAULT_GOAL := all

all: $(BIN) $(PREVIEW)

core: $(CORE_LIB)

$(PREVIEW): tests/render.c tests/catalogue.h $(CORE_LIB)
	$(CC) $(TEST_CFLAGS) -o $@ tests/render.c $(CORE_LIB) $(LDFLAGS) $(CAIRO_LIBS) $(PNG_LIBS) -lm -lpthread

# Built from sources rather than the archive so the sanitizers cover the core.
$(COLL_TEST): tests/collection_test.c tests/catalogue.h $(GFX_SRC) $(KNIT_SRC)
	$(CC) $(TEST_CFLAGS) $(SAN_FLAGS) -o $@ tests/collection_test.c $(GFX_SRC) $(KNIT_SRC) \
		$(LDFLAGS) $(CAIRO_LIBS) $(PNG_LIBS) -lm -lpthread

test: $(PREVIEW) $(COLL_TEST)
	$(COLL_TEST)
	$(PREVIEW)

# One sheet of ten sweaters, as `make preview` does upstream.
preview: $(PREVIEW)
	@mkdir -p $(OUTPUTS)
	$(PREVIEW) $(OUTPUTS)/collection-preview.png

# The full catalogue, named exactly like the macOS docs/collection/*.png, so
# scripts/compare-collection.py can diff the two directories file by file.
catalogue: $(PREVIEW)
	@mkdir -p $(OUTPUTS)/collection
	$(PREVIEW) --catalogue $(OUTPUTS)/collection
	$(PREVIEW) --classics $(OUTPUTS)/collection
	$(PREVIEW) --individual $(OUTPUTS)/collection
	$(PREVIEW) --styles $(OUTPUTS)/collection/styles-comparison.png

bench: $(PREVIEW)
	$(PREVIEW) --bench

$(CORE_LIB): $(CORE_OBJ)
	@mkdir -p $(BUILD)
	$(AR) rcs $@ $^

$(BIN): $(DAEMON_OBJ) $(CORE_LIB) $(PROTO_SRC)
	$(CC) $(ALL_CFLAGS) -o $@ $(DAEMON_OBJ) $(PROTO_SRC) $(CORE_LIB) $(LDFLAGS) $(LDLIBS)

$(BUILD)/%.o: src/%.c $(PROTO_HDR)
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) -MMD -MP -c $< -o $@

# Header dependencies, so editing sw_cg.h or knit.h rebuilds what includes it.
-include $(CORE_OBJ:.o=.d) $(DAEMON_OBJ:.o=.d)

clean:
	rm -rf $(BUILD)

check-deps:
	@for p in wayland-client cairo libpng; do \
		$(PKG_CFG) --exists $$p && echo "ok       $$p" || { echo "MISSING  $$p"; exit 1; }; \
	done
	@command -v wayland-scanner >/dev/null && echo "ok       wayland-scanner" \
		|| { echo "MISSING  wayland-scanner"; exit 1; }
