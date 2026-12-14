// Color schemes. To add one, append a line to THEMES: the theme button cycles
// through however many there are. Colors are 0xRRGGBB.
#pragma once
#include <stdint.h>

struct Theme {
  const char* name;
  uint32_t bg;      // screen background
  uint32_t track;   // empty part of a bar, pill backgrounds
  uint32_t text;    // main text
  uint32_t dim;     // labels and secondary text
  uint32_t accent;  // bar fill below 70 %
  uint32_t warn;    // bar fill from 70 %
  uint32_t crit;    // bar fill from 90 %
};

static const Theme THEMES[] = {
  //  name        bg        track     text      dim       accent    warn      crit
  { "Ember",    0x1A1410, 0x33271F, 0xF5EDE4, 0xA8978A, 0xE8793A, 0xF2B33D, 0xE5484D },
  { "Paper",    0xF4EFE6, 0xDDD5C6, 0x2B2622, 0x7A7066, 0xC2603C, 0xC98A12, 0xC0392B },
  { "Terminal", 0x000000, 0x0F2A14, 0x3DFF6E, 0x1E9E45, 0x3DFF6E, 0xE6E04A, 0xFF5A4F },
  { "Ocean",    0x0B1B2B, 0x17324A, 0xE6F1FA, 0x7FA3BF, 0x35C2E0, 0xF2C14E, 0xF2617A },
  { "Sakura",   0xFBEFF2, 0xF0D3DB, 0x4A2B36, 0x9A7480, 0xE26D8F, 0xD9952B, 0xC7334F },
  { "Mono",     0x000000, 0x2A2A2A, 0xFFFFFF, 0x9A9A9A, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF },
  { "Sunset",   0x1F1130, 0x3A2152, 0xFCEBFF, 0xB596C9, 0xFF7A59, 0xFFC145, 0xFF4D6D },
  { "Forest",   0x0F1A14, 0x1E3327, 0xE8F3EA, 0x8FB09A, 0x7BD389, 0xE8C547, 0xEF6F5E },
};

static const uint8_t THEME_COUNT = sizeof(THEMES) / sizeof(THEMES[0]);
