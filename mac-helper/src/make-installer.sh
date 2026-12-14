#!/bin/bash
# Rebuilds ../install.sh from install.template.sh and main.swift.
# Run this after changing either of them.
set -euo pipefail
cd "$(dirname "$0")"
if grep -q '^SWIFT_SOURCE_END$' main.swift; then
  echo "main.swift must not contain a line that is exactly SWIFT_SOURCE_END"; exit 1
fi
sed -e '/^__SWIFT_SOURCE__$/r main.swift' -e '/^__SWIFT_SOURCE__$/d' install.template.sh > ../install.sh
chmod +x ../install.sh
echo "wrote ../install.sh"
