#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "Usage: sh firmware/sim/customize.sh /path/to/esp32s31_rev0_rom.elf" >&2
    exit 2
fi
rom=$1
case "$rom" in
    /*) ;;
    *) rom="$PWD/$rom" ;;
esac

cd "$(dirname "$0")/.."
build=build/sim
log=$build/customize.log
python3 - >"$build/customize-input.txt" <<'PY'
def tap(time, x, y):
    print(f'{time:.3f} touch {x} {y} 1')
    print(f'{time + 0.11:.3f} touch {x} {y} 0')


tap(1.85, 389, 59)
tap(2.10, 295, 442)  # Lilac
for time, category, option in [
    (2.35, (75, 332), 240), (2.75, (185, 332), 385), (3.15, (295, 332), 240),
    (3.55, (405, 332), 385), (3.95, (93, 381), 240), (4.35, (240, 381), 385),
]:
    tap(time, *category)
    tap(time + 0.20, option, 442)

tap(4.75, 420, 179)
for i in range(10):
    print(f'{5 + i * 0.035:.3f} touch {220 + i * 12} 181 1')
print('5.38 touch 328 181 0')
print('5.50 uart0 ?')
tap(5.80, 410, 40)

tap(6.15, 389, 59)
tap(6.40, 405, 442)
tap(6.70, 70, 40)
tap(7.00, 389, 59)
tap(7.25, 75, 442)
print('7.55 press boot 180')
tap(8.15, 389, 59)
tap(8.45, 410, 40)
print('8.90 uart0 ?')

tap(9.10, 91, 59)
tap(9.35, 117, 121)
tap(10.00, 389, 59)
tap(10.55, 70, 40)
tap(13.80, 91, 59)
tap(14.05, 240, 121)
PY

if ! sh sim/run.sh "$rom" --script "$build/customize-input.txt" --max-seconds 18 \
    --tft-png "$build/customize-screen.png" >"$log" 2>&1; then
    tail -n 70 "$log" >&2
    exit 1
fi

python3 - "$log" <<'PY'
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text()
expected = 'applied eyes=1 mouth=2 body=1 arms=2 hands=1 feet=2 color=2'
editor = re.findall(r'aerocub: customize: (.*)', log)
if editor != ['opened', expected, 'opened', 'cancelled', 'opened', 'cancelled',
              'opened', expected, 'opened', 'cancelled']:
    raise SystemExit(f'Unexpected customization events {editor}. See {sys.argv[1]}.')
if re.findall(r'aerocub: color: (.*)', log) != ['Lilac']:
    raise SystemExit('Only the applied color should become the enclosure color.')
if re.findall(r'aerocub: enclosure: (.*)', log) != ['Meadow', 'Lagoon']:
    raise SystemExit('BOOT should discard the draft and switch to Lagoon.')
if not re.search(r'care: feed hunger=0 ', log) or not re.search(r'care: play hunger=0 ', log):
    raise SystemExit('The customized pet did not complete Feed and Play.')
if re.search(r'Draw bitmap failed|Guru Meditation Error|stack overflow|CORRUPT HEAP|roam: guided', log, re.I):
    raise SystemExit(f'Unexpected firmware error or leaked touch in {sys.argv[1]}.')
print('Appearance choices, Apply, Cancel, BOOT, feeding, and play passed.')
PY
