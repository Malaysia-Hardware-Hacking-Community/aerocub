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
profile=$(python3 sim/saved_profile.py "$build" Meadow)
python3 - >"$build/customize-input.txt" <<'PY'
print('0 waituart0 6 aerocub: ready:')


def command(time, action):
    print(f'{time - 1.88:.3f} {action}')


def tap(time, x, y):
    command(time, f'touch {x} {y} 1')
    command(time + 0.11, f'touch {x} {y} 0')


tap(2.04, 389, 59)
tap(2.23, 295, 442)  # Lilac
for time, category, option in [
    (2.42, (75, 286), 240), (2.75, (185, 286), 385), (3.15, (295, 286), 240),
    (3.55, (405, 286), 385), (3.95, (93, 336), 240), (4.35, (240, 336), 385),
]:
    tap(time, *category)
    tap(time + 0.20, option, 442)

tap(4.75, 350, 389)  # Color mode for the selected Feet category.
tap(4.95, 152, 442)  # Aqua
for time, category, color in [
    (5.15, (75, 286), 328), (5.55, (185, 286), 416), (5.95, (295, 286), 240),
    (6.35, (405, 286), 328), (6.75, (93, 336), 416),
]:
    tap(time, *category)
    tap(time + 0.20, color, 442)

tap(7.15, 420, 157)
for i in range(10):
    command(7.4 + i * 0.035, f'touch {220 + i * 12} 157 1')
command(7.78, 'touch 328 157 0')
command(7.95, 'uart0 ?')
tap(8.25, 410, 40)

tap(8.60, 389, 59)
tap(8.85, 405, 442)
tap(9.15, 70, 40)
tap(9.45, 389, 59)
tap(9.70, 75, 442)
command(10.00, 'press boot 180')
tap(10.60, 389, 59)
tap(10.87, 405, 442)  # Peach Base, preserving the other overrides.
tap(11.12, 240, 336)
tap(11.33, 350, 389)
tap(11.55, 64, 442)  # Default Feet.
tap(11.80, 410, 40)
command(12.15, 'uart0 ?')

tap(12.40, 91, 59)
tap(12.65, 117, 121)
tap(13.30, 389, 59)
tap(13.85, 70, 40)
tap(17.10, 91, 59)
tap(17.35, 240, 121)
PY

if ! sh sim/run.sh "$rom" --flash-at "$profile" --script "$build/customize-input.txt" --max-seconds 24.3 \
    --tft-png "$build/customize-screen.png" >"$log" 2>&1; then
    tail -n 70 "$log" >&2
    exit 1
fi

python3 - "$log" <<'PY'
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text()
expected = 'applied eyes=1 mouth=2 body=1 arms=2 hands=1 feet=2 color='
editor = re.findall(r'aerocub: customize: (.*)', log)
if editor != ['opened', expected + '2', 'opened', 'cancelled', 'opened', 'cancelled',
              'opened', expected + '3', 'opened', 'cancelled']:
    raise SystemExit(f'Unexpected customization events {editor}. See {sys.argv[1]}.')
colors = re.findall(r'aerocub: part colors: (.*)', log)
expected_tints = 'eyes=3 mouth=4 body=2 arms=3 hands=4 feet='
if colors != [expected_tints + '1', expected_tints + '0']:
    raise SystemExit(f'Unexpected part colors {colors}. See {sys.argv[1]}.')
if re.findall(r'aerocub: color: (.*)', log) != ['Lilac', 'Peach']:
    raise SystemExit('Only applied base colors should update the pet.')
if re.findall(r'aerocub: enclosure: (.*)', log) != ['Meadow'] or 'aerocub: button: BOOT' not in log:
    raise SystemExit('BOOT should discard the draft and keep the pet in Meadow.')
if not re.search(r'care: feed hunger=0 ', log) or not re.search(r'care: play hunger=0 ', log):
    raise SystemExit('The customized pet did not complete Feed and Play.')
if re.search(r'Draw bitmap failed|Guru Meditation Error|stack overflow|CORRUPT HEAP|roam: guided', log, re.I):
    raise SystemExit(f'Unexpected firmware error or leaked touch in {sys.argv[1]}.')
print('Part styles and colors, Base, Default, Apply, Cancel, BOOT, feeding, and play passed.')
PY
