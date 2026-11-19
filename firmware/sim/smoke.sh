#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "Usage: sh firmware/sim/smoke.sh /path/to/esp32s31_rev0_rom.elf" >&2
    exit 2
fi

rom=$1
case "$rom" in
    /*) ;;
    *) rom="$PWD/$rom" ;;
esac

cd "$(dirname "$0")/.."
build=build/sim
log=$build/smoke.log
if ! sh sim/run.sh "$rom" --script sim/touch.txt --max-seconds 37.2 \
    --i2s-tone 0:900:0.25 --wav "$build/audio.wav" \
    --tft-png "$build/screen.png" >"$log" 2>&1; then
    cat "$log" >&2
    exit 1
fi

events=$(sed -nE 's/^.* aerocub: ((ready|touch):.*)$/\1/p' "$log" | tr -d '\r')
places=$(sed -nE 's/^.* aerocub: enclosure: (.*)$/\1/p' "$log" | tr -d '\r')
care=$(sed -nE 's/^.* aerocub: care: (.*) energy=[0-9]+.*$/\1/p' "$log")
ball=$(sed -nE 's/^.* aerocub: play: (.*)$/\1/p' "$log" | tr -d '\r')
if [ "$events" != 'ready: enclosure touch enabled
touch: happy
touch: curious' ] ||
    [ "$places" != 'Meadow
Lagoon
Glasshouse
Meadow
Lagoon' ] ||
    [ "$care" != 'feed hunger=0 happiness=75 bond=0 cleanliness=100
play hunger=0 happiness=87 bond=4 cleanliness=85
play hunger=0 happiness=99 bond=8 cleanliness=70
clean hunger=0 happiness=99 bond=8 cleanliness=100' ] ||
    [ "$ball" != 'ball ready 261,346
tap 261,325
ball ready 261,346' ] ||
    ! awk '/aerocub: care: feed / { before = substr($NF, 8) + 0 }
           /aerocub: care: play / {
               energy = substr($NF, 8) + 0
               if (before > energy) spent++
               before = energy
           }
           END { exit spent != 2 }' "$log" ||
    ! grep -Fq 'aerocub: roam: exploring ' "$log" ||
    ! grep -Fq 'aerocub: roam: guided 295,350' "$log" ||
    ! grep -Fq 'aerocub: roam: reached 295,350' "$log" ||
    ! grep -Fq 'aerocub: roam: feed ' "$log" ||
    ! awk '{ sub(/\r$/, "") }
           /aerocub: enclosure: Lagoon$/ { lagoon = 1 }
           /aerocub: enclosure: Glasshouse$/ { lagoon = 0 }
           lagoon && /aerocub: roam: exploring / { destination = $NF }
           lagoon && /aerocub: roam: reached / { reached = $NF }
           lagoon && /aerocub: rest: sitting / && $NF == destination && $NF == reached { sat = 1 }
           lagoon && sat && /aerocub: rest: energy / { restored = 1 }
           lagoon && /aerocub: roam: (guided|dash|inspect) / { manual = 1 }
           END { exit !(sat && restored && !manual) }' "$log" ||
    ! grep -Fq 'aerocub: roam: dash 310,361' "$log" ||
    ! awk '/\[script\] t=19\.700s/ { sustained = 1 }
           /aerocub: attention: wave\r?$/ { if (!sustained) exit 1; waves++ }
           END { exit waves != 1 }' "$log" ||
    ! grep -Fq 'aerocub: attention: wave ended' "$log" ||
    ! grep -Fq 'aerocub: button: AI' "$log" ||
    ! grep -Fq 'aerocub: button: BOOT' "$log" ||
    ! grep -Fq 'aerocub: color: Lilac' "$log" ||
    ! grep -Eq 'aerocub_io: audio: microphone peak [1-9][0-9]{3,}' "$log" ||
    ! grep -Fq 'aerocub_io: audio: speaker playback' "$log" ||
    ! grep -Fq '[emu] mosaico: motor off, 1 starts,' "$log" ||
    ! grep -Eq '^\[emu\] mosaico: CO5300 [1-9][0-9]* RAMWR, [1-9][0-9]* pixels;' "$log" ||
    grep -Eqi 'Draw bitmap failed|Guru Meditation Error|stack overflow|CORRUPT HEAP' "$log" ||
    ! grep -Fxq "[emu] wrote $build/screen.png" "$log" ||
    [ ! -s "$build/screen.png" ]; then
    cat "$log" >&2
    exit 1
fi

python3 - "$build/audio.wav" <<'PY'
import sys
import wave

with wave.open(sys.argv[1], "rb") as audio:
    samples = audio.readframes(audio.getnframes())
    if not any(samples):
        raise SystemExit("Speaker capture is silent")
PY

printf '%s\n' "$events" 'Touch, care buttons, beach-ball turns, roaming, pet colors, simulated gaze, hardware buttons, motor, and audio passed.' \
    "Captures saved to $build/screen.png and $build/audio.wav"
