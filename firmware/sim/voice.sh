#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "Usage: sh firmware/sim/voice.sh /path/to/esp32s31_rev0_rom.elf" >&2
    exit 2
fi

rom=$1
case "$rom" in
    /*) ;;
    *) rom="$PWD/$rom" ;;
esac

cd "$(dirname "$0")/.."
build=build/sim
port=8773
relay=
profile=$(python3 sim/saved_profile.py "$build" Lagoon)
cat >"$build/voice-input.txt" <<'EOF'
0 waituart0 6 aerocub: ready:
0 waituart0 4 aerocub_io: voice: relay connected
0 press ai 2300
4.9 uart0 ?
EOF
esp32sim-s31 --board mosaico --boot rom --rom "$rom" \
    --bootloader "$build/bootloader/bootloader.bin" \
    --ptable "$build/partition_table/partition-table.bin" \
    --app "$build/aerocub.bin" --flash-at "$profile" --console uart0 --no-dump \
    --web "$port" --web-dir "$build" --max-seconds 11 \
    --script "$build/voice-input.txt" --mic-wav sim/where-are-you.wav \
    --tft-png "$build/voice-screen.png" >"$build/voice.log" 2>&1 &
emulator=$!
trap 'if [ -n "$relay" ]; then kill "$relay" 2>/dev/null || :; fi; kill "$emulator" 2>/dev/null || :' EXIT
for attempt in 1 2 3 4 5 6 7 8 9 10; do
    if grep -Fq 'board UI:' "$build/voice.log"; then break; fi
    sleep 1
done
"${AEROCUB_VOICE_PYTHON:-python3}" ../server/voice.py --emulator "$port" >"$build/voice-relay.log" 2>&1 &
relay=$!
if ! wait "$emulator" || ! wait "$relay" ||
    ! grep -Eq 'Voice intent L \(1[01][0-9] audio packets\)' "$build/voice-relay.log" ||
    ! grep -Fq "aerocub: voice: reply I'm in Lagoon." "$build/voice.log" ||
    ! awk '/aerocub: voice: reply/ { replied = 1 }
           /aerocub: budget: lvgl_stack=/ && replied { measured = 1 }
           END { exit !measured }' "$build/voice.log" ||
    grep -Eqi 'Draw bitmap failed|Guru Meditation Error|stack overflow|CORRUPT HEAP' "$build/voice.log" ||
    ! grep -Fxq "[emu] wrote $build/voice-screen.png" "$build/voice.log" ||
    [ ! -s "$build/voice-screen.png" ]; then
    cat "$build/voice-relay.log" >&2
    sed '/^@A/d' "$build/voice.log" >&2
    exit 1
fi

echo "Recorded speech reached the recognizer and the pet answered in its Lagoon thought bubble."
