// Wayland window class -> the app name the sweater rules are keyed by.
//
// The rules in apps.c (and a user's apps.conf) match macOS process names by
// case-insensitive prefix: "Google Chrome", "Code", "ghostty". Many Linux
// classes already match ("chromium", "firefox", "spotify"); this module
// translates the ones that do not, so the built-in collection still finds the
// right sweater:
//
//   - reverse-DNS app ids          com.microsoft.VSCode  -> Code
//   - distro spellings             google-chrome         -> Google Chrome
//   - Chromium --app web apps      chrome-web.whatsapp.com__-Default -> WhatsApp
//
// A web app with no known sweater keeps its host ("maps.google.com"), never
// the browser's name, so it is not dressed as Chrome. Anything unrecognised is
// passed through unchanged, so user rules keyed by the raw class still work.

#pragma once

#include <stddef.h>

// Writes the rule lookup name for `cls` into `out` and returns `out`.
// `cls` may be NULL or empty, giving "".
const char *sweater_app_name(const char *cls, char *out, size_t outlen);
