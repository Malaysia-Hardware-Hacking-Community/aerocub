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
cat >"$build/visits-input.txt" <<'EOF'
2.0 uart0 ^
2.1 touch 220 274 1
2.25 touch 220 274 0
2.6 uart0 [
2.95 uart0 ^
3.1 touch 220 274 1
3.25 touch 220 274 0
3.55 uart0 ]
3.9 uart0 ^
4.3 uart0 [
4.7 uart0 ^
5.2 uart0 ]
EOF

if ! AEROCUB_SIM_BUILD=$build sh sim/run.sh "$rom" --script "$build/visits-input.txt" \
    --max-seconds 5.6 --tft-png "$build/visits-screen.png" >"$log" 2>&1; then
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
