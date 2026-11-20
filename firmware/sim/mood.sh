#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "Usage: sh firmware/sim/mood.sh /path/to/esp32s31_rev0_rom.elf" >&2
    exit 2
fi
rom=$1
case "$rom" in
    /*) ;;
    *) rom="$PWD/$rom" ;;
esac

cd "$(dirname "$0")/.."
build=build/sim
log=$build/mood.log
python3 - >"$build/mood-input.txt" <<'PY'
def tap(time, x, y):
    print(f'{time:.3f} touch {x} {y} 1')
    print(f'{time + 0.10:.3f} touch {x} {y} 0')


def burst(time, x, y, count=3):
    for i in range(count):
        tap(time + 0.16 * i, x, y)


# The first burst has extra taps. Switch habitats to keep the pet in reach for later bursts.
burst(1.68, 220, 274, 5)
burst(2.99, 220, 274)
for time, tab, pet in [(3.55, 224, (261, 278)), (4.43, 103, (220, 274)),
                       (5.31, 224, (261, 278)), (6.19, 103, (220, 274))]:
    tap(time, tab, 409)
    burst(time + 0.30, *pet)

# Let the pet finish its first walk and rest at low happiness before playing.
for time in (14.90, 18.30, 19.80):
    tap(time, 91, 59)
    tap(time + 0.30, 240, 121)
PY

if ! sh sim/run.sh "$rom" --script "$build/mood-input.txt" --max-seconds 24.2 >"$log" 2>&1; then
    cat "$log" >&2
    exit 1
fi

python3 - "$log" <<'PY'
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text()
anger = [int(value) for value in re.findall(r'touch: angry happiness=(\d+)', log)]
rallies = [int(value) for value in re.findall(r'care: play hunger=\d+ happiness=(\d+)', log)]
if anger != [67, 59, 51, 43, 35, 27] or rallies != [39, 47]:
    raise SystemExit(f'Unexpected mood scores. Tap bursts {anger}. Rally returns {rallies}. See {sys.argv[1]}.')
rest = re.search(r'rest: sitting (\d+),(\d+).*?rest: energy (\d+)', log, re.S)
if not rest:
    raise SystemExit('The pet did not complete a rest.')
x, y, energy = map(int, rest.groups())
distance = max(abs(x - 220), abs(y - 308))
if energy != 76 - distance // 30 - 1 + 18:
    raise SystemExit(f'Unexpected energy {energy} after a low-mood rest.')
if re.search(r'Draw bitmap failed|Guru Meditation Error|stack overflow|CORRUPT HEAP', log, re.I):
    raise SystemExit(f'Firmware error in {sys.argv[1]}')
print('Tap-burst penalties, low-mood rest, rally disappointment, and play recovery passed.')
PY
