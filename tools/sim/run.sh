#!/bin/bash
# Draws every screen on your computer (no gadget needed) and runs the message
# parser tests. Handy when you change colors or layout.
#
# Needs g++ and python3 with Pillow, plus the library sources PlatformIO
# downloads on the first firmware build (run `pio run` in ../../firmware once).
set -euo pipefail
cd "$(dirname "$0")"
LIBS="../../firmware/.pio/libdeps/tdisplay-s3"
TFT_ESPI="${TFT_ESPI:-$LIBS/TFT_eSPI}"
ARDUINOJSON="${ARDUINOJSON:-$LIBS/ArduinoJson/src}"
mkdir -p out
g++ -std=c++17 -O1 -Wall -Wextra -Wno-unused-parameter -DHOST_SIM \
    -I. -I../../firmware/src -I"$TFT_ESPI" -I"$ARDUINOJSON" \
    render.cpp ../../firmware/src/ui.cpp ../../firmware/src/model.cpp -o out/render
./out/render
python3 sheet.py
