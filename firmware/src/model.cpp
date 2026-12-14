#include "model.h"

#include <ArduinoJson.h>
#include <math.h>
#include <string.h>

void modelInit(Model& m, bool linked) {
  memset(&m, 0, sizeof(m));
  m.linked = linked;
}

static int16_t readPct(JsonVariantConst v) {
  if (!v.is<float>()) return -1;
  float f = v.as<float>();
  if (f < 0) return -1;
  if (f > 999) f = 999;
  return (int16_t)lroundf(f);
}

static void applyProvider(ProviderData& p, JsonVariantConst v, uint32_t nowMs) {
  if (!v.is<JsonObjectConst>()) return;  // not mentioned: leave as it was

  int st = v["st"] | 0;
  if (st < ST_NONE || st > ST_UNAVAILABLE) st = ST_UNAVAILABLE;
  p.received = true;
  p.status = (uint8_t)st;

  if (st == ST_NONE) {
    p.hasValues = false;
    return;
  }
  // Numbers are optional: a "sign in again" or "try later" message without
  // them keeps whatever is already on screen.
  if (v["s"].is<float>() || v["w"].is<float>()) {
    p.session.pct = readPct(v["s"]);
    p.session.resetEpoch = v["sr"] | 0u;
    p.week.pct = readPct(v["w"]);
    p.week.resetEpoch = v["wr"] | 0u;
    p.ageAtRx = v["a"] | 0u;
    p.rxMs = nowMs;
    p.hasValues = true;
  }
}

bool modelApplyPayload(Model& m, const char* json, uint32_t nowMs) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  if ((doc["v"] | 0) != 1) return false;
  uint32_t now = doc["now"] | 0u;
  if (now < 1600000000u) return false;

  m.haveTime = true;
  m.epochAtSync = now;
  m.msAtSync = nowMs;
  m.linked = true;
  applyProvider(m.p[P_CLAUDE], doc["c"], nowMs);
  applyProvider(m.p[P_OPENAI], doc["o"], nowMs);
  return true;
}

// ---------------------------------------------------------------- views

struct DemoNumbers {
  int session;
  long sessionLeft;  // seconds
  int week;
  long weekLeft;
};

// The made-up numbers for demo mode. The countdowns tick so the screen
// looks alive; they start over when they reach zero.
static const DemoNumbers DEMO_NUMBERS[P_COUNT] = {
  { 42, 2L * 3600 + 17 * 60, 68, 3L * 86400 + 4 * 3600 },  // Claude
  { 23, 3L * 3600 + 41 * 60, 51, 5L * 86400 + 9 * 3600 },  // OpenAI
};

static PageView demoView(ProviderId id, uint32_t nowMs) {
  const DemoNumbers& d = DEMO_NUMBERS[id];
  long up = (long)(nowMs / 1000);
  PageView v = {};
  v.kind = VIEW_DEMO;
  v.session = { true, d.session, d.sessionLeft - (up % d.sessionLeft) };
  v.week = { true, d.week, d.weekLeft - (up % d.weekLeft) };
  return v;
}

static WindowView windowView(const UsageWindow& w, bool haveTime, uint32_t nowEpoch) {
  WindowView v = { false, 0, -1 };
  if (w.pct < 0) return v;
  v.present = true;
  v.pct = w.pct;
  if (w.resetEpoch != 0 && haveTime) {
    long left = (long)((int64_t)w.resetEpoch - (int64_t)nowEpoch);
    if (left > 0) {
      v.secsToReset = left;
    } else {
      // The window ran out while nobody was updating us: it has reset.
      v.pct = 0;
      v.secsToReset = -1;
    }
  }
  return v;
}

PageView modelPageView(const Model& m, ProviderId id, uint32_t nowMs) {
  if (!m.linked) return demoView(id, nowMs);

  const ProviderData& p = m.p[id];
  PageView v = {};
  if (!p.received) {
    v.kind = VIEW_WAITING;
    return v;
  }
  if (p.status == ST_NONE) return demoView(id, nowMs);

  if (!p.hasValues) {
    v.kind = (p.status == ST_SIGNIN) ? VIEW_SIGNIN : VIEW_UNAVAILABLE;
    return v;
  }

  uint32_t nowEpoch = m.epochAtSync + (nowMs - m.msAtSync) / 1000;
  v.kind = VIEW_LIVE;
  v.session = windowView(p.session, m.haveTime, nowEpoch);
  v.week = windowView(p.week, m.haveTime, nowEpoch);
  v.staleSecs = (long)p.ageAtRx + (long)((nowMs - p.rxMs) / 1000);
  v.needSignin = (p.status == ST_SIGNIN);
  if (!v.session.present && !v.week.present) v.kind = VIEW_UNAVAILABLE;
  return v;
}
