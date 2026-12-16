// Usage Buddy: a desk display for Claude and OpenAI usage limits.
//
// The gadget is a Bluetooth LE peripheral. A small helper on the owner's Mac or PC
// reads the usage numbers and writes them here as one line of JSON about
// once a minute. Until a helper has done that, both pages show made-up demo
// numbers.
//
//   Page button  (GPIO 14)  tap: Claude <-> OpenAI      hold 2 s: sleep
//   Theme button (GPIO 0)   tap: next color scheme      hold: brightness steps
//   Both buttons            short press: flip screen    hold 4 s: forget the computer

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <TFT_eSPI.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>

#include "config.h"
#include "model.h"
#include "themes.h"
#include "ui.h"
#include "usb_drive.h"

static TFT_eSPI tft;
static TFT_eSprite spr(&tft);
static Preferences prefs;
static Model model;

static uint8_t themeIdx = 0;
static uint8_t pageIdx = P_CLAUDE;
static uint8_t rotation = 1;
static const uint8_t BRIGHTNESS[] = BRIGHTNESS_LEVELS;
static const uint8_t BRIGHTNESS_COUNT = sizeof(BRIGHTNESS) / sizeof(BRIGHTNESS[0]);
static uint8_t brightIdx = BRIGHTNESS_DEFAULT;

// ---------------------------------------------------------------- backlight
// The backlight chip has 16 levels and is set by counting pulses, the way
// LilyGO's factory example does it: a rising edge after more than 2.5 ms low
// switches it on at level 16, and each short low pulse after that is one
// level dimmer (wrapping from 1 to 16). PWM does not work: the chip counts
// every PWM period as a pulse, and a steady HIGH freezes it on a random level.

static const uint8_t BL_STEPS = 16;
static uint8_t blLevel = 0;  // 0 = off

static void setBacklight(uint8_t level) {
  if (level > BL_STEPS) level = BL_STEPS;
  if (level == 0) {
    digitalWrite(PIN_BACKLIGHT, LOW);
    delay(3);  // long enough low to switch the chip off
    blLevel = 0;
    return;
  }
  if (blLevel == 0) {
    digitalWrite(PIN_BACKLIGHT, HIGH);  // on, at level 16
    blLevel = BL_STEPS;
    delayMicroseconds(30);
  }
  int pulses = (BL_STEPS + blLevel - level) % BL_STEPS;
  for (int i = 0; i < pulses; i++) {
    // Each low phase must stay well under the chip's 2.5 ms off time.
    noInterrupts();
    digitalWrite(PIN_BACKLIGHT, LOW);
    delayMicroseconds(1);
    digitalWrite(PIN_BACKLIGHT, HIGH);
    interrupts();
    delayMicroseconds(1);
  }
  blLevel = level;
}
static int batteryPct = -1;
static bool batteryCharging = false;
static bool batterySeen = false;  // a battery has been measured on this gadget (NVS "bat")

static volatile bool bleConnected = false;

// ---------------------------------------------------------------- messages
// The Bluetooth task assembles a line; loop() picks it up.

static const size_t RX_LINE_MAX = 600;
static SemaphoreHandle_t rxMutex;
static char rxLine[RX_LINE_MAX];
static size_t rxLen = 0;
static char pendingLine[RX_LINE_MAX];
static volatile bool hasPending = false;

class RxCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c) override {
    NimBLEAttValue v = c->getValue();
    const uint8_t* d = v.data();
    for (size_t i = 0; i < v.length(); i++) {
      char ch = (char)d[i];
      if (ch == '\n') {
        rxLine[rxLen] = 0;
        if (rxLen > 0 && xSemaphoreTake(rxMutex, portMAX_DELAY) == pdTRUE) {
          memcpy(pendingLine, rxLine, rxLen + 1);
          hasPending = true;
          xSemaphoreGive(rxMutex);
        }
        rxLen = 0;
      } else if (rxLen < RX_LINE_MAX - 1) {
        rxLine[rxLen++] = ch;
      } else {
        rxLen = 0;  // far too long to be ours: start over
      }
    }
  }
};

class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer*) override {
    bleConnected = true;
    rxLen = 0;
  }
  void onDisconnect(NimBLEServer*) override {
    bleConnected = false;
    rxLen = 0;
  }
};

static void startBluetooth() {
  NimBLEDevice::init(DEVICE_NAME);
  NimBLEServer* server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());
  server->advertiseOnDisconnect(true);

  NimBLEService* service = server->createService(BLE_SERVICE_UUID);
  NimBLECharacteristic* rx = service->createCharacteristic(
      BLE_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new RxCallbacks());
  service->start();

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SERVICE_UUID);
  adv->setScanResponse(true);  // the name travels in the scan response
  adv->setMinInterval(0x140);  // 200 ms: easy on the battery, still found in seconds
  adv->setMaxInterval(0x190);  // 250 ms
  adv->start();
}

// ---------------------------------------------------------------- battery

static void readBattery() {
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) sum += analogReadMilliVolts(PIN_BATTERY);
  int mv = (int)(sum / 8) * 2;  // the board halves the voltage before the pin

  // On USB power the pin reads the USB supply (about 4.65 V measured), not
  // the battery, and the board has no charge-status pin. So: plugged in plus
  // a battery seen before means charging, with no percentage to show.
  if (mv > 4350) {
    batteryCharging = batterySeen;
    batteryPct = -1;  // start fresh once unplugged: the cell is fuller now
    return;
  }
  batteryCharging = false;

  // Below what a LiPo cell can be: no battery attached. Hide the icon.
  if (mv < 2800) {
    batteryPct = -1;
    return;
  }
  if (!batterySeen) {
    batterySeen = true;
    prefs.putBool("bat", true);
  }
  int pct = (mv - 3300) * 100 / (4150 - 3300);
  pct = constrain(pct, 0, 100);
  batteryPct = batteryPct < 0 ? pct : (batteryPct * 3 + pct) / 4;
}

// ---------------------------------------------------------------- screen

static char toastText[40];
static uint32_t toastAt = 0;
static bool toastActive = false;

static char overlay1[32], overlay2[40];
static uint32_t overlayUntil = 0;
static bool overlayActive = false;

static void showToast(const char* msg) {
  snprintf(toastText, sizeof(toastText), "%s", msg);
  toastAt = millis();
  toastActive = true;
}

static void showOverlay(const char* line1, const char* line2, uint32_t ms) {
  snprintf(overlay1, sizeof(overlay1), "%s", line1);
  snprintf(overlay2, sizeof(overlay2), "%s", line2);
  overlayUntil = millis() + ms;
  overlayActive = true;
}

static void draw() {
  if (overlayActive) {
    uiDrawMessage(spr, themeIdx, overlay1, overlay2);
  } else {
    UiState u = { (ProviderId)pageIdx, themeIdx, model.linked, bleConnected, batteryPct,
                  toastActive ? toastText : nullptr, usbDriveVisible(), batteryCharging };
    uiDrawPage(spr, modelPageView(model, (ProviderId)pageIdx, millis()), u);
  }
  spr.pushSprite(0, 0);
}

// ---------------------------------------------------------------- actions

static void nextPage() {
  pageIdx = (pageIdx + 1) % P_COUNT;
  prefs.putUChar("page", pageIdx);
}

static void nextTheme() {
  themeIdx = (themeIdx + 1) % THEME_COUNT;
  prefs.putUChar("theme", themeIdx);
  char msg[40];
  snprintf(msg, sizeof(msg), "Color: %s (%d/%d)", THEMES[themeIdx].name, themeIdx + 1, THEME_COUNT);
  showToast(msg);
}

static void nextBrightness() {
  brightIdx = (brightIdx + 1) % BRIGHTNESS_COUNT;  // after the brightest: dimmest
  setBacklight(BRIGHTNESS[brightIdx]);
  char msg[24];
  snprintf(msg, sizeof(msg), "Brightness %d/%d", brightIdx + 1, BRIGHTNESS_COUNT);
  showToast(msg);
}

// Saved once the button is let go, not on every step.
static void saveBrightness() {
  if (prefs.getUChar("bright", BRIGHTNESS_DEFAULT) != brightIdx) prefs.putUChar("bright", brightIdx);
}

static void flipScreen() {
  rotation = (rotation == 1) ? 3 : 1;
  prefs.putUChar("rot", rotation);
  tft.setRotation(rotation);
}

static void backToDemo() {
  prefs.putBool("linked", false);
  modelInit(model, false);
  usbDriveOffer(true);
  showOverlay("Back to demo mode", "Forgot the computer it was linked to", 2500);
}

static void goToSleep() {
  uiDrawMessage(spr, themeIdx, "Sleeping", "Press the same button to wake");
  spr.pushSprite(0, 0);
  while (digitalRead(PIN_BTN_PAGE) == LOW) delay(10);  // wait for the finger to lift
  delay(1200);

  NimBLEDevice::deinit(true);
  setBacklight(0);
  tft.writecommand(0x10);  // panel sleep
  delay(120);
  digitalWrite(PIN_LCD_POWER, LOW);

  rtc_gpio_pullup_en((gpio_num_t)PIN_BTN_PAGE);
  rtc_gpio_pulldown_dis((gpio_num_t)PIN_BTN_PAGE);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_BTN_PAGE, 0);  // wake when pressed
  esp_deep_sleep_start();
}

// ---------------------------------------------------------------- buttons

struct Button {
  uint8_t pin;
  bool down;
  uint32_t downAt;
  bool holdFired;
  uint32_t lastHold;  // when the last hold event fired (for repeating holds)
  bool swallowed;  // part of a two-button press: never a tap or a hold
};

enum ButtonEvent { EV_NONE, EV_TAP, EV_HOLD, EV_HOLD_END };

static Button btnPage = { PIN_BTN_PAGE, false, 0, false, 0, false };
static Button btnTheme = { PIN_BTN_THEME, false, 0, false, 0, false };
static uint32_t bothSince = 0;
static bool bothFired = false;

// repeatMs > 0: while still held, EV_HOLD fires again this often.
// EV_HOLD_END: let go after one or more holds.
static ButtonEvent pollButton(Button& b, bool pressed, bool bothDown, uint32_t holdMs,
                              uint32_t repeatMs, uint32_t now) {
  ButtonEvent ev = EV_NONE;
  if (pressed && !b.down) {
    b.down = true;
    b.downAt = now;
    b.holdFired = false;
    b.swallowed = false;
  }
  if (bothDown) b.swallowed = true;
  if (b.down && pressed && !b.swallowed) {
    if (!b.holdFired && now - b.downAt >= holdMs) {
      b.holdFired = true;
      b.lastHold = now;
      ev = EV_HOLD;
    } else if (b.holdFired && repeatMs > 0 && now - b.lastHold >= repeatMs) {
      b.lastHold = now;
      ev = EV_HOLD;
    }
  }
  if (!pressed && b.down) {
    b.down = false;
    if (b.holdFired) ev = EV_HOLD_END;
    else if (!b.swallowed && now - b.downAt >= TAP_MIN_MS) ev = EV_TAP;
  }
  return ev;
}

// Returns true when something changed on screen.
static bool handleButtons(uint32_t now) {
  bool page = digitalRead(PIN_BTN_PAGE) == LOW;
  bool theme = digitalRead(PIN_BTN_THEME) == LOW;
  bool both = page && theme;
  bool changed = false;

  if (both) {
    if (bothSince == 0) bothSince = now ? now : 1;
    uint32_t held = now - bothSince;
    if (!bothFired && held >= HOLD_RESET_MS) {
      bothFired = true;
      backToDemo();
      changed = true;
    } else if (!bothFired && held >= 1000 && !overlayActive) {
      showOverlay("Keep holding to reset", "Release to cancel", HOLD_RESET_MS);
      changed = true;
    }
  } else {
    if (bothSince != 0 && !bothFired) {
      uint32_t held = now - bothSince;
      if (overlayActive) {
        overlayActive = false;  // let go before the reset: cancel
        changed = true;
      } else if (held >= TAP_MIN_MS && held < FLIP_MAX_MS) {
        flipScreen();  // a short press of both
        changed = true;
      }
    }
    bothSince = 0;
    bothFired = false;
  }

  ButtonEvent p = pollButton(btnPage, page, both, HOLD_SLEEP_MS, 0, now);
  ButtonEvent t = pollButton(btnTheme, theme, both, HOLD_BRIGHT_MS, BRIGHT_STEP_MS, now);

  if (p == EV_TAP) { nextPage(); changed = true; }
  if (p == EV_HOLD) goToSleep();  // does not return
  if (t == EV_TAP) { nextTheme(); changed = true; }
  if (t == EV_HOLD) { nextBrightness(); changed = true; }
  if (t == EV_HOLD_END) saveBrightness();
  return changed;
}

// ---------------------------------------------------------------- main

void setup() {
  pinMode(PIN_LCD_POWER, OUTPUT);
  digitalWrite(PIN_LCD_POWER, HIGH);
  rtc_gpio_deinit((gpio_num_t)PIN_BTN_PAGE);  // back from sleep: hand the pin back
  pinMode(PIN_BTN_PAGE, INPUT_PULLUP);
  pinMode(PIN_BTN_THEME, INPUT_PULLUP);

  Serial.begin(115200);
  setCpuFrequencyMhz(80);  // plenty for this, and kinder to the battery

  prefs.begin("usagebuddy", false);
  themeIdx = prefs.getUChar("theme", 0) % THEME_COUNT;
  pageIdx = prefs.getUChar("page", 0) % P_COUNT;
  rotation = prefs.getUChar("rot", 1) == 3 ? 3 : 1;
  brightIdx = prefs.getUChar("bright", BRIGHTNESS_DEFAULT) % BRIGHTNESS_COUNT;
  modelInit(model, prefs.getBool("linked", false));
  batterySeen = prefs.getBool("bat", false);

  tft.init();
  tft.setRotation(rotation);
  tft.fillScreen(TFT_BLACK);
  spr.setColorDepth(16);
  if (spr.createSprite(SCREEN_W, SCREEN_H) == nullptr) {
    spr.setColorDepth(8);  // not enough memory for full color: degrade, don't die
    spr.createSprite(SCREEN_W, SCREEN_H);
  }

  pinMode(PIN_BACKLIGHT, OUTPUT);
  setBacklight(0);  // known state: off, so the next call starts from level 16
  setBacklight(BRIGHTNESS[brightIdx]);

  rxMutex = xSemaphoreCreateMutex();
  startBluetooth();
  usbDriveBegin(!model.linked);  // does nothing in the default build

  // Woken by the page button: don't treat that press as a tap.
  if (digitalRead(PIN_BTN_PAGE) == LOW) {
    btnPage.down = true;
    btnPage.downAt = millis();
    btnPage.swallowed = true;
  }

  readBattery();
  draw();
  Serial.printf("Usage Buddy %s ready, %s\n", FW_VERSION, model.linked ? "linked" : "demo mode");
}

void loop() {
  static uint32_t lastDraw = 0;
  static uint32_t lastBattery = 0;
  static bool lastConnected = false;

  uint32_t now = millis();
  bool dirty = false;

  if (hasPending) {
    static char line[RX_LINE_MAX];
    line[0] = 0;
    if (xSemaphoreTake(rxMutex, portMAX_DELAY) == pdTRUE) {
      memcpy(line, pendingLine, RX_LINE_MAX);
      hasPending = false;
      xSemaphoreGive(rxMutex);
    }
    bool wasLinked = model.linked;
    if (modelApplyPayload(model, line, now)) {
      if (!wasLinked) prefs.putBool("linked", true);
      dirty = true;
    }
  }

  if (handleButtons(now)) dirty = true;

  if (bleConnected != lastConnected) {
    lastConnected = bleConnected;
    dirty = true;
  }
  if (toastActive && now - toastAt >= TOAST_MS) {
    toastActive = false;
    dirty = true;
  }
  if (overlayActive && (int32_t)(now - overlayUntil) >= 0) {
    overlayActive = false;
    dirty = true;
  }
  if (now - lastBattery >= 2000) {  // often enough that plugging in shows quickly
    lastBattery = now;
    readBattery();
  }

  // Redraw on changes, and once a second so the countdowns tick.
  if (dirty || now - lastDraw >= 1000) {
    lastDraw = now;
    draw();
  }
  delay(10);
}
