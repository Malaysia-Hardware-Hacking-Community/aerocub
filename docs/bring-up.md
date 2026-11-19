# Board bring-up and emulation

The firmware boots into Meadow. Use the bottom tabs to switch between **Meadow**, **Lagoon**, and **Glasshouse**. The 3D pet walks and explores on its own.

- Tap the pet to see a thought based on its mood or energy.
- Tap open ground to send it there. Double-tap the same spot for a dash.
- Tap **Color** and choose **Aqua**, **Mint**, **Lilac**, or **Peach**. The color follows the pet across enclosures for the session.
- Open **Care** to drop golden dew, start a beach-ball rally, or clean the pet. Tap the ball when the pet rolls it back to you. The menu shows hunger, happiness, and cleanliness.
- Let the pet explore on its own. It picks a spot on the floor, sits there for a few seconds, then stands up and resumes exploring.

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

New configurations use ESP-IDF's **Optimize for performance (-O2)** level. If you reuse a hardware or simulator `sdkconfig`, select it under **Compiler options → Optimization Level** in that build's menuconfig.

Connect the ESP-Mosaico with a USB data cable. Replace `PORT` with its serial device, such as the `/dev/cu.usbmodem…` entry on macOS.

```sh
idf.py --preview -p PORT flash monitor
```

After cold boot, check each enclosure, walking, petting, and autonomous sitting. Press BOOT to switch enclosures. With the voice relay disconnected, press AI to record a quarter-second microphone sample, play it back, and pulse the motor. A quiet mic produces a short chirp. The serial message `ready: display only` means the display initialized without a registered touch device. Check the preceding BSP logs.

## Talk to the pet

The board captures speech while you hold **AI**, up to four seconds. The pet answers in its thought bubble using its current state. Hold **AI** while saying “How are you?”, “Are you hungry?”, “What do you need?”, “Do you want to play?”, “Are you tired?”, “Are you clean?”, or “Where are you?”. Release it to see the reply.

### Recognize commands on the board

Build the optional ESP-SR configuration and flash it with ESP-IDF. The full flash writes the partition table and the MultiNet7 model image. Run these commands from `firmware/` with the toolchain active.

```sh
idf.py --preview -B build/voice -D AEROCUB_LOCAL_VOICE=ON build
idf.py --preview -B build/voice -D AEROCUB_LOCAL_VOICE=ON -p PORT flash monitor
```

Wait for `Offline voice ready` before pressing **AI**. With the USB relay stopped, switch to Lagoon and ask “Where are you?” to check that the reply follows the current enclosure. The device reports minimum free internal RAM and PSRAM, plus audio-task stack headroom, after each turn. A connected USB voice relay takes priority while it is running.

This build reserves 2.5 MiB for the app and 3 MiB for the model image. The pinned esp32sim release runs the USB relay tests in CI. Testing the complete offline path through the microphone, recognizer, and LCD requires a physical board. [ESP-SR model loading](https://docs.espressif.com/projects/esp-sr/en/latest/esp32s31/flash_model/README.html)

### Use the USB voice relay

A computer connected by USB can recognize English speech with PocketSphinx and return the question’s topic. The relay processes audio locally and discards each clip.

From the repository root, install the relay in a Python 3.12 environment and start it with the same USB device used to flash the board. Close the serial monitor before starting the relay.

```sh
python3.12 -m venv ~/aerocub-voice-env
. ~/aerocub-voice-env/bin/activate
python -m pip install --no-deps -r server/voice-requirements.txt
python server/voice.py --serial PORT
```

If you're reusing an older hardware `sdkconfig`, select **USB Serial/JTAG Controller** under **Component config → ESP-STDIO → Channel for console output**, then rebuild and flash. The simulator uses its UART console.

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

The simulator uses the same application and BSP with a separate output directory. Both builds use partial screen updates that fit the pinned BSP's SPI transfer limit. The simulator build adjusts the first pixel of a transfer when its color would be read as a display command by esp32sim v0.4.0. The smoke test checks touch, all three care actions, roaming, pet color changes, gaze-gated waving, both board buttons, the motor, and the mic-to-speaker path. It saves `build/sim/screen.png`, `build/sim/audio.wav`, and `build/sim/smoke.log`.

For manual interaction, open [esp32sim in a browser](https://mikroverk.github.io/esp32sim/), configure an ESP-Mosaico machine, and select `build/sim/bootloader/bootloader.bin`, `build/sim/partition_table/partition-table.bin`, and `build/sim/aerocub.bin` for the bootloader, partition table, and app. Boot the machine and click the pet or the meadow.

If you have the [esp32sim source checkout](https://github.com/mikroverk/esp32sim/tree/v0.4.0), you can also run the interactive emulator locally. From `firmware/`, use its `web` directory and open `http://127.0.0.1:8080` while the command runs.

```sh
sh sim/run.sh /path/to/roms/esp32s31_rev0_rom.elf \
  --web 8080 --web-dir /path/to/esp32sim/web --i2s-tone 0:900:0.25
```

The local runner shows the Mosaico's rounded-square display. Click **Enable audio** to hear playback or **Mute audio** to turn it off. Press the emulated **AI button** to run the check. The command feeds a continuous test tone into the simulated mic. Use `--mic-wav /path/to/input.wav` in place of `--i2s-tone 0:900:0.25` to feed a recording. Press **Boot key** to cycle enclosures and **Restart** to reboot into Meadow. Use `sim/touch.txt` for examples of timed touch, key presses, and UART input. [esp32sim CLI reference](https://github.com/mikroverk/esp32sim/blob/v0.4.0/docs/cli.md)

To test the thought bubble over voice, start the runner with `--mic-wav sim/where-are-you.wav` in place of the tone, then run `python ../server/voice.py --emulator 8080` from `firmware/` in a second terminal. Hold the emulated **AI button** for about two seconds of emulator time. The simulator plays a WAV once per boot. The checked-in English clip was synthesized with Flite's SLT voice. [Flite](https://github.com/festvox/flite/tree/v2.2)

The Mosaico simulator tests gaze using UART0. Each `+` is one fresh sample of direct gaze. Send samples every 200 ms to model sustained eye contact. A `-` sample or loss of fresh samples ends the wave. Live camera testing requires the add-on and a calibrated gaze estimator that calls `aerocub_report_direct_gaze()`. [Attention input](../firmware/main/attention.h)

The emulator models the board revision used by the [esp32sim Mosaico reference](https://github.com/mikroverk/esp32sim/tree/v0.4.0/examples/mosaico-demo). Check the physical board for its revision, boot behavior, and touch alignment before taking the firmware to the demo.

## Emulator latency

In esp32sim v0.4.0, 24 Care menu toggles measured the time from touch release to the first frame showing the change. The emulator clock advances in 20 ms steps in this test. The local WebSocket measurement includes the time the emulator takes to produce and deliver the frame.

| Measurement | Before | After |
|---|---:|---:|
| Emulated touch-to-display, p95 | 80 ms | 60 ms |
| Local WebSocket, p95 | 608 ms | 346 ms |
| Profiled instructions over 13 emulated seconds | 1.69 billion | 997 million |

The performance build leaves 22% of the app partition free. Touch and display timing on the physical board still needs measurement.

## Continuous integration

GitHub Actions builds both firmware variants with compiler caching and runs the simulator checks on pull requests and pushes to `main`. It gates 24 Care toggles at 60 ms p95 in emulated time and caps CPU work at 1.05 billion profiled instructions over 13 emulated seconds. Browser wall-clock timing varies with the host, so the latency gate uses the emulator clock.

Each build has a 1,200 KiB app image budget and a 248 KiB static DIRAM budget. CI runs the original smoke test and a voice turn that feeds recorded speech to the simulated mic, releases **AI**, and checks the pet's response in Lagoon. Both runs check headroom for the internal heap, PSRAM, the largest DMA-capable block, and the main, LVGL, and audio task stacks. The workflow uploads emulator logs, budget measurements, and screenshots.

After building both variants, run the same checks locally from `firmware/` with Node.js 22+ and the ESP-IDF environment active.

```sh
rom=/path/to/roms/esp32s31_rev0_rom.elf
node sim/latency.mjs "$rom"
sh sim/smoke.sh "$rom"
python sim/check_budgets.py
```

With the relay dependencies installed in the same Python environment, run `sh sim/voice.sh "$rom"` and `python sim/check_budgets.py --voice` to include the voice check.
