#!/usr/bin/env bash
# Renders every UI screen on the host with the real firmware UI code
# (ui_screens.cpp, ui_gfx.cpp, hal/canvas.cpp) and a fake LCD, then builds
# a contact sheet. Usage: tools/ui_preview/run.sh [output_dir]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:-$ROOT/.pio/ui_preview}"
mkdir -p "$OUT"
g++ -std=c++17 -O1 -Wall -Wno-unused-function -DOUTDIR="\"$OUT\"" \
    -I"$ROOT/tools/ui_preview/mock" -I"$ROOT/src" -I"$ROOT/include" \
    "$ROOT/tools/ui_preview/ui_preview.cpp" \
    "$ROOT/src/ui_screens.cpp" "$ROOT/src/ui_gfx.cpp" "$ROOT/src/hal/canvas.cpp" \
    "$ROOT/src/settings.cpp" "$ROOT/src/notice.cpp" "$ROOT/src/tg_directory.cpp" \
    -o "$OUT/ui_preview"
"$OUT/ui_preview" 2>/dev/null
python3 "$ROOT/tools/ui_preview/make_sheet.py" "$OUT" "$OUT/ui_preview.png"
echo "Contact sheet: $OUT/ui_preview.png"
