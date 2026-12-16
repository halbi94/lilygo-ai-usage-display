# Usage Buddy

A desk display for Claude and OpenAI usage limits, built on a LilyGO
T-Display-S3. A small helper on the owner's Mac or Windows PC sends the
numbers over Bluetooth. Until a computer is connected, the display shows
made-up demo numbers.

![The eight color schemes](docs/color-schemes.png)

## Status: works on real hardware (Claude page)

Tested on 13 December 2026 with a LilyGO T-Display-S3 and a Mac running
macOS 27.2 (Apple Silicon, Swift 6.4.2):

- **Firmware (default `tdisplay-s3` build):** compiles with PlatformIO 6.2.0
  without changes, flashes over USB-C, starts in demo mode, and shows live
  numbers once the helper links.
- **Mac helper:** `bash mac-helper/install.sh` builds and installs it without
  changes. It read Claude Code's sign-in from the Keychain, found the gadget
  over Bluetooth, and the gadget showed the real Claude usage.
- **Installer USB drive (`tdisplay-s3-usbdrive` build), on a Mac:** flashed
  on 14 December 2026. After unlinking (both buttons), the Mac mounted the
  USAGEBUDDY drive with both installers. Double-clicking
  `Install Usage Buddy (Mac).command` installed the helper, the gadget linked
  and showed live numbers, and the installer ejected the drive.
- **Windows helper, run on the Mac:** the Python helper
  (`windows-helper/src/usagebuddy.py`, bleak 3.1.0) read the same Claude
  numbers as the Mac helper, connected to the gadget and sent them without
  errors. Its offline tests pass on Python 3.11, 3.13 and 3.15.

Not tested yet:

- **Anything on Windows itself.** `windows-helper/install.ps1` has not been
  run, and the helper has not met the Windows Bluetooth stack or Claude Code's
  credentials file on Windows. Try it on a PC before giving one away with it.

- **OpenAI (Codex) page:** no Codex sign-in was present on the test Mac, so
  the `wham/usage` call and that page with live numbers are unproven.
- **Installer USB drive on Windows:** whether a PC mounts it and runs
  `Install Usage Buddy (Windows).cmd` from it.
- **Battery use**, sleep, and the button actions were not checked on the
  board.

## What is in here

| Folder | What it is |
|---|---|
| `AGENTS.md` | How the project works, for whoever continues it (person or AI assistant) |
| `firmware/` | PlatformIO project for the gadget, in two builds (see section 4) |
| `mac-helper/install.sh` | The Mac installer: one file that builds and installs the helper |
| `mac-helper/src/` | The helper's source and the script that rebuilds `install.sh` |
| `windows-helper/install.ps1` | The Windows installer, also a single file |
| `windows-helper/src/` | The Windows helper (Python), its tests, and the script that rebuilds `install.ps1` |
| `tools/send_test.py` | Sends test numbers from any computer with Bluetooth |
| `tools/sim/` | Draws the screens on a computer, for trying out colors |

## What you need

- **The board:** a [LilyGO T-Display-S3](https://www.amazon.de/-/en/dp/B0BRTT727Z?th=1)
  (ESP32-S3 with a 1.9 inch screen).
- **Optional, a battery:** the [3.7 V LiPo battery](https://www.amazon.de/-/en/dp/B0D4V9YGVH)
  used with this gadget. Without one, the gadget runs from USB.
- A USB-C cable that carries data.

Before plugging in a battery, check its polarity: wire colors do not prove
it, and the board has no protection against a reversed battery. With a
multimeter on the battery's plug, the pin that goes into the **+** mark next
to the board's battery socket must read about +3.7 to +4.2 V.

## 1. Flash the gadget

1. Install PlatformIO: either the PlatformIO extension for VS Code, or
   `pip install platformio`.
2. Plug the board in with a USB-C cable that carries data.
3. In the `firmware` folder run:

   ```
   pio run -t upload
   ```

If the upload cannot find the board, hold the BOOT button, tap the small reset
button, release BOOT, and run the command again.

The screen should come up showing "Claude" with a DEMO tag.

## 2. Buttons

The board labels its two front buttons BOOT and KEY.

| Button | Tap | Hold |
|---|---|---|
| KEY | Switch between Claude and OpenAI | 2 s: sleep. Press KEY again to wake |
| BOOT | Next color scheme (8 of them) | Brightness: steps through 5 levels while you hold; let go at the one you like |
| Both | Short press: turn the picture upside down | 4 s: forget the computer and go back to demo mode |

The color scheme, brightness, page and orientation are remembered across
restarts.

## 3. Try it

**Without the helper**, from any computer with Bluetooth:

```
pip install bleak
python3 tools/send_test.py                       # live numbers on both pages
python3 tools/send_test.py --claude 95,80 --openai none --keep
```

**With the helper**, on a Mac that has Claude Code and/or Codex signed in.
In Terminal:

```
curl -fsSL https://raw.githubusercontent.com/halbi94/lilygo-ai-usage-display/main/mac-helper/install.sh | bash
```

Or, from a copy of this repository: `bash mac-helper/install.sh`.

Click Allow when macOS asks about Bluetooth. The DEMO tag should disappear
within a minute. `cat ~/Library/Logs/UsageBuddy.log` shows what the helper is
doing.

**With the helper on Windows 10 or 11**, on a PC that has Claude Code and/or
Codex signed in. In PowerShell (Start menu, type "PowerShell"):

```
irm https://raw.githubusercontent.com/halbi94/lilygo-ai-usage-display/main/windows-helper/install.ps1 | iex
```

Or, from a copy of this repository: right-click `windows-helper/install.ps1`
and choose **Run with PowerShell**.

It needs Python 3.10 or newer; if the PC has none, the installer adds Python
3.13 for that user with `winget`. No administrator is needed. Windows does not
ask about Bluetooth; it only has to be switched on. The log is
`%LOCALAPPDATA%\UsageBuddy\UsageBuddy.log`.

**To remove the helper**, on a Mac:

```
curl -fsSL https://raw.githubusercontent.com/halbi94/lilygo-ai-usage-display/main/mac-helper/install.sh | bash -s -- --uninstall
```

On Windows, in PowerShell:

```
& ([scriptblock]::Create((irm https://raw.githubusercontent.com/halbi94/lilygo-ai-usage-display/main/windows-helper/install.ps1))) -Uninstall
```

From a copy of this repository, `bash mac-helper/install.sh --uninstall` or
`powershell -ExecutionPolicy Bypass -File windows-helper\install.ps1
-Uninstall` do the same. To make the gadget forget the computer as well, hold
both buttons for four seconds.

## 4. Optional: the installer on the gadget

A second build makes the gadget carry its own installer:

```
pio run -e tdisplay-s3-usbdrive -t upload
```

While the gadget has never been linked to a computer, plugging it into one
makes it appear as a small read-only USB drive named USAGEBUDDY, and the
screen says "Open the USAGEBUDDY drive". The drive holds:

| File | What it is |
|---|---|
| `Install Usage Buddy (Mac).command` | The Mac installer. Double-click to run it in Terminal |
| `Install Usage Buddy (Windows).cmd` | Double-click on a PC: runs the Windows installer with PowerShell |
| `windows-installer.ps1` | The Windows installer itself (`windows-helper/install.ps1`), hidden |
| `Read Me.txt` | The three setup steps |
| `Project Notes.md` | A copy of `AGENTS.md` |
| `Source Code.zip` | This whole project, so it can be changed and rebuilt |

Things to know:

- **No computer runs anything by itself.** It shows the drive; the owner
  still has to open it and double-click the installer for their system.
  Windows switched AutoRun off for USB drives long ago, and macOS never had
  it. The gadget does not try to tell a Mac from a PC: it shows the same
  drive to both, and each person picks the file named for their system.
  Bluetooth cannot do even that much, which is why this works over the cable
  only.
- **macOS may ask one more question:** whether Terminal may use files on a
  removable volume. Click OK.
- **The drive goes away once the gadget is linked.** The Mac installer ejects
  it when it finishes, and after that the gadget no longer offers it. On
  Windows it stays until the gadget next restarts or the drive is ejected,
  because Windows will not eject a drive that the installer window is still
  running from. Holding
  both buttons for four seconds (back to demo mode) brings it back.
- **This build switches the USB port to a different mode** so it can be a
  drive. Uploads still work without touching the board: PlatformIO restarts
  it into its bootloader, and `firmware/scripts/leave_bootloader.py` starts
  the new firmware afterwards. If an upload still cannot find the board,
  hold BOOT, tap reset, release BOOT and upload again.
- **The drive is built from the files in this folder** each time you build,
  so flash it last, after any changes to the installer.
- If the project is online, put its address in `PROJECT_URL` in
  `firmware/scripts/make_disk.py` and the Read Me on the drive will mention it.

Try the default build first. If that works, flash this one.

## Continuing the project

`AGENTS.md` explains the code layout, the Bluetooth message format, where the
numbers come from and the traps to avoid. AI coding assistants that look for
that file pick it up on their own (`CLAUDE.md` points Claude Code at it); with
others, tell the assistant to read it first.

## How it works

- The gadget is a Bluetooth LE device named `usage-buddy`. It only receives.
- The helper reads the sign-ins that Claude Code and the Codex CLI already
  keep on the computer, asks Anthropic and OpenAI for the usage figures, and writes
  one line of JSON to the gadget about once a minute:

  ```
  {"v":1,"now":1796893115,"c":{"st":1,"s":37,"sr":1796900915,"w":62,"wr":1797170315,"a":0},"o":{"st":0}}
  ```

  `c` is Claude, `o` is OpenAI. `s`/`w` are the session and week percent
  (`-1` = the plan has no such window), `sr`/`wr` are when they reset, `a` is
  how old the numbers are in seconds. `st` is 0 for "no sign-in on this Mac"
  (the page stays in demo), 1 for live numbers, 2 for "sign-in expired",
  3 for "could not be read".
- The helper checks Claude every 3 minutes and OpenAI every 5, and only while
  the gadget is connected.
- Sign-ins never leave the computer. The gadget only ever gets percentages
  and reset times.

What the helper touches is listed at the top of `mac-helper/src/main.swift`
(Mac) and `windows-helper/src/usagebuddy.py` (Windows).

## Limits worth knowing

- **The computer has to be awake and within Bluetooth range.** Otherwise the
  gadget keeps the last numbers, keeps counting down to the resets, and says
  "Computer not connected".
- **The helper never renews a sign-in.** If Claude Code or Codex has not been
  used for a while, its saved sign-in runs out. The page then keeps its last
  numbers and asks the owner to open that tool once.
- **The two usage addresses are not documented public APIs.** They are the
  ones the tools use themselves and could change. The fix would be a new
  `install.sh`; the gadget would not need reflashing.
- **Subscription plans only.** Accounts billed by API key or a spend cap have
  no session or week window, so their page reads "No numbers right now".
- **No pairing.** Any computer nearby that runs the helper or the test tool
  can write numbers to the gadget. Nothing can be read from it.
- **Installing needs Apple's Command Line Tools** (free) on a Mac, and
  Python 3.10 or newer on Windows. Both installers fetch what is missing.
- **Battery:** the screen and Bluetooth draw power all the time, so expect
  hours on battery, not days. On battery, the icon and the percentage next
  to it are an estimate from the cell voltage. While USB is plugged in the
  icon shows a lightning bolt instead of a number: the board then measures
  the USB supply, not the battery, so it cannot say how full the battery is
  until you unplug it. It also cannot tell when charging has finished.

## Changing things

- **Colors:** `firmware/src/themes.h`. Add a line to add a scheme.
- **Demo numbers:** the `DEMO_NUMBERS` table in `firmware/src/model.cpp`.
- **Bluetooth name and button timings:** `firmware/src/config.h`.
- **Preview without the board:** after one `pio run`, run `tools/sim/run.sh`
  (needs g++ and Python with Pillow). It writes the pictures to
  `tools/sim/out`.
- **Helper:** edit `mac-helper/src/main.swift`, then run
  `mac-helper/src/make-installer.sh` to rebuild `install.sh`.
- **Windows helper:** edit `windows-helper/src/usagebuddy.py` or
  `install.template.ps1`, run `python3 windows-helper/src/test_usagebuddy.py`,
  then `python3 windows-helper/src/make-installer.py` to rebuild
  `install.ps1`.
