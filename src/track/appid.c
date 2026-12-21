#include "track/appid.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// Classes whose Linux spelling does not prefix-match the macOS rule. Only the
// same app on both platforms is listed: a sweater is the app's identity, so a
// Linux terminal does not inherit Apple Terminal's.
static const struct { const char *cls, *app; } k_classes[] = {
  { "com.microsoft.VSCode",  "Code" },
  { "code-oss",              "Code" },
  { "VSCodium",              "Code" },
  { "google-chrome",         "Google Chrome" },
  { "com.mitchellh.ghostty", "ghostty" },
  { "org.telegram.desktop",  "Telegram" },
  { "TelegramDesktop",       "Telegram" },
  { "teams-for-linux",       "Microsoft Teams" },
  { "com.anthropic.Claude",  "Claude" },
  { "com.openai.chatgpt",    "ChatGPT" },
  { "com.discordapp.Discord", "Discord" },
  { "com.spotify.Client",    "Spotify" },
  { "com.slack.Slack",       "Slack" },
  { "us.zoom.Zoom",          "zoom.us" },
  { "org.mozilla.firefox",   "Firefox" },
};

// Web app hosts with a sweater. Matched on the whole host or any subdomain of
// it, so "www.notion.so" and "notion.so" both resolve.
static const struct { const char *host, *app; } k_hosts[] = {
  { "web.whatsapp.com",     "WhatsApp" },
  { "chatgpt.com",          "ChatGPT" },
  { "claude.ai",            "Claude" },
  { "discord.com",          "Discord" },
  { "open.spotify.com",     "Spotify" },
  { "notion.so",            "Notion" },
  { "figma.com",            "Figma" },
  { "app.slack.com",        "Slack" },
  { "app.zoom.us",          "zoom.us" },
  { "web.telegram.org",     "Telegram" },
  { "teams.microsoft.com",  "Microsoft Teams" },
  { "teams.live.com",       "Microsoft Teams" },
  { "outlook.office.com",   "Microsoft Outlook" },
  { "outlook.live.com",     "Microsoft Outlook" },
  { "grok.com",             "Grok Bot" },
};

// Chromium-family --app windows: "<browser>-<host>__<path>-<profile>".
static const char *const k_web_prefixes[] = { "chrome-", "brave-", "msedge-" };

static const char *copy(char *out, size_t outlen, const char *s, size_t n) {
  if (!outlen) return out;
  if (n >= outlen) n = outlen - 1;
  memcpy(out, s, n);
  out[n] = '\0';
  return out;
}

static bool host_matches(const char *host, size_t len, const char *want) {
  size_t wl = strlen(want);
  if (len == wl) return strncasecmp(host, want, wl) == 0;
  // a subdomain: "www.notion.so" ends with ".notion.so"
  return len > wl && host[len - wl - 1] == '.'
         && strncasecmp(host + len - wl, want, wl) == 0;
}

static bool web_app(const char *cls, char *out, size_t outlen) {
  for (size_t p = 0; p < sizeof k_web_prefixes / sizeof *k_web_prefixes; p++) {
    size_t pl = strlen(k_web_prefixes[p]);
    if (strncmp(cls, k_web_prefixes[p], pl) != 0) continue;
    const char *host = cls + pl;
    const char *end = strstr(host, "__");
    if (!end || end == host) return false;
    size_t len = (size_t)(end - host);
    for (size_t i = 0; i < sizeof k_hosts / sizeof *k_hosts; i++)
      if (host_matches(host, len, k_hosts[i].host)) {
        copy(out, outlen, k_hosts[i].app, strlen(k_hosts[i].app));
        return true;
      }
    copy(out, outlen, host, len);
    return true;
  }
  return false;
}

const char *sweater_app_name(const char *cls, char *out, size_t outlen) {
  if (!cls) cls = "";
  for (size_t i = 0; i < sizeof k_classes / sizeof *k_classes; i++)
    if (strcasecmp(cls, k_classes[i].cls) == 0)
      return copy(out, outlen, k_classes[i].app, strlen(k_classes[i].app));
  if (web_app(cls, out, outlen)) return out;
  return copy(out, outlen, cls, strlen(cls));
}
