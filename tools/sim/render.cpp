// Renders the gadget's screens on a computer and checks the message parser.
// Build and run with tools/sim/run.sh; images land in tools/sim/out.
#include <assert.h>
#include <stdio.h>
#include <string>

#include "config.h"
#include "model.h"
#include "themes.h"
#include "ui.h"

static void save(const TFT_eSprite& s, const std::string& name) {
  std::string path = "out/" + name + ".ppm";
  FILE* f = fopen(path.c_str(), "wb");
  assert(f);
  fprintf(f, "P6\n%d %d\n255\n", s.width(), s.height());
  for (uint16_t p : s.pixels()) {
    uint8_t rgb[3] = { (uint8_t)(((p >> 11) & 31) * 255 / 31), (uint8_t)(((p >> 5) & 63) * 255 / 63),
                       (uint8_t)((p & 31) * 255 / 31) };
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}

static void shot(const std::string& name, const PageView& v, const UiState& u) {
  TFT_eSprite s(SCREEN_W, SCREEN_H);
  uiDrawPage(s, v, u);
  save(s, name);
}

static void testModel() {
  Model m;
  modelInit(m, false);

  // Fresh gadget: demo on both pages.
  assert(modelPageView(m, P_CLAUDE, 1000).kind == VIEW_DEMO);
  assert(modelPageView(m, P_OPENAI, 1000).kind == VIEW_DEMO);
  PageView d = modelPageView(m, P_CLAUDE, 60000);
  assert(d.session.pct == 42 && d.session.secsToReset == 2 * 3600 + 17 * 60 - 60);

  // Junk is ignored and does not link the gadget.
  assert(!modelApplyPayload(m, "hello", 1000));
  assert(!modelApplyPayload(m, "{\"v\":2,\"now\":1765355000}", 1000));
  assert(!modelApplyPayload(m, "{\"v\":1,\"now\":5}", 1000));
  assert(!m.linked);

  // Claude live, OpenAI not signed in.
  const uint32_t t0 = 5000;
  assert(modelApplyPayload(m,
      "{\"v\":1,\"now\":1765355000,"
      "\"c\":{\"st\":1,\"s\":37,\"sr\":1765358600,\"w\":62,\"wr\":1765441400,\"a\":12},"
      "\"o\":{\"st\":0}}", t0));
  assert(m.linked);
  PageView c = modelPageView(m, P_CLAUDE, t0);
  assert(c.kind == VIEW_LIVE && c.session.pct == 37 && c.session.secsToReset == 3600);
  assert(c.week.pct == 62 && c.week.secsToReset == 86400 && c.staleSecs == 12 && !c.needSignin);
  assert(modelPageView(m, P_OPENAI, t0).kind == VIEW_DEMO);

  // Ten minutes later, no new message: countdown and age move on.
  c = modelPageView(m, P_CLAUDE, t0 + 600000);
  assert(c.session.secsToReset == 3000 && c.staleSecs == 612);

  // Past the session reset with no update: the window reads 0 %, not started.
  c = modelPageView(m, P_CLAUDE, t0 + 3700000);
  assert(c.session.present && c.session.pct == 0 && c.session.secsToReset == -1);
  assert(c.week.pct == 62);

  // "Sign in again" without numbers keeps the last numbers and flags it.
  assert(modelApplyPayload(m, "{\"v\":1,\"now\":1765355100,\"c\":{\"st\":2}}", t0 + 100000));
  c = modelPageView(m, P_CLAUDE, t0 + 100000);
  assert(c.kind == VIEW_LIVE && c.needSignin && c.session.pct == 37 && c.staleSecs == 112);

  // Weekly-only plan, fractional percent, session window absent.
  assert(modelApplyPayload(m,
      "{\"v\":1,\"now\":1765355200,\"o\":{\"st\":1,\"s\":-1,\"sr\":0,\"w\":61.6,\"wr\":1765400000,\"a\":0}}",
      t0 + 200000));
  PageView o = modelPageView(m, P_OPENAI, t0 + 200000);
  assert(o.kind == VIEW_LIVE && !o.session.present && o.week.pct == 62);

  // Session limit exists but no window is running.
  assert(modelApplyPayload(m,
      "{\"v\":1,\"now\":1765355300,\"c\":{\"st\":1,\"s\":0,\"sr\":0,\"w\":5,\"wr\":1765400000,\"a\":0}}",
      t0 + 300000));
  c = modelPageView(m, P_CLAUDE, t0 + 300000);
  assert(c.session.present && c.session.pct == 0 && c.session.secsToReset == -1 && !c.needSignin);

  // After a restart of a linked gadget: waiting, not demo.
  Model r;
  modelInit(r, true);
  assert(modelPageView(r, P_CLAUDE, 0).kind == VIEW_WAITING);
  // Sign-in problem and nothing to show.
  assert(modelApplyPayload(r, "{\"v\":1,\"now\":1765355000,\"c\":{\"st\":2},\"o\":{\"st\":3}}", 10));
  assert(modelPageView(r, P_CLAUDE, 10).kind == VIEW_SIGNIN);
  assert(modelPageView(r, P_OPENAI, 10).kind == VIEW_UNAVAILABLE);

  printf("model tests passed\n");
}

int main() {
  testModel();

  // One demo screenshot per color scheme, alternating pages.
  Model demo;
  modelInit(demo, false);
  for (int i = 0; i < THEME_COUNT; i++) {
    ProviderId page = (i % 2) ? P_OPENAI : P_CLAUDE;
    UiState u = { page, (uint8_t)i, false, false, 80 - i * 9, nullptr, false };
    shot(std::string("theme_") + std::to_string(i) + "_" + THEMES[i].name, modelPageView(demo, page, 0), u);
  }

  // The other states, in the first color scheme.
  auto live = [](int s, long sl, int w, long wl) {
    PageView v = {};
    v.kind = VIEW_LIVE;
    v.session = { s >= 0, s, sl };
    v.week = { w >= 0, w, wl };
    return v;
  };
  UiState on = { P_CLAUDE, 0, true, true, 64, nullptr, false };
  shot("state_1_live", live(37, 3600 + 2 * 60, 62, 2 * 86400 + 5 * 3600), on);
  shot("state_2_high", live(100, 44 * 60, 93, 86400 + 3600), on);

  UiState onO = on;
  onO.page = P_OPENAI;
  onO.batteryPct = -1;
  shot("state_3_week_only", live(-1, -1, 34, 5 * 86400 + 21 * 3600), onO);

  UiState off = on;
  off.bleConnected = false;
  off.batteryPct = 9;
  shot("state_4_computer_away", live(0, -1, 62, 86400 + 3600), off);

  UiState charging = on;
  charging.charging = true;
  shot("state_14_charging", live(37, 3600 + 2 * 60, 62, 2 * 86400 + 5 * 3600), charging);

  PageView stale = live(71, 50 * 60, 40, 3 * 86400);
  stale.staleSecs = 47 * 60;
  shot("state_5_stale", stale, on);

  PageView refresh = live(12, 4 * 3600, 40, 3 * 86400);
  refresh.needSignin = true;
  shot("state_6_refresh_hint", refresh, onO);

  UiState toast = on;
  toast.toast = "Color: Ember (1/8)";
  shot("state_7_toast", live(37, 3600, 62, 2 * 86400), toast);

  PageView msg = {};
  msg.kind = VIEW_WAITING;
  shot("state_8_waiting", msg, off);
  msg.kind = VIEW_SIGNIN;
  shot("state_9_signin", msg, onO);
  msg.kind = VIEW_UNAVAILABLE;
  shot("state_10_unavailable", msg, on);

  UiState linkedDemo = onO;
  shot("state_11_demo_one_account", modelPageView(demo, P_OPENAI, 0), linkedDemo);

  UiState drive = { P_CLAUDE, 0, false, false, 80, nullptr, true };
  shot("state_13_usb_drive_hint", modelPageView(demo, P_CLAUDE, 0), drive);

  TFT_eSprite s(SCREEN_W, SCREEN_H);
  uiDrawMessage(s, 0, "Sleeping", "Press the same button to wake");
  save(s, "state_12_sleep");

  printf("screens written to out/\n");
  return 0;
}
