// A stand-in for TFT_eSprite so the gadget's screens can be drawn on a
// computer. It implements only what firmware/src/ui.cpp uses, and follows
// TFT_eSPI's rules for free-font text placement so layouts match the device.
#pragma once
#include <algorithm>
#include <stdint.h>
#include <string.h>
#include <vector>

#define PROGMEM
#ifndef LOAD_GFXFF
#define LOAD_GFXFF
#endif
#include <Fonts/GFXFF/gfxfont.h>

#define L_BASELINE 9
#define C_BASELINE 10
#define R_BASELINE 11

class TFT_eSprite {
 public:
  TFT_eSprite(int w, int h) : _w(w), _h(h), _px(w * h, 0) {}

  int width() const { return _w; }
  int height() const { return _h; }
  const std::vector<uint16_t>& pixels() const { return _px; }

  void fillSprite(uint16_t c) { for (auto& p : _px) p = c; }

  void drawPixel(int x, int y, uint16_t c) {
    if (x >= 0 && y >= 0 && x < _w && y < _h) _px[y * _w + x] = c;
  }

  void fillRect(int x, int y, int w, int h, uint16_t c) {
    for (int yy = y; yy < y + h; yy++)
      for (int xx = x; xx < x + w; xx++) drawPixel(xx, yy, c);
  }

  // Anti-aliased by 4x4 supersampling, close enough to the real thing.
  void fillSmoothRoundRect(int x, int y, int w, int h, int r, uint16_t c, uint16_t = 0) {
    if (r > h / 2) r = h / 2;
    if (r > w / 2) r = w / 2;
    for (int yy = y; yy < y + h; yy++)
      for (int xx = x; xx < x + w; xx++) {
        int hits = 0;
        for (int sy = 0; sy < 4; sy++)
          for (int sx = 0; sx < 4; sx++) {
            float fx = xx + (sx + 0.5f) / 4 - x, fy = yy + (sy + 0.5f) / 4 - y;
            float cx = fx < r ? r : (fx > w - r ? w - r : fx);
            float cy = fy < r ? r : (fy > h - r ? h - r : fy);
            float dx = fx - cx, dy = fy - cy;
            if (dx * dx + dy * dy <= (float)r * r) hits++;
          }
        blend(xx, yy, c, hits / 16.0f);
      }
  }

  void fillSmoothCircle(int cx, int cy, int r, uint16_t c, uint16_t = 0) {
    for (int yy = cy - r - 1; yy <= cy + r + 1; yy++)
      for (int xx = cx - r - 1; xx <= cx + r + 1; xx++) {
        int hits = 0;
        for (int sy = 0; sy < 4; sy++)
          for (int sx = 0; sx < 4; sx++) {
            float dx = xx + (sx + 0.5f) / 4 - (cx + 0.5f), dy = yy + (sy + 0.5f) / 4 - (cy + 0.5f);
            if (dx * dx + dy * dy <= (r + 0.5f) * (r + 0.5f)) hits++;
          }
        blend(xx, yy, c, hits / 16.0f);
      }
  }

  void drawCircle(int cx, int cy, int r, uint16_t c) {
    for (int yy = cy - r - 1; yy <= cy + r + 1; yy++)
      for (int xx = cx - r - 1; xx <= cx + r + 1; xx++) {
        float d2 = (float)(xx - cx) * (xx - cx) + (float)(yy - cy) * (yy - cy);
        if (d2 <= (r + 0.5f) * (r + 0.5f) && d2 >= (r - 0.5f) * (r - 0.5f)) drawPixel(xx, yy, c);
      }
  }

  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    // Pixel centres inside or on the edges, like TFT_eSPI's scanline fill.
    auto edge = [](int ax, int ay, int bx, int by, int px, int py) {
      return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
    };
    int minX = std::min({x0, x1, x2}), maxX = std::max({x0, x1, x2});
    int minY = std::min({y0, y1, y2}), maxY = std::max({y0, y1, y2});
    for (int py = minY; py <= maxY; py++)
      for (int px = minX; px <= maxX; px++) {
        int e0 = edge(x0, y0, x1, y1, px, py), e1 = edge(x1, y1, x2, y2, px, py),
            e2 = edge(x2, y2, x0, y0, px, py);
        if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0)) drawPixel(px, py, c);
      }
  }
  void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    for (int yy = y; yy < y + h; yy++)
      for (int xx = x; xx < x + w; xx++)
        if (inRound(xx, yy, x, y, w, h, r) && !inRound(xx, yy, x + 1, y + 1, w - 2, h - 2, r - 1))
          drawPixel(xx, yy, c);
  }

  // --- text (GFX free fonts only) ---
  void setFreeFont(const GFXfont* f) { _font = f; }
  void setTextDatum(uint8_t d) { _datum = d; }
  void setTextColor(uint16_t c) { _color = c; }

  int textWidth(const char* s) {
    int w = 0;
    for (; *s; s++) {
      const GFXglyph* g = glyph(*s);
      if (!g) continue;
      w += s[1] ? g->xAdvance : (g->xOffset + g->width);
    }
    return w;
  }

  // With the baseline datums, y is the text baseline (see TFT_eSPI::drawString).
  int drawString(const char* s, int x, int y) {
    int w = textWidth(s);
    if (_datum == C_BASELINE) x -= w / 2;
    if (_datum == R_BASELINE) x -= w;
    for (; *s; s++) {
      const GFXglyph* g = glyph(*s);
      if (!g) continue;
      const uint8_t* bits = _font->bitmap + g->bitmapOffset;
      int bit = 0;
      for (int yy = 0; yy < g->height; yy++)
        for (int xx = 0; xx < g->width; xx++, bit++)
          if (bits[bit >> 3] & (0x80 >> (bit & 7))) drawPixel(x + g->xOffset + xx, y + g->yOffset + yy, _color);
      x += g->xAdvance;
    }
    return w;
  }

 private:
  static bool inRound(int px, int py, int x, int y, int w, int h, int r) {
    if (r < 0) r = 0;
    if (px < x || py < y || px >= x + w || py >= y + h) return false;
    float fx = px + 0.5f - x, fy = py + 0.5f - y;
    float cx = fx < r ? r : (fx > w - r ? w - r : fx);
    float cy = fy < r ? r : (fy > h - r ? h - r : fy);
    float dx = fx - cx, dy = fy - cy;
    return dx * dx + dy * dy <= (float)r * r;
  }

  const GFXglyph* glyph(char ch) const {
    uint16_t c = (uint8_t)ch;
    if (!_font || c < _font->first || c > _font->last) return nullptr;
    return &_font->glyph[c - _font->first];
  }

  void blend(int x, int y, uint16_t c, float a) {
    if (a <= 0 || x < 0 || y < 0 || x >= _w || y >= _h) return;
    uint16_t b = _px[y * _w + x];
    auto mix = [a](int fg, int bg) { return (int)(fg * a + bg * (1 - a) + 0.5f); };
    int r = mix(c >> 11, b >> 11), g = mix((c >> 5) & 63, (b >> 5) & 63), bl = mix(c & 31, b & 31);
    _px[y * _w + x] = (uint16_t)((r << 11) | (g << 5) | bl);
  }

  int _w, _h;
  std::vector<uint16_t> _px;
  const GFXfont* _font = nullptr;
  uint8_t _datum = L_BASELINE;
  uint16_t _color = 0xFFFF;
};
