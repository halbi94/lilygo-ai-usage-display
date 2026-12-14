// What the gadget knows about each account, and what a page should show.
// No hardware or Arduino code in here, so it also builds on a computer for
// the simulator and tests in tools/sim.
#pragma once
#include <stdint.h>

enum ProviderId : uint8_t { P_CLAUDE = 0, P_OPENAI = 1, P_COUNT = 2 };

// "st" in the helper's message.
enum ProviderStatus : uint8_t {
  ST_NONE = 0,         // no sign-in found on the computer: the page stays in demo
  ST_LIVE = 1,         // real numbers
  ST_SIGNIN = 2,       // sign-in found but expired or refused
  ST_UNAVAILABLE = 3,  // could not be read right now
};

struct UsageWindow {
  int16_t pct;          // percent used; -1 = the plan has no such window
  uint32_t resetEpoch;  // unix seconds; 0 = unknown or window not started
};

struct ProviderData {
  bool received;    // the helper has said something about it since boot
  uint8_t status;   // ProviderStatus
  bool hasValues;
  UsageWindow session;
  UsageWindow week;
  uint32_t ageAtRx; // how old the numbers already were when they arrived (s)
  uint32_t rxMs;    // millis() when they arrived
};

struct Model {
  bool linked;      // a helper has talked to this gadget before (kept in flash)
  bool haveTime;
  uint32_t epochAtSync;
  uint32_t msAtSync;
  ProviderData p[P_COUNT];
};

void modelInit(Model& m, bool linked);

// Applies one JSON message from the helper. Returns false if it isn't one.
bool modelApplyPayload(Model& m, const char* json, uint32_t nowMs);

// --- what to draw ---

enum ViewKind : uint8_t {
  VIEW_DEMO,         // made-up numbers
  VIEW_LIVE,         // real numbers
  VIEW_WAITING,      // linked before, nothing received yet since power-on
  VIEW_SIGNIN,       // needs a fresh sign-in and there is nothing to show
  VIEW_UNAVAILABLE,  // nothing to show right now
};

struct WindowView {
  bool present;
  int pct;
  long secsToReset;  // -1 = unknown or not started
};

struct PageView {
  ViewKind kind;
  WindowView session;
  WindowView week;
  long staleSecs;    // age of live numbers
  bool needSignin;   // live numbers on screen, but the sign-in has expired
};

PageView modelPageView(const Model& m, ProviderId id, uint32_t nowMs);
