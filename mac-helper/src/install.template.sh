#!/bin/bash
# Usage Buddy helper installer for macOS.
#
#   bash install.sh              install (or update) the helper
#   bash install.sh --uninstall  remove it again
#
# It builds a small background app from the source code inside this file,
# puts it in ~/Applications, and sets it to start when you log in. Nothing
# needs an administrator password.
#
# The helper reads the sign-ins that Claude Code and Codex already keep on
# this Mac, asks Anthropic and OpenAI how much of your usage limits is used,
# and sends those percentages to the Usage Buddy gadget over Bluetooth.

set -euo pipefail

# Everything runs inside main(), called on the last line, so the shell has
# read the whole file before it does anything. That matters when this file is
# piped in from a download or run straight off the gadget's USB drive.
main() {

APP_NAME="UsageBuddy"
BUNDLE_ID="com.usagebuddy.helper"
APP_DIR="$HOME/Applications/$APP_NAME.app"
BIN="$APP_DIR/Contents/MacOS/$APP_NAME"
AGENT="$HOME/Library/LaunchAgents/$BUNDLE_ID.plist"
LOG="$HOME/Library/Logs/$APP_NAME.log"

if [[ "$(uname)" != "Darwin" ]]; then
  echo "This installer is for macOS."
  exit 1
fi

stop_helper() {
  launchctl bootout "gui/$(id -u)/$BUNDLE_ID" >/dev/null 2>&1 \
    || launchctl unload "$AGENT" >/dev/null 2>&1 \
    || true
}

if [[ "${1:-}" == "--uninstall" ]]; then
  stop_helper
  rm -f "$AGENT" "$LOG"
  rm -rf "$APP_DIR"
  echo "Usage Buddy helper removed."
  echo "The gadget keeps its last numbers until it restarts. To put it back in"
  echo "demo mode, hold both of its buttons for four seconds."
  exit 0
fi

# The Swift compiler comes with Apple's free Command Line Tools.
if ! xcode-select -p >/dev/null 2>&1 || ! xcrun --find swiftc >/dev/null 2>&1; then
  echo "This needs Apple's Command Line Tools (free, a one-time download)."
  echo "A window should open now. Click Install, wait until it finishes,"
  echo "then run this installer again."
  xcode-select --install >/dev/null 2>&1 || true
  exit 1
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

cat > "$WORK/main.swift" <<'SWIFT_SOURCE_END'
__SWIFT_SOURCE__
SWIFT_SOURCE_END

echo "Building the helper (about half a minute)..."
if ! xcrun swiftc -O -swift-version 5 -o "$WORK/$APP_NAME" "$WORK/main.swift" 2> "$WORK/build.log"; then
  echo "The build failed. Details:"
  cat "$WORK/build.log"
  exit 1
fi

stop_helper
rm -rf "$APP_DIR"
mkdir -p "$APP_DIR/Contents/MacOS" "$HOME/Library/LaunchAgents" "$HOME/Library/Logs"
cp "$WORK/$APP_NAME" "$BIN"

# An app bundle, not a bare program: macOS only lets a background program use
# Bluetooth if its bundle says why it wants to.
cat > "$APP_DIR/Contents/Info.plist" <<PLIST_END
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleIdentifier</key>
    <string>$BUNDLE_ID</string>
    <key>CFBundleName</key>
    <string>$APP_NAME</string>
    <key>CFBundleExecutable</key>
    <string>$APP_NAME</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>1.0</string>
    <key>CFBundleVersion</key>
    <string>1.0</string>
    <key>LSMinimumSystemVersion</key>
    <string>11.0</string>
    <key>LSUIElement</key>
    <true/>
    <key>NSBluetoothAlwaysUsageDescription</key>
    <string>UsageBuddy sends your Claude and OpenAI usage numbers to your Usage Buddy gadget over Bluetooth.</string>
</dict>
</plist>
PLIST_END
plutil -lint "$APP_DIR/Contents/Info.plist" >/dev/null
if ! codesign --force --sign - "$APP_DIR" >/dev/null 2>&1; then
  echo "Could not sign the helper app (codesign failed)."
  exit 1
fi

cat > "$AGENT" <<AGENT_END
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>$BUNDLE_ID</string>
    <key>ProgramArguments</key>
    <array>
        <string>$BIN</string>
    </array>
    <key>RunAtLoad</key>
    <true/>
    <key>KeepAlive</key>
    <dict>
        <key>SuccessfulExit</key>
        <false/>
    </dict>
    <key>ThrottleInterval</key>
    <integer>10</integer>
    <key>StandardOutPath</key>
    <string>$LOG</string>
    <key>StandardErrorPath</key>
    <string>$LOG</string>
</dict>
</plist>
AGENT_END
plutil -lint "$AGENT" >/dev/null

echo
echo "Checking your accounts (macOS may ask to use the keychain; choose Always Allow):"
"$BIN" --once || true

launchctl bootstrap "gui/$(id -u)" "$AGENT" >/dev/null 2>&1 || launchctl load -w "$AGENT"

echo
echo "Done. The helper is running and will start by itself when you log in."
echo
echo "  1. macOS now asks whether UsageBuddy may use Bluetooth: click Allow."
echo "  2. Switch the gadget on and keep it near this Mac."
echo "  3. Within a minute the DEMO tag disappears and your own numbers show."
echo
echo "If nothing happens, look at the log:  cat \"$LOG\""
echo "To remove the helper later, download install.sh and run:"
echo "  bash install.sh --uninstall"

# Run from the gadget's own USB drive: eject it once this script has ended,
# so unplugging the gadget later does not bring up a warning.
case "${BASH_SOURCE[0]:-}" in
  /Volumes/*)
    drive="$(printf '%s' "${BASH_SOURCE[0]}" | cut -d/ -f1-3)"
    nohup sh -c "sleep 3; diskutil eject '$drive'" >/dev/null 2>&1 &
    ;;
esac

}

main "$@"
