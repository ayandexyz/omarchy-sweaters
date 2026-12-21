# Omarchy Sweaters — build
#
# Phase 0: scaffold. Only the hello-world daemon is built; the renderer,
# window tracking and overlay drawing arrive in later phases.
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
ALL_CFLAGS   := $(CFLAGS) $(EXTRA_CFLAGS) -std=c99 -Wall -Wextra -Isrc -I$(BUILD)
ALL_CFLAGS   += $(WAYLAND_CFLAGS) $(CAIRO_CFLAGS) $(PNG_CFLAGS)
LDLIBS       += $(WAYLAND_LIBS) $(CAIRO_LIBS) $(PNG_LIBS)

DAEMON_SRC := src/main.c src/wayland.c
DAEMON_OBJ := $(DAEMON_SRC:src/%.c=$(BUILD)/%.o)

.PHONY: all clean check-deps
.DEFAULT_GOAL := all

all: $(BIN)

$(BIN): $(DAEMON_OBJ) $(PROTO_SRC)
	$(CC) $(ALL_CFLAGS) -o $@ $(DAEMON_OBJ) $(PROTO_SRC) $(LDFLAGS) $(LDLIBS)

$(BUILD)/%.o: src/%.c $(PROTO_HDR)
	@mkdir -p $(BUILD)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD)

check-deps:
	@for p in wayland-client cairo libpng; do \
		$(PKG_CFG) --exists $$p && echo "ok       $$p" || { echo "MISSING  $$p"; exit 1; }; \
	done
	@command -v wayland-scanner >/dev/null && echo "ok       wayland-scanner" \
		|| { echo "MISSING  wayland-scanner"; exit 1; }
