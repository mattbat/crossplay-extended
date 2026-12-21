#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$DIR/../.." && pwd)"
OUT="$DIR/test_tempest"
SRC="$ROOT/src/apps_custom/tempest"

CXX="${CXX:-g++}"
"$CXX" -std=c++20 -Wall -Wextra -Werror -O2 \
  "$DIR/test_tempest.cpp" \
  "$SRC/TempestCore.cpp" \
  "$SRC/TempestParse.cpp" \
  "$SRC/TempestGfx.cpp" \
  "$SRC/TempestIcons.cpp" \
  "$SRC/TempestCharts.cpp" \
  "$SRC/TempestScreens.cpp" \
  "$SRC/fonts/TempestFonts.cpp" \
  -o "$OUT"

"$OUT"
rm -f "$OUT"
