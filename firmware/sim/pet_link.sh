#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "Usage: sh firmware/sim/pet_link.sh /path/to/esp32s31_rev0_rom.elf" >&2
    exit 2
fi
rom=$1
case "$rom" in
    /*) ;;
    *) rom="$PWD/$rom" ;;
esac

cd "$(dirname "$0")/.."
build=build/link-sim
log=$build/visits.log
profile=$(python3 sim/saved_profile.py "$build" Meadow)
cat >"$build/visits-input.txt" <<'EOF'
0 waituart0 6 aerocub: ready:
0.12 uart0 ^
0.28 touch 220 274 1
0.43 touch 220 274 0
0.62 uart0 [
0.97 uart0 ^
1.12 touch 220 274 1
1.27 touch 220 274 0
1.57 uart0 ]
1.92 uart0 ^
2.32 uart0 [
2.72 uart0 ^
3.22 uart0 ]
EOF

if ! AEROCUB_SIM_BUILD=$build sh sim/run.sh "$rom" --flash-at "$profile" --script "$build/visits-input.txt" \
    --max-seconds 8.5 --tft-png "$build/visits-screen.png" >"$log" 2>&1; then
    cat "$log" >&2
    exit 1
fi
events=$(sed -nE 's/^.* aerocub: neighbor: (.*)$/\1/p' "$log" | tr -d '\r')
if [ "$events" != 'joined
greeted
sent
left
joined
greeted
left' ] ||
    [ "$(grep -Fc 'pet_link: mock neighbor received greeting' "$log")" -ne 1 ] ||
    grep -Eqi 'Draw bitmap failed|Guru Meditation Error|stack overflow|CORRUPT HEAP' "$log" ||
    [ ! -s "$build/visits-screen.png" ]; then
    cat "$log" >&2
    exit 1
fi
echo 'Dock, send and receive a greeting, separate, and dock again passed.'
