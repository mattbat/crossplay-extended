#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$DIR/../.." && pwd)"
OUT="$DIR/test_photoframe"

CXX="${CXX:-g++}"
"$CXX" -std=c++20 -Wall -Wextra -Werror -O2 \
  "$DIR/test_photoframe.cpp" \
  "$ROOT/src/apps_custom/photoframe/PhotoFrameCore.cpp" \
  -o "$OUT"

"$OUT"
rm -f "$OUT"
