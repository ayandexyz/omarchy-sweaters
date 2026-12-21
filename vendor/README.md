# Vendored Wayland protocols

Generated client glue is built from these copies by `wayland-scanner`, not from
the system protocol directory, so the build does not depend on which protocol
packages happen to be installed.

## wlr-layer-shell-unstable-v1.xml

Source: <https://gitlab.freedesktop.org/wlroots/wlr-protocols/-/raw/master/unstable/wlr-layer-shell-unstable-v1.xml>
Protocol version 5. Copyright © 2017 Drew DeVault. MIT-style licence (the
copyright notice is retained in the file header).

`wlr-layer-shell` is not installed on every distro — it was absent on the
development machine — so it must be vendored.

## xdg-shell.xml

Source: the system copy at
`/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml`.
Copyright © 2008-2013 Kristian Høgsberg and others. MIT licence.

Vendored even though most distros ship it, because the generated layer-shell
code references `xdg_popup_interface`, which only exists in generated xdg-shell
code. Linking against the system copy would fail whenever that package is
missing.

## viewporter.xml and fractional-scale-v1.xml

Source: the system copies from wayland-protocols 1.50, under
`stable/viewporter/` and `staging/fractional-scale/`. Copyright © 2013–2016
Collabora, Ltd. and © 2022 Kenny Levinsen respectively. MIT licence.

Together they let the overlay render at the output's fractional scale (the
compositor says 1.25, the buffer is drawn at 1.25x, the viewport maps it back
to logical size) instead of at the next integer scale and letting the
compositor downsample it.

## Updating

Replace the XML, then `make clean && make`. Check the protocol version: the
daemon caps its bind request at the version the vendored file describes, so a
newer file needs the cap in `src/wayland.c` reviewed.
