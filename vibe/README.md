# Aerocub as a Mosaico IDEA (Vibe Mode)

`aerocub/` wraps the existing C firmware in `firmware/main/` as an ESP-Mosaico
IDEA, so the pet installs through Espressif's Vibe Mode instead of `idf.py flash`.
It adds no pet code: `main/idea_main.c` starts the ESP-Iris recovery hooks, then
calls the Aerocub `app_main` (renamed `aerocub_app_main`).

## How Vibe Mode runs code

Vibe Mode has no script interpreter. An IDEA is a native ESP-IDF app packaged as
a `.irisfw` bundle. There are two ways to install one:

- **From a host over USB (ESP-Iris):** `python mosaico.py iris system-update` writes
  the app, partition table and resources. It keeps the bootloader and the
  `vibe_mode` partition. `iris app-update` works only when the device's partition
  table already matches.
- **On the device:** in Vibe Mode, open Download Ideas, enter the IDEA's six-digit
  code, then tap Run. The code comes from the IDEA Center on mosaico.ai, and an
  uploaded IDEA appears there publicly only after Espressif approves it.

Both paths write the `main_app` partition in flash. There is no way to run code
without a flash write.
Sources: [esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe)
`docs/device-modes.md`, `docs/mosaico-cli.md`; https://mosaico.ai/en/guide/install.

## Build and run

You need a checkout of [esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe)
next to this repository, with its `esp-mosaico-utils` and `esp-mosaico-bsp`
submodules, and ESP-IDF 6.2 for `esp32s31`. Aerocub was built with ESP-IDF
`2b10d1278a5`. Vibe pins `7b9cc1ac79f`.

```sh
# from the parent folder that holds aerocub/ and esp-mosaico-vibe/
rsync -a aerocub/vibe/aerocub/ esp-mosaico-vibe/projects/aerocub/
cd esp-mosaico-vibe
python mosaico.py iris system-update --project projects/aerocub
```

`system-update` builds the project and then writes the board's flash. Get the
owner's OK before you run it. To build only, run
`idf.py -C projects/aerocub --preview app`. A full `build` stops because the
bootloader is 0x6350 bytes and only 0x6000 fits. The IDEA keeps the board's
bootloader, so that check does not apply here. If the firmware lives elsewhere,
add `-D AEROCUB_MAIN=/abs/path/to/aerocub/firmware/main`. On 2026-11-28 the app
target built from commit 51f91d5 with ESP-IDF 2b10d1278a5: `aerocub.bin` is
0x177e50 bytes and fits the 0x1c0000 slot. It has not been installed on a board
yet.

To package the IDEA for the IDEA Center (needs a mosaico.ai login):

```sh
python mosaico.py project package --project projects/aerocub --output dist/aerocub.zip
python mosaico.py project validate dist/aerocub.zip --json
```

The voice relay (`server/`) still reads the pet's console over USB Serial/JTAG,
as in the normal firmware.
