# Board bring-up and emulation

The firmware boots into Meadow. Use the bottom tabs to switch between **Meadow**, **Lagoon**, and **Glasshouse**. The 3D pet walks and explores on its own.

- Tap the pet to see a thought based on its mood or energy.
- Tap open ground to send it there. Double-tap the same spot for a dash.
- Tap the daisies, fountain, or orchids in the scene itself. The pet approaches, reaches out, and lowers itself onto its back to admire the landmark.

See the [board guide](../AGENTS.md) for revision and hardware details.

## Install the firmware toolchain

Install Git, Python, CMake, and Ninja with your package manager. Use ESP-IDF 6.2. The pinned Mosaico BSP currently requires that version or newer. The revision below is the one used for this project. Run these commands in a separate development directory. [ESP-IDF 6.2 revision](https://github.com/espressif/esp-idf/commit/2b10d1278a547f5dc92efbe516144b4ae85f80cb)

```sh
git clone --branch release/v6.2 https://github.com/espressif/esp-idf.git
git -C esp-idf checkout 2b10d1278a547f5dc92efbe516144b4ae85f80cb
git -C esp-idf submodule update --init --recursive
./esp-idf/install.sh esp32s31
. ./esp-idf/export.sh
```

## Build and flash

From the Aerocub repository root, build the hardware image. ESP-IDF fetches the BSP and registry dependencies on the first build.

```sh
cd firmware
idf.py --preview build
```

The scene art uses the ESP-IDF large factory app layout. If you are reusing an older hardware `sdkconfig`, choose **Single factory app (large)** under **Partition Table** in `idf.py --preview menuconfig` before building. The full flash command below writes the updated partition table.

Connect the ESP-Mosaico with a USB data cable. Replace `PORT` with its serial device, such as the `/dev/cu.usbmodem…` entry on macOS.

```sh
idf.py --preview -p PORT flash monitor
```

After cold boot, check each enclosure, walking, petting, and landmark interaction. The serial message `ready: display only` means the display initialized without a registered touch device. Check the preceding BSP logs.

## Emulate the board

Download and unpack [esp32sim v0.4.0](https://github.com/mikroverk/esp32sim/releases/tag/v0.4.0) for your platform. Add the directory containing `esp32sim-s31` to `PATH`. The release includes a script that downloads and checksums Espressif's ROM files.

```sh
sh /path/to/esp32sim/tools/fetch-rom-elfs.sh /path/to/roms
```

From `firmware/`, build the simulator image and run the touch script.

```sh
idf.py --preview -B build/sim -D SDKCONFIG=build/sim/sdkconfig \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.sim.defaults' build
sh sim/smoke.sh /path/to/roms/esp32s31_rev0_rom.elf
```

The simulator uses the same 3D model, application, and BSP with an emulator-specific configuration and a separate output directory. Both builds use partial screen updates that fit the pinned BSP's SPI transfer limit. The simulator build adjusts the first pixel of a transfer when its color would be read as a display command by esp32sim v0.4.0. The smoke test checks rendering, both pet taps, autonomous walking, guided movement, enclosure selection, landmark interaction, dashing, and gaze-gated waving. Open `build/sim/screen.png` for the capture or `build/sim/smoke.log` for the serial trace.

For manual interaction, open [esp32sim in a browser](https://mikroverk.github.io/esp32sim/), configure an ESP-Mosaico machine, and select `build/sim/bootloader/bootloader.bin`, `build/sim/partition_table/partition-table.bin`, and `build/sim/aerocub.bin` for the bootloader, partition table, and app. Boot the machine and click the pet or the meadow.

If you have the [esp32sim source checkout](https://github.com/mikroverk/esp32sim/tree/v0.4.0), you can also run the interactive emulator locally. From `firmware/`, use its `web` directory and open `http://127.0.0.1:8080` while the command runs.

```sh
sh sim/run.sh /path/to/roms/esp32s31_rev0_rom.elf \
  --web 8080 --web-dir /path/to/esp32sim/web
```

Use `sim/touch.txt` as a starting point for later tests. The emulator supports timed button presses, a scripted motion sequence, and microphone input from a WAV file. [esp32sim CLI reference](https://github.com/mikroverk/esp32sim/blob/v0.4.0/docs/cli.md)

The simulator-only UART0 input `+` is one fresh sample of direct gaze. Send fresh samples every 200 ms to model sustained eye contact. A `-` sample or loss of fresh samples ends the wave. On the board, the same gesture waits for a calibrated camera gaze estimator to call `aerocub_report_direct_gaze()`. [Attention input](../firmware/main/attention.h)

The emulator models the board revision used by the [esp32sim Mosaico reference](https://github.com/mikroverk/esp32sim/tree/v0.4.0/examples/mosaico-demo). Check the physical board for its revision, boot behavior, and touch alignment before taking the firmware to the demo.
