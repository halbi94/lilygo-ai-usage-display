# Usage Buddy: notes for whoever works on this next

Written for a person or an AI coding assistant picking this project up cold.
`README.md` is the user guide; this file is the map of the code and the
things that are easy to get wrong.

## What it is

A LilyGO T-Display-S3 (ESP32-S3, 320x170 ST7789 LCD, two buttons, optional
LiPo) that shows how much of a person's Claude and OpenAI (Codex) usage
limits is used. It has no Wi-Fi code. A background helper on the owner's Mac
or Windows PC reads the numbers and writes them to the gadget over Bluetooth
LE. Before any computer has linked, the gadget shows made-up demo numbers.

## Status

The default firmware build and the Mac helper have been built and run on
real hardware, and the Claude page showed live numbers (13 December 2026,
macOS 27.2, PlatformIO 6.2.0, Swift 6.4.2). Still unproven: the OpenAI page
with a real Codex sign-in, battery use, sleep, and most buttons. The
`tdisplay-s3-usbdrive` build works on a Mac: drive, installer, link, eject. The Windows helper has run on a Mac against the real
gadget, but has never run on Windows. See "Status" in `README.md` for details.

## Layout

```
firmware/                  PlatformIO project
  platformio.ini           two builds: tdisplay-s3 (default), tdisplay-s3-usbdrive
  scripts/make_disk.py     builds the USB drive image (usbdrive build only)
  scripts/leave_bootloader.py  starts the firmware after a usbdrive upload
  src/config.h             pins, Bluetooth UUIDs, timings
  src/themes.h             color schemes (one line each)
  src/model.h/.cpp         state + message parsing + "what should a page show"
  src/ui.h/.cpp            all drawing, into an off-screen sprite
  src/usb_drive.h/.cpp     the installer USB drive (usbdrive build only)
  src/main.cpp             hardware: display, buttons, Bluetooth, battery, sleep
mac-helper/
  install.sh               GENERATED single-file installer (what the owner runs)
  src/main.swift           the helper
  src/install.template.sh  installer around it
  src/make-installer.sh    rebuilds ../install.sh from the two files above
windows-helper/
  install.ps1              GENERATED single-file installer for Windows
  src/usagebuddy.py        the helper (Python + bleak; also runs on macOS/Linux)
  src/test_usagebuddy.py   offline tests: parsing, message, UUIDs vs config.h
  src/install.template.ps1 installer around it
  src/make-installer.py    rebuilds ../install.ps1 from the two files above
tools/
  send_test.py             sends test numbers over Bluetooth (needs `bleak`)
  sim/                     draws the screens on a computer, runs parser tests
docs/                      screenshots from the simulator
```

`model.cpp` and `ui.cpp` contain no hardware calls on purpose: `tools/sim`
compiles them on a computer against `tools/sim/fake_tft.h`. Keep it that way.

## Commands

```
cd firmware
pio run -t upload                          # default build
pio run -e tdisplay-s3-usbdrive -t upload  # build with the installer USB drive
pio device monitor                         # serial log

tools/sim/run.sh                           # after one `pio run`: tests + screenshots
python3 tools/send_test.py --claude 37,62 --openai none
mac-helper/src/make-installer.sh           # after editing main.swift or the template
bash mac-helper/install.sh                 # on a Mac: build + install the helper
~/Applications/UsageBuddy.app/Contents/MacOS/UsageBuddy --once   # print what it reads

python3 windows-helper/src/test_usagebuddy.py   # offline tests, any OS
python3 windows-helper/src/make-installer.py    # after editing usagebuddy.py or the template
python3 windows-helper/src/usagebuddy.py --once # print what it reads (any OS)
```

On a Windows PC: `powershell -ExecutionPolicy Bypass -File windows-helper\install.ps1`
(`-Uninstall` to remove). The helper lives in `%LOCALAPPDATA%\UsageBuddy`
(a venv, the script and `UsageBuddy.log`) and starts from a shortcut in the
user's Startup folder.

## The Bluetooth protocol

One GATT service, one write characteristic (UUIDs in `config.h`, repeated in
`main.swift`, `usagebuddy.py` and `send_test.py`; change all four together.
`test_usagebuddy.py` checks the Python helper against `config.h`). The gadget advertises
as `usage-buddy` (`DEVICE_NAME`; `UsageBuddy` before 16 December 2026), but the
helpers find it by the service UUID, so the name is only what people see. The helper
writes one line of JSON ending in `\n`, split into chunks of up to 100 bytes.
The gadget reassembles until the newline.

```
{"v":1,"now":1796893115,
 "c":{"st":1,"s":37,"sr":1796900915,"w":62,"wr":1797170315,"a":0},
 "o":{"st":0}}
```

- `now`: the Mac's clock (unix seconds). The gadget has no clock of its own.
- `c` = Claude, `o` = OpenAI. A missing key means "no news", not "gone".
- `st`: 0 no sign-in on the Mac (page shows demo), 1 live, 2 sign-in expired,
  3 could not be read. Numbers are optional with 2 and 3; without them the
  gadget keeps what it had.
- `s`/`w`: session (5 h) and week percent. `-1` = the plan has no such window.
- `sr`/`wr`: reset time, unix seconds. `0` = unknown or window not started.
- `a`: age of the numbers in seconds when sent.

A new field must be optional on the gadget side, so old helpers keep working.

## Where the numbers come from

`main.swift` reads, and never changes or renews:

- Claude Code's sign-in: Keychain item `Claude Code-credentials` (via
  `/usr/bin/security`), else `~/.claude/.credentials.json`.
- Codex's sign-in: `~/.codex/auth.json` (`tokens.access_token`).

On Windows, `usagebuddy.py` reads `%USERPROFILE%\.claude\.credentials.json`
(or `CLAUDE_CONFIG_DIR`) and `%USERPROFILE%\.codex\auth.json` (or
`CODEX_HOME`); on macOS it also tries the Keychain, so it can be tested there.

Both helpers call `GET https://api.anthropic.com/api/oauth/usage` (header
`anthropic-beta: oauth-2025-04-20`) and
`GET https://chatgpt.com/backend-api/wham/usage`. Neither is a documented
public API. If the numbers stop arriving, check these two first. The
open-source Clawdmeter project tracks the same endpoints and is a good
reference for their current shape.

Do not add code that refreshes these sign-ins: the two tools own them, and a
second program renewing a token can sign the tool itself out.

## Things that are easy to get wrong

- **Pinned versions.** `platformio.ini` pins the ESP32 platform (Arduino core
  2.0.x), TFT_eSPI 2.5.43 and NimBLE-Arduino 1.4.3. NimBLE 2.x changed the
  callback signatures, and Arduino core 3.x changed several core APIs.
  Upgrade one at a time.
- **Display flags** in `platformio.ini` mirror TFT_eSPI's
  `Setup206_LilyGo_T_Display_S3.h`. GPIO 15 must be driven HIGH or the panel
  stays dark on battery.
- **Screen text has little room.** Centered lines fit about 296 px, the
  footer about 265 px (it stops before the page dots). "Waiting for your
  computer" in the title font is 305 px and does not fit. Check new text in
  `tools/sim` before flashing.
- **Fonts are ASCII only** (TFT_eSPI "free fonts"). No accents, no symbols.
  `ui.cpp` uses the baseline text datums, where `y` is the text baseline.
- **Names that clash with system headers.** `LINE_MAX` is a libc macro, for
  example. Prefer specific names for globals and macros.
- **The battery pin reads the USB supply while USB is plugged in** (about
  4.65 V measured, through the 1:2 divider on GPIO 4), not the cell, and the
  board has no charge-status pin. The firmware treats a reading above
  4.35 V as "on USB" and shows a charging bolt, but only if a battery has
  been measured on this gadget before (NVS `bat`), so a board without a
  battery does not claim to charge. There is no percentage while charging.
- **The backlight is not PWM-dimmed.** Its driver chip has 16 levels and
  counts pulses on GPIO 38 (LilyGO's factory example does the same). PWM
  makes it cycle through levels, and a steady HIGH freezes it on whichever
  level it reached. `setBacklight()` in `main.cpp` sends the pulses;
  `BRIGHTNESS_LEVELS` in `config.h` are chip levels 1-16.
- **GPIO 0 is the BOOT strap.** Holding it during power-up enters the
  bootloader. Fine as a button once running.
- **macOS and Bluetooth.** A background program may only use Bluetooth if it
  lives in an app bundle whose Info.plist has
  `NSBluetoothAlwaysUsageDescription`. That is why the installer builds
  `UsageBuddy.app` instead of dropping a script, and why it needs Apple's
  Command Line Tools (for `swiftc`).
- **`install.sh` is generated.** Edit `mac-helper/src/`, then run
  `make-installer.sh`. The whole installer runs inside `main()` so that the
  shell reads the complete file before running any of it.
- **`install.ps1` is generated too**, by `make-installer.py`, and must stay
  ASCII: Windows PowerShell 5.1 reads a file without a byte order mark as
  ANSI. It runs inside `Install-UsageBuddy` for the same reason as `main()`.
  Do not put quote marks in arguments to native programs in it; PowerShell
  5.1 passes them on mangled.
- **The two helpers are parallel code.** A change to polling, parsing or the
  message in `main.swift` belongs in `usagebuddy.py` as well, and the other
  way round.
- **The Windows installer pins bleak** (`$BleakVersion`, 3.1.0, the version
  tested). Windows wheels for its `winrt-*` packages exist for Python 3.10 to
  3.15 on x64 and ARM64. It skips the Microsoft Store Python on purpose:
  Windows redirects that one's writes to AppData into a private folder.
- **The usbdrive build switches the board's USB to TinyUSB mode**
  (`ARDUINO_USB_MODE=0`). Serial still works, on a different port name.
  Uploads use a 1200 baud touch to reach the bootloader, which sets the
  chip's "force download boot" flag; `scripts/leave_bootloader.py` clears it
  after the upload, or the board stays in the bootloader. If an upload cannot
  find the board, hold BOOT, tap reset, release BOOT, and upload again.
  The drive is read-only and is only offered while the gadget is unlinked.
  It carries both installers: `Install Usage Buddy (Mac).command` and
  `Install Usage Buddy (Windows).cmd`, a three-line launcher for the hidden
  `windows-installer.ps1`. The gadget does not detect the host OS; the
  person picks the file. `scripts/make_disk.py` lists the files.
- **`firmware/src/installer_disk.h` is generated** by `scripts/make_disk.py`
  and is not kept in source control.

## State the gadget keeps (NVS namespace `usagebuddy`)

`theme`, `page`, `rot` (screen rotation 1 or 3), `bright` (index into
`BRIGHTNESS_LEVELS`), `bat` (a battery has been
measured; enables the charging bolt), `linked` (a helper has
talked to it before; decides between demo numbers and "Waiting for a computer"
after a restart). Holding both buttons clears `linked`.

## Ideas that were left out

- Wi-Fi mode with the sign-ins on the gadget (works without the Mac, but puts
  account tokens on a hobby device).
- More accounts (Gemini has no clean usage source for the consumer app).
- A second layout style (rings, pace markers) next to the bar layout.
- An installer for Linux. `windows-helper/src/usagebuddy.py` should run
  there as it is (bleak uses BlueZ), started by a systemd user unit.
- Dimming the backlight on battery.
