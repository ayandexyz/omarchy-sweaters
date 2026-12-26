# Omarchy Sweaters — build
#
# Builds the renderer core (build/libsweater-core.a) and the daemon. The daemon
# only probes Wayland so far; window tracking and overlay drawing arrive in
# later phases.
#
# Requirements: clang or gcc, make, pkg-config, wayland-scanner, and dev
# packages for wayland-client, cairo, libpng and json-c.

CC      ?= cc
PKG_CFG ?= pkg-config

BUILD := build
BIN   := $(BUILD)/omarchy-sweaters

# Vendored protocols. wlr-layer-shell is not shipped by every distro, so we
# generate the client glue from our own copy. xdg-shell is vendored too because
# the layer-shell glue references xdg_popup_interface, which only exists in
# generated code — relying on the system copy would make the build depend on
# whether that package happens to be installed.
# viewporter and fractional-scale let the overlay draw at the output's real
# pixel density (1.25 on the dev laptop) instead of a blurry integer scale.
PROTO_DIR   := vendor
PROTO_NAMES := wlr-layer-shell-unstable-v1 xdg-shell viewporter fractional-scale-v1
PROTO_SRC   := $(PROTO_NAMES:%=$(BUILD)/%-protocol.c)
PROTO_HDR   := $(PROTO_NAMES:%=$(BUILD)/%-client-protocol.h)

# wayland-scanner emits both files per protocol. A pattern rule with two
# targets is grouped, so make runs it once when both outputs are needed.
$(BUILD)/%-protocol.c $(BUILD)/%-client-protocol.h: $(PROTO_DIR)/%.xml
	@mkdir -p $(BUILD)
	wayland-scanner client-header $< $(BUILD)/$*-client-protocol.h
	wayland-scanner private-code $< $(BUILD)/$*-protocol.c

WAYLAND_CFLAGS := $(shell $(PKG_CFG) --cflags wayland-client)
WAYLAND_LIBS   := $(shell $(PKG_CFG) --libs wayland-client)
CAIRO_CFLAGS   := $(shell $(PKG_CFG) --cflags cairo)
CAIRO_LIBS     := $(shell $(PKG_CFG) --libs cairo)
PNG_CFLAGS     := $(shell $(PKG_CFG) --cflags libpng)
PNG_LIBS       := $(shell $(PKG_CFG) --libs libpng)
JSON_CFLAGS    := $(shell $(PKG_CFG) --cflags json-c)
JSON_LIBS      := $(shell $(PKG_CFG) --libs json-c)

# CFLAGS stays overridable (make CFLAGS=-O0), but the flags this build needs
# live in ALL_CFLAGS so a command-line override cannot drop the include paths.
# Use EXTRA_CFLAGS for additions, e.g. make EXTRA_CFLAGS=-Werror.
CFLAGS       ?= -O2 -g
EXTRA_CFLAGS ?=
ALL_CFLAGS   := $(CFLAGS) $(EXTRA_CFLAGS) -std=c99 -D_GNU_SOURCE -Wall -Wextra \
                -Isrc -I$(BUILD)
ALL_CFLAGS   += $(WAYLAND_CFLAGS) $(CAIRO_CFLAGS) $(PNG_CFLAGS) $(JSON_CFLAGS)
LDLIBS       += $(WAYLAND_LIBS) $(CAIRO_LIBS) $(PNG_LIBS) $(JSON_LIBS)

# The renderer core: platform-neutral, no compositor, no window system. It is
# built as a static archive so both the daemon and the phase 2 preview CLI can
# link it without recompiling, and so `nm` can prove it references no macOS
# symbols.
GFX_SRC  := src/gfx/sw_cg.c
KNIT_SRC := src/knit/knit.c src/knit/chart.c src/knit/apps.c
CORE_OBJ := $(GFX_SRC:src/%.c=$(BUILD)/%.o) $(KNIT_SRC:src/%.c=$(BUILD)/%.o)
CORE_LIB := $(BUILD)/libsweater-core.a

# Window tracking: Hyprland IPC and the tracker state machine. Kept out of the
# renderer archive, which stays free of compositor code.
TRACK_SRC  := src/hypr/ipc.c src/track/appid.c src/track/tracker.c src/track/live.c
TRACK_OBJ  := $(TRACK_SRC:src/%.c=$(BUILD)/%.o)

# The overlay: scene.c is pure drawing (tested offline), overlay.c the
# layer-shell surfaces that show it.
SCENE_SRC   := src/overlay/scene.c
OVERLAY_SRC := src/overlay/overlay.c $(SCENE_SRC)

# Settings file, live reload, and the commands that edit it.
CONFIG_SRC := src/config/settings.c src/config/watch.c src/config/theme.c

DAEMON_SRC := src/main.c src/wayland.c src/daemon.c src/cli.c $(OVERLAY_SRC) $(CONFIG_SRC)
DAEMON_OBJ := $(DAEMON_SRC:src/%.c=$(BUILD)/%.o) $(TRACK_OBJ)

# Offline preview and verification, ported from the macOS tests/render.c and
# tests/collection_test.c. No compositor needed: they render to PNG and check
# pixels. The collection test runs under sanitizers, as it does upstream.
PREVIEW     := $(BUILD)/sweater-preview
COLL_TEST   := $(BUILD)/collection-test
TRACK_TEST  := $(BUILD)/tracker-test
SCENE_TEST  := $(BUILD)/scene-test
CONFIG_TEST := $(BUILD)/config-test
TEST_CFLAGS := $(ALL_CFLAGS) -Itests
SAN_FLAGS   := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined
OUTPUTS     := outputs

.PHONY: all clean check-deps core preview hero catalogue bench test install uninstall icons menu apps cursor widget-repo
.DEFAULT_GOAL := all

all: $(BIN) $(PREVIEW)

core: $(CORE_LIB)

$(PREVIEW): tests/render.c tests/catalogue.h $(CORE_LIB)
	$(CC) $(TEST_CFLAGS) -o $@ tests/render.c $(CORE_LIB) $(LDFLAGS) $(CAIRO_LIBS) $(PNG_LIBS) -lm -lpthread

# Built from sources rather than the archive so the sanitizers cover the core.
$(COLL_TEST): tests/collection_test.c tests/catalogue.h $(GFX_SRC) $(KNIT_SRC)
	$(CC) $(TEST_CFLAGS) $(SAN_FLAGS) -o $@ tests/collection_test.c $(GFX_SRC) $(KNIT_SRC) \
		$(LDFLAGS) $(CAIRO_LIBS) $(PNG_LIBS) -lm -lpthread

# Drives the tracker from tests/fixtures and the IPC client against a fake
# Hyprland socket. No compositor involved.
$(TRACK_TEST): tests/tracker_test.c tests/fixtures/clients.json tests/fixtures/monitors.json \
               $(TRACK_SRC) $(GFX_SRC) $(KNIT_SRC) $(wildcard src/hypr/*.h src/track/*.h)
	$(CC) $(TEST_CFLAGS) $(SAN_FLAGS) -o $@ tests/tracker_test.c $(TRACK_SRC) $(GFX_SRC) $(KNIT_SRC) \
		$(LDFLAGS) $(JSON_LIBS) $(CAIRO_LIBS) $(PNG_LIBS) -lm -lpthread

$(SCENE_TEST): tests/scene_test.c $(SCENE_SRC) src/overlay/scene.h $(GFX_SRC) $(KNIT_SRC)
	$(CC) $(TEST_CFLAGS) $(SAN_FLAGS) -o $@ tests/scene_test.c $(SCENE_SRC) $(GFX_SRC) $(KNIT_SRC) \
		$(LDFLAGS) $(CAIRO_LIBS) $(PNG_LIBS) -lm -lpthread

# The control commands need the daemon's lock check and Hyprland's IPC
# client, but never connect: tests name classes explicitly.
$(CONFIG_TEST): tests/config_test.c $(CONFIG_SRC) src/cli.c src/daemon.c $(wildcard src/config/*.h) \
                src/cli.h src/daemon.h $(DAEMON_OBJ) $(CORE_LIB) $(PROTO_SRC)
	$(CC) $(TEST_CFLAGS) $(SAN_FLAGS) -o $@ tests/config_test.c $(CONFIG_SRC) src/cli.c src/daemon.c \
		src/wayland.c $(OVERLAY_SRC) $(TRACK_SRC) $(GFX_SRC) $(KNIT_SRC) $(PROTO_SRC) \
		$(LDFLAGS) $(LDLIBS) -lpthread

test: $(PREVIEW) $(COLL_TEST) $(TRACK_TEST) $(SCENE_TEST) $(CONFIG_TEST)
	$(COLL_TEST)
	$(PREVIEW)
	$(TRACK_TEST)
	$(SCENE_TEST)
	$(CONFIG_TEST)
	tests/install_test.sh
	python3 -I scripts/knit-icons.py --self-test
	python3 -I scripts/knit-cursors.py --self-test

# For the current user, no sudo: ~/.local/bin, a systemd user unit, and the
# bar widget. See the scripts for exactly what goes where.
install:
	scripts/install.sh

# Opt-in: knit Omarchy's app icons into a set of your own and switch to it.
icons:
	scripts/install-icons.sh

# Opt-in: knit the Omarchy menu's card (Super + Space).
menu:
	scripts/install-menu.sh menu

# Opt-in: knit the app grid's card (Super + Alt + Space).
apps:
	scripts/install-menu.sh apps

# Opt-in: knit the mouse pointer.
cursor:
	scripts/install-cursor.sh

uninstall:
	scripts/uninstall.sh

# The bar widget is listed in the Omarchy plugin marketplace from its own
# repository, which needs the plugin at its root. plugin/ stays the source;
# this copies it there, leaving that repository's README, LICENSE and .git.
WIDGET_REPO ?= ../omarchy-sweaters-widget
widget-repo:
	@test -d $(WIDGET_REPO) || { echo "no $(WIDGET_REPO); set WIDGET_REPO"; exit 1; }
	rm -rf $(WIDGET_REPO)/i18n
	cp -r plugin/. $(WIDGET_REPO)/

# One sheet of ten sweaters, as `make preview` does upstream.
preview: $(PREVIEW)
	@mkdir -p $(OUTPUTS)
	$(PREVIEW) $(OUTPUTS)/collection-preview.png

# The README and marketplace hero: overlapping windows, Slack in front.
hero: $(PREVIEW)
	$(PREVIEW) --hero docs/hero.png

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
	@for p in wayland-client cairo libpng json-c; do \
		$(PKG_CFG) --exists $$p && echo "ok       $$p" || { echo "MISSING  $$p"; exit 1; }; \
	done
	@command -v wayland-scanner >/dev/null && echo "ok       wayland-scanner" \
		|| { echo "MISSING  wayland-scanner"; exit 1; }
