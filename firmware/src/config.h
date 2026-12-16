// Usage Buddy: board pins, Bluetooth IDs and timings.
#pragma once

#define FW_VERSION "1.0"

// Name the gadget advertises over Bluetooth. Keep it short (it has to fit in
// one advertising packet).
#define DEVICE_NAME "usage-buddy"

// Bluetooth service and the one characteristic the helper writes to.
// The helper (mac-helper/install.sh) and tools/send_test.py use the same IDs.
#define BLE_SERVICE_UUID "a3c10001-cc9c-40ae-bc85-ab6bd2250827"
#define BLE_RX_UUID      "a3c10002-cc9c-40ae-bc85-ab6bd2250827"

// LilyGO T-Display-S3 pins.
#define PIN_LCD_POWER 15  // HIGH powers the panel; needed when running on battery
#define PIN_BACKLIGHT 38
#define PIN_BTN_PAGE  14  // "KEY" button: switch Claude / OpenAI, hold to sleep
#define PIN_BTN_THEME 0   // "BOOT" button: next color scheme, hold for brightness
#define PIN_BATTERY   4   // battery voltage through a 1:2 divider

#define SCREEN_W 320
#define SCREEN_H 170

// Backlight brightness steps, dimmest first, in the backlight chip's own
// levels (1-16; it counts pulses, it is not PWM-dimmed). Holding BOOT steps
// through them; BRIGHTNESS_DEFAULT is the index used until someone changes it.
#define BRIGHTNESS_LEVELS { 2, 4, 7, 11, 16 }
#define BRIGHTNESS_DEFAULT 3

// Button timings (milliseconds).
#define TAP_MIN_MS       30
#define HOLD_BRIGHT_MS  600  // hold the theme button: next brightness step...
#define BRIGHT_STEP_MS  700  // ...and another one this often while held
#define FLIP_MAX_MS     900  // both buttons pressed shorter than this: flip the screen
#define HOLD_SLEEP_MS  2000  // hold the page button: sleep
#define HOLD_RESET_MS  4000  // hold both: back to demo mode
#define TOAST_MS       1600  // how long the color scheme name stays on screen
