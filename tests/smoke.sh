#!/bin/sh
# Copyright (c) 2026 Andrew Christison. GPL version 3 or later, see COPYING.
# usage: tests/smoke.sh PATH-TO-PROGRAM
# Plays tests/smoke.txt headless, checks that the game saved, then
# starts it again and checks that the save loads.
set -e
prog="$1"
here=$(cd "$(dirname "$0")" && pwd)
out="$PWD/smoke-out"
rm -rf "$out"; mkdir -p "$out/home"
cd "$out"
# on Windows (MSYS2) the program wants Windows-style paths
if command -v cygpath >/dev/null 2>&1; then
  here=$(cygpath -m "$here"); out=$(cygpath -m "$out")
fi
SDL_VIDEODRIVER=dummy MACMORIA_SCRIPT="$here/smoke.txt" \
  MACMORIA_HOME="$out/home" "$prog" -n
test -s "$out/home/moria-save" || { echo "FAIL: no save file"; exit 1; }
test -s "$out/shot-2-town.pgm" || { echo "FAIL: no screenshot"; exit 1; }
# start again without -n: the saved character must load
SDL_VIDEODRIVER=dummy MACMORIA_TRACE=1 MACMORIA_SCRIPT="$here/reload.txt" \
  MACMORIA_HOME="$out/home" "$prog" 2>"$out/reload-trace.txt"
test -s "$out/shot-5-reload.pgm" || { echo "FAIL: saved game did not load"; exit 1; }
# the game must be back in the town, waiting for a command (cx=0)
grep -q "cx=0 .*Town level" "$out/reload-trace.txt" ||
  { echo "FAIL: saved game did not load:"; cat "$out/reload-trace.txt"; exit 1; }
# the map view follows the window size
SDL_VIDEODRIVER=dummy MACMORIA_TRACE=1 MACMORIA_SCRIPT="$here/resize.txt" \
  MACMORIA_HOME="$out/home" "$prog" 2>"$out/resize-trace.txt"
grep -q "cx=0 .*Town level" "$out/resize-trace.txt" ||
  { echo "FAIL: resize run: saved game did not load:"; cat "$out/resize-trace.txt"; exit 1; }
size() { sed -n 2p "$1"; }
# the M map: clicking a shop door on it walks there
SDL_VIDEODRIVER=dummy MACMORIA_TRACE=1 MACMORIA_SCRIPT="$here/levelmap.txt" \
  MACMORIA_HOME="$out/home" "$prog" 2>"$out/levelmap-trace.txt"
grep -q "^\[walk\]" "$out/levelmap-trace.txt" ||
  { echo "FAIL: a click on the M map did not start a walk:"; cat "$out/levelmap-trace.txt"; exit 1; }
grep "^\[walk\]" "$out/levelmap-trace.txt"
test "$(size "$out/shot-10-classic.pgm")" = "1024 880" || { echo "FAIL: classic canvas is $(size "$out/shot-10-classic.pgm")"; exit 1; }
test "$(size "$out/shot-11-wide.pgm")" = "1856 976" || { echo "FAIL: wide canvas is $(size "$out/shot-11-wide.pgm")"; exit 1; }
test "$(size "$out/shot-12-back.pgm")" = "1024 880" || { echo "FAIL: canvas did not shrink back"; exit 1; }
test "$(size "$out/shot-12a-4k.pgm")" = "1920 976" || { echo "FAIL: 4K canvas is $(size "$out/shot-12a-4k.pgm")"; exit 1; }
test "$(size "$out/shot-12b-zoomout.pgm")" = "2368 976" || { echo "FAIL: zoomed-out canvas is $(size "$out/shot-12b-zoomout.pgm")"; exit 1; }
test "$(size "$out/shot-12c-zoomreset.pgm")" = "1920 976" || { echo "FAIL: zoom reset canvas is $(size "$out/shot-12c-zoomreset.pgm")"; exit 1; }
test "$(size "$out/shot-12d-tile48.pgm")" = "1888 1040" || { echo "FAIL: 48-pixel tile canvas is $(size "$out/shot-12d-tile48.pgm")"; exit 1; }
test "$(size "$out/shot-12e-tile64.pgm")" = "1920 1040" || { echo "FAIL: 64-pixel tile canvas is $(size "$out/shot-12e-tile64.pgm")"; exit 1; }
test "$(grep -c "^\[walk\]" "$out/resize-trace.txt")" = 2 ||
  { echo "FAIL: a click with 64-pixel tiles did not walk:"; grep "^\[walk\]" "$out/resize-trace.txt"; exit 1; }
grep -q "^\[settings\] tint green, tile 64" "$out/resize-trace.txt" ||
  { echo "FAIL: F9 did not change the phosphor:"; grep "^\[settings\]" "$out/resize-trace.txt"; exit 1; }
test "$(tr -d '\r' <"$out/home/settings" | tr '\n' ' ')" = "tint green tile 48 zoomout 0 look hd welcomed 0 " ||
  { echo "FAIL: settings not kept:"; cat "$out/home/settings"; exit 1; }
rm -f "$out/home/settings"	# the later runs start from the defaults
# the biggest map view, 66 x 22: a new character, clicks and toolbar
mkdir -p "$out/big"
SDL_VIDEODRIVER=dummy MACMORIA_MAP=66x22 MACMORIA_SCRIPT="$here/bigmap.txt" \
  MACMORIA_HOME="$out/big" "$prog" -n
test -s "$out/big/moria-save" || { echo "FAIL: big map: no save file"; exit 1; }
test "$(size "$out/shot-9-bigstairs.pgm")" = "2368 976" || { echo "FAIL: big canvas is $(size "$out/shot-9-bigstairs.pgm")"; exit 1; }
# leaving an item, the Rest menu, the wheel, the character sheet
mkdir -p "$out/feat"
SDL_VIDEODRIVER=dummy MACMORIA_TRACE=1 MACMORIA_SCRIPT="$here/features.txt" \
  MACMORIA_HOME="$out/feat" "$prog" -n 2>"$out/features-trace.txt"
for want in "menu 1: (Step here, leave the item|Walk here, pick nothing up)" "menu 1: 10 turns" \
    "cx=5 .*File name"; do
  grep -Eq "$want" "$out/features-trace.txt" ||
    { echo "FAIL: features: no \"$want\":"; cat "$out/features-trace.txt"; exit 1; }
done
# a Mage learns and casts a spell, all by mouse
mkdir -p "$out/mage"
SDL_VIDEODRIVER=dummy MACMORIA_TRACE=1 MACMORIA_SCRIPT="$here/spells.txt" \
  MACMORIA_HOME="$out/mage" "$prog" -n 2>"$out/spells-trace.txt"
# (a level-1 mage fails about one cast in four: that counts as cast)
for want in "Learn which spell" "Cast which spell" \
    "cx=3 .*Which direction|failed to get the spell off"; do
  grep -Eq "$want" "$out/spells-trace.txt" ||
    { echo "FAIL: spells: no \"$want\":"; cat "$out/spells-trace.txt"; exit 1; }
done
# friendlier controls: the quick guide, clicking an item to use it, the
# item list opening by itself, and Down > walking to the stairs
mkdir -p "$out/ux"
SDL_VIDEODRIVER=dummy MACMORIA_WELCOME=1 MACMORIA_TRACE=1 \
  MACMORIA_SCRIPT="$here/ux.txt" MACMORIA_HOME="$out/ux" "$prog" -n \
  2>"$out/ux-trace.txt"
# (townspeople can stop the walk to the stairs: that still counts)
for want in "menu 0: Eat" "You have 4 Rations of Food" \
    "cx=4 page=1\] \(Items a-a, 0-9, ESC to exit\) Eat what" \
    "^\[walk\] stop at .*(arrived|Stopped)"; do
  grep -Eq "$want" "$out/ux-trace.txt" ||
    { echo "FAIL: ux: no \"$want\":"; cat "$out/ux-trace.txt"; exit 1; }
done
grep -q "^welcomed 1" "$out/ux/settings" ||
  { echo "FAIL: ux: the quick guide was not marked as seen"; exit 1; }
echo "smoke test passed: $(ls "$out"/*.pgm | wc -l) screenshots, save file written"
