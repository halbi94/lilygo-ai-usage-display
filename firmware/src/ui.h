// Draws one full screen into an off-screen sprite.
#pragma once
#include "gfx.h"
#include "model.h"
#include "themes.h"

struct UiState {
  ProviderId page;
  uint8_t theme;
  bool linked;        // a helper has talked to us before
  bool bleConnected;
  int batteryPct;     // -1 = no battery reading, hide the icon
  const char* toast;  // short footer message (color scheme name), or nullptr
  bool setupDrive;    // the installer USB drive is showing on a computer right now
  bool charging;      // on USB power with a battery fitted: bolt instead of a number
};

// A usage page (or its waiting / sign-in variants).
void uiDrawPage(TFT_eSprite& s, const PageView& v, const UiState& u);

// A plain two-line message (sleep, reset).
void uiDrawMessage(TFT_eSprite& s, uint8_t theme, const char* line1, const char* line2);
