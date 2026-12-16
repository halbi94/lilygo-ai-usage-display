#include "ui.h"

#include <stdio.h>

#include "config.h"

// Text uses the "free fonts" that ship with TFT_eSPI. They only cover plain
// ASCII, so keep on-screen strings to ASCII.
#define FONT_TITLE  (&FreeSansBold12pt7b)
#define FONT_SMALL  (&FreeSans9pt7b)
#define FONT_TAG    (&FreeSansBold9pt7b)
#define FONT_PCT    (&FreeSansBold18pt7b)
#define FONT_PCT_XL (&FreeSansBold24pt7b)

static const int UI_MARGIN = 12;

static uint16_t c565(uint32_t rgb) {
  return (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F));
}

static const char* providerName(ProviderId id) {
  return id == P_CLAUDE ? "Claude" : "OpenAI";
}

static const char* providerApp(ProviderId id) {
  return id == P_CLAUDE ? "Claude Code" : "Codex";
}

static void text(TFT_eSprite& s, const GFXfont* font, uint8_t datum, uint32_t color,
                 const char* str, int x, int baselineY) {
  s.setFreeFont(font);
  s.setTextDatum(datum);
  s.setTextColor(c565(color));
  s.drawString(str, x, baselineY);
}

static void formatCountdown(long secs, char* out, size_t n) {
  if (secs < 0) {
    out[0] = 0;
  } else if (secs >= 86400) {
    snprintf(out, n, "resets in %ldd %ldh", secs / 86400, (secs % 86400) / 3600);
  } else if (secs >= 3600) {
    snprintf(out, n, "resets in %ldh %02ldm", secs / 3600, (secs % 3600) / 60);
  } else if (secs >= 60) {
    snprintf(out, n, "resets in %ldm", secs / 60);
  } else {
    snprintf(out, n, "resets in <1m");
  }
}

static void formatAge(long secs, char* out, size_t n) {
  if (secs >= 86400) snprintf(out, n, "updated %ldd ago", secs / 86400);
  else if (secs >= 3600) snprintf(out, n, "updated %ldh %ldm ago", secs / 3600, (secs % 3600) / 60);
  else snprintf(out, n, "updated %ldm ago", secs / 60);
}

static uint32_t levelColor(const Theme& t, int pct) {
  if (pct >= 90) return t.crit;
  if (pct >= 70) return t.warn;
  return t.accent;
}

// ------------------------------------------------------------------ header

static void drawBattery(TFT_eSprite& s, const Theme& t, int x, int y, int pct, bool charging) {
  // 22x12 body with a small terminal on the right.
  s.drawRoundRect(x, y, 22, 12, 3, c565(t.dim));
  s.fillRect(x + 22, y + 3, 2, 6, c565(t.dim));
  if (charging) {
    // A lightning bolt: two wedges that overlap in the middle.
    uint16_t c = c565(t.accent);
    s.fillTriangle(x + 13, y + 1, x + 7, y + 7, x + 12, y + 7, c);
    s.fillTriangle(x + 10, y + 5, x + 15, y + 5, x + 9, y + 11, c);
    return;
  }
  int w = (18 * pct + 50) / 100;
  if (w < 2) w = 2;
  uint32_t fill = pct <= 15 ? t.crit : t.dim;
  s.fillRect(x + 2, y + 2, w, 8, c565(fill));
}

static void drawHeader(TFT_eSprite& s, const Theme& t, const UiState& u, bool demo) {
  text(s, FONT_TITLE, L_BASELINE, t.text, providerName(u.page), UI_MARGIN, 27);

  int x = SCREEN_W - UI_MARGIN;  // lay things out from the right edge
  if (u.charging) {
    // On USB power the battery pin reads the USB supply, so there is no
    // percentage to show; the bolt says it is charging.
    x -= 24;
    drawBattery(s, t, x, 11, 0, true);
    x -= 10;
  } else if (u.batteryPct >= 0) {
    x -= 24;
    drawBattery(s, t, x, 11, u.batteryPct, false);
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", u.batteryPct);
    x -= 5;
    text(s, FONT_SMALL, R_BASELINE, u.batteryPct <= 15 ? t.crit : t.dim, pct, x, 22);
    s.setFreeFont(FONT_SMALL);
    x -= s.textWidth(pct) + 10;
  }
  if (demo) {
    const int w = 56, h = 20;
    x -= w;
    s.fillSmoothRoundRect(x, 7, w, h, 10, c565(t.track), c565(t.bg));
    text(s, FONT_TAG, C_BASELINE, t.accent, "DEMO", x + w / 2, 22);
  } else {
    // Link dot: filled when the computer is connected, hollow when it is not.
    x -= 10;
    if (u.bleConnected) {
      s.fillSmoothCircle(x + 5, 17, 4, c565(t.accent), c565(t.bg));
    } else {
      s.drawCircle(x + 5, 17, 4, c565(t.dim));
    }
  }
}

// ------------------------------------------------------------------ footer

static void drawFooter(TFT_eSprite& s, const Theme& t, const UiState& u, const char* msg) {
  if (u.toast) msg = u.toast;
  if (msg && msg[0]) text(s, FONT_SMALL, L_BASELINE, t.dim, msg, UI_MARGIN, 160);

  // Page dots, bottom right.
  for (int i = 0; i < P_COUNT; i++) {
    int cx = SCREEN_W - UI_MARGIN - 4 - (P_COUNT - 1 - i) * 14;
    uint32_t col = (i == u.page) ? t.text : t.track;
    s.fillSmoothCircle(cx, 155, 3, c565(col), c565(t.bg));
  }
}

// ------------------------------------------------------------------ bars

static void drawWindow(TFT_eSprite& s, const Theme& t, int y, bool big,
                       const char* label, const WindowView& w) {
  const int barH = big ? 34 : 24;
  const int pctW = big ? 124 : 100;  // room for "100%" on the right
  const int barX = UI_MARGIN;
  const int barW = SCREEN_W - 2 * UI_MARGIN - pctW;
  const int barY = y + 20;
  const int r = big ? 8 : 6;

  text(s, FONT_SMALL, L_BASELINE, t.dim, label, UI_MARGIN, y + 12);

  char buf[40];
  if (w.secsToReset >= 0) formatCountdown(w.secsToReset, buf, sizeof(buf));
  else snprintf(buf, sizeof(buf), "%s", w.pct > 0 ? "" : "not started");
  text(s, FONT_SMALL, R_BASELINE, t.dim, buf, SCREEN_W - UI_MARGIN, y + 12);

  s.fillSmoothRoundRect(barX, barY, barW, barH, r, c565(t.track), c565(t.bg));
  int pct = w.pct > 100 ? 100 : w.pct;
  if (pct > 0) {
    int fw = (barW * pct + 50) / 100;
    if (fw < 2 * r) fw = 2 * r;  // keep the rounded ends intact
    s.fillSmoothRoundRect(barX, barY, fw, barH, r, c565(levelColor(t, w.pct)), c565(t.track));
  }

  snprintf(buf, sizeof(buf), "%d%%", w.pct);
  text(s, big ? FONT_PCT_XL : FONT_PCT, R_BASELINE, t.text, buf, SCREEN_W - UI_MARGIN,
       barY + barH - (big ? 1 : 0));
}

static void drawCentered(TFT_eSprite& s, const Theme& t, const char* line1, const char* line2) {
  text(s, FONT_TITLE, C_BASELINE, t.text, line1, SCREEN_W / 2, 86);
  if (line2 && line2[0]) text(s, FONT_SMALL, C_BASELINE, t.dim, line2, SCREEN_W / 2, 112);
}

// ------------------------------------------------------------------ pages

void uiDrawPage(TFT_eSprite& s, const PageView& v, const UiState& u) {
  const Theme& t = THEMES[u.theme % THEME_COUNT];
  s.fillSprite(c565(t.bg));
  drawHeader(s, t, u, v.kind == VIEW_DEMO);

  char footer[48];
  footer[0] = 0;

  switch (v.kind) {
    case VIEW_DEMO:
    case VIEW_LIVE: {
      if (v.session.present && v.week.present) {
        drawWindow(s, t, 38, false, "Session", v.session);
        drawWindow(s, t, 92, false, "Week", v.week);
      } else if (v.week.present) {
        drawWindow(s, t, 58, true, "Week", v.week);
      } else {
        drawWindow(s, t, 58, true, "Session", v.session);
      }

      if (v.kind == VIEW_DEMO) {
        const char* hint = "Sample numbers, not set up yet";
        if (u.linked) hint = "Sample numbers, not signed in";
        else if (u.setupDrive) hint = "Open the USAGEBUDDY drive";
        snprintf(footer, sizeof(footer), "%s", hint);
      } else if (v.needSignin) {
        snprintf(footer, sizeof(footer), "Open %s to refresh", providerApp(u.page));
      } else if (!u.bleConnected) {
        snprintf(footer, sizeof(footer), "Computer not connected");
      } else if (v.staleSecs >= 900) {
        formatAge(v.staleSecs, footer, sizeof(footer));
      }
      break;
    }
    case VIEW_WAITING:
      // Widest text that fits: about 296 px across in the title and small fonts.
      drawCentered(s, t, "Waiting for a computer", "Bluetooth on, computer nearby");
      break;
    case VIEW_SIGNIN: {
      char line2[48];
      snprintf(line2, sizeof(line2), "Open %s on the computer", providerApp(u.page));
      drawCentered(s, t, "Sign-in needed", line2);
      break;
    }
    case VIEW_UNAVAILABLE:
      drawCentered(s, t, "No numbers right now", "Trying again in a few minutes");
      break;
  }

  drawFooter(s, t, u, footer);
}

void uiDrawMessage(TFT_eSprite& s, uint8_t theme, const char* line1, const char* line2) {
  const Theme& t = THEMES[theme % THEME_COUNT];
  s.fillSprite(c565(t.bg));
  drawCentered(s, t, line1, line2);
}
