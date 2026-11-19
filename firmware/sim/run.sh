#!/bin/sh
set -eu

if [ "$#" -lt 1 ]; then
    echo "Usage: sh firmware/sim/run.sh /path/to/esp32s31_rev0_rom.elf [esp32sim options]" >&2
    exit 2
fi

rom=$1
shift
sim=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
build=${AEROCUB_SIM_BUILD:-"$sim/../build/sim"}
set -- esp32sim-s31 --board mosaico --boot rom --rom "$rom" \
    --bootloader "$build/bootloader/bootloader.bin" \
    --ptable "$build/partition_table/partition-table.bin" \
    --app "$build/aerocub.bin" --console uart0 --no-dump "$@"
for arg do
    if [ "$arg" = --web ]; then
        exec python3 "$sim/web.py" "$@"
    fi
done
exec "$@"
