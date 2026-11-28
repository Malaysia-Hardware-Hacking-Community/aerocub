# Board bring-up and emulation

[Board revisions and hardware](../AGENTS.md) · [Pet controls](../README.md#pet-controls)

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

First-run setup needs the **Custom partition table CSV** option under **Partition Table**. Fresh builds pick it up from the defaults. If you reuse a base hardware or simulator `sdkconfig` set to **Single factory app (large)**, select **Custom partition table CSV** with the filename `partitions.csv` in that build's `menuconfig` before rebuilding. Use the full flash command below to write the new table. Routine reflashes preserve an existing profile.

New configurations use ESP-IDF's **Optimize for performance (-O2)** level. If you reuse a hardware or simulator `sdkconfig`, select it under **Compiler options → Optimization Level** in that build's menuconfig.

Connect the ESP-Mosaico with a USB data cable. Replace `PORT` with its serial device, such as the `/dev/cu.usbmodem…` entry on macOS.

```sh
idf.py --preview -p PORT flash monitor
```

On the first cold boot, create a pet and choose its enclosure. Check walking, petting, autonomous sitting, and whether the name tag follows the pet. Reboot and confirm that the splash leads directly to the same pet and enclosure. With the standard build and the voice relay stopped, press AI to record a quarter-second microphone sample, play it back, and pulse the motor. A quiet mic produces a short chirp. The serial message `ready: display only` means the saved enclosure initialized without a registered touch device. Check the preceding BSP logs.

## Talk to the pet

The board captures speech while you hold **AI**, up to four seconds. The pet answers in its thought bubble using its current state. Hold **AI** while saying “How are you?”, “Are you hungry?”, “What do you need?”, “Do you want to play?”, “Are you tired?”, “Are you clean?”, or “Where are you?”. Release it to see the reply.

### Recognize commands on the board

Build the optional ESP-SR configuration and flash it with ESP-IDF. The full flash writes the partition table and the MultiNet7 model image. Run these commands from `firmware/` with the toolchain active.

```sh
idf.py --preview -B build/voice -D AEROCUB_LOCAL_VOICE=ON build
idf.py --preview -B build/voice -D AEROCUB_LOCAL_VOICE=ON -p PORT flash monitor
```

Wait for `Offline voice ready` before pressing **AI**. With the USB relay stopped, ask “Where are you?” to check that the reply names the pet's saved enclosure. The device reports minimum free internal RAM and PSRAM, plus audio-task stack headroom, after each turn. A connected USB voice relay takes priority while it is running.

This build reserves 2.5 MiB for the app and 3 MiB for the model image. The pinned esp32sim release runs the USB relay tests in CI. Testing the complete offline path through the microphone, recognizer, and LCD requires a physical board. [ESP-SR model loading](https://docs.espressif.com/projects/esp-sr/en/latest/esp32s31/flash_model/README.html)

### Use the USB voice relay

A computer connected by USB can recognize English speech with PocketSphinx and return the question’s topic. The relay processes audio locally and discards each clip.

Install the relay’s Python environment from the repository root. Close the serial monitor, then start the relay with the same USB device used to flash the board. [Relay installation](../README.md#install-the-voice-relay)

```sh
~/aerocub-voice-env-313/bin/python server/voice.py --serial PORT
```

If you're reusing an older hardware `sdkconfig`, select **USB Serial/JTAG Controller** under **Component config → ESP-STDIO → Channel for console output**, then rebuild and flash. The simulator uses its UART console.

### Use the saved Agora agent

Flash the standard firmware. On the laptop, use Python 3.13, Node.js with npm and an Agora CLI account that can access the **Aerocub** project. From the repo root:

```sh
python3.13 -m venv .venv
.venv/bin/python -m pip install -r server/agora-requirements.txt
.venv/bin/python -m playwright install chromium
npm ci --prefix server --ignore-scripts
agora project env write server/.env --project Aerocub --template standard --quiet
```

Copy [`server/.env.example`](../server/.env.example) if you are not using the CLI. In the ignored `server/.env`, set `AGORA_AGENT_ID=466840d6-cafc-4f95-9dbe-865b1eb9214a`. This ID belongs to the saved pet in the **Aerocub** project in Studio Preview. The project App ID and App Certificate stay in that same local file. [Open the agent list](https://console.agora.io/v3/agents)

Close the serial monitor. Substitute the kit’s actual serial device for `PORT`. Wait for **Agora voice ready** before each push. Hold the AI button for the question, release it and read the reply on the pet. The relay opens a fresh channel for the next push and renews an idle session by itself. Ctrl+C ends the session.

#### Let the agent's LLM answer from the pet's state

The board sends its care values with each question and every 2 s while the relay is connected. The relay passes them to the session as `values`. The board first shows its own topic reply, then replaces it with the agent's sentence when one arrives. If the session's state is stale, or the agent sends nothing within 6 s, the local reply stays. The relay starts a new session when a value crosses a reply threshold, for example after **Care → Clean**. Wait for **Agora voice ready** before asking again.

To turn this on, edit the saved agent in Studio Preview. Declare these string variables, all optional: `name`, `home`, `hunger`, `clean`, `happy`, `energy`. Then use them in its instructions, for example:

```text
You are {{name}}, a small virtual pet living in {{home}} on a handheld device. Right now you are {{hunger}}, {{clean}}, {{happy}} and {{energy}}. Answer the owner's question in first person, in one short friendly sentence of at most 80 characters, using only those facts. No emoji.
```

The relay prints **Agent has no pet variables, AI replies off** if the agent rejects the values. To check the raw Signaling message names (`user.transcription` and `assistant.transcription` are unconfirmed in Agora's docs), set `AEROCUB_RTM_LOG=1` before the relay command.

#### Use Amazon Bedrock as the LLM

Bedrock is BYOK only, so the AWS credentials live in an Agora secret set, never in this repository. In the Agora console, create a secret set (for example `aerocub`) holding the AWS access key and secret key. In the saved agent, set its LLM to the following, adjusted for your region and model, and save. The relay needs no change. [Agora Bedrock guide](https://docs.agora.io/en/ai/platform/models/llm/amazon)

```json
{
  "credential": {"mode": "byok", "fields": {"access_key": "$secrets.aerocub.access_key", "secret_key": "$secrets.aerocub.secret_key"}},
  "vendor": "amazon",
  "style": "bedrock",
  "model": "us.anthropic.claude-sonnet-4-20250514-v1:0",
  "params": {"region": "us-east-1"}
}
```

A missing set or key fails the session start with `UnknownSecretReference` and the relay prints the HTTP error.

```sh
.venv/bin/python server/voice.py --serial PORT --agora
```

For the live simulator check, build the simulator image first, put `esp32sim-s31` on PATH and substitute your ROM path below. This command uses a metered agent session. The fixture asks where the pet lives and verifies its Lagoon reply. To run the offline regression, omit `--agora`.

```sh
AEROCUB_VOICE_PYTHON="$PWD/.venv/bin/python" sh firmware/sim/voice.sh /path/to/esp32s31_rev0_rom.elf --agora
```

## Let two pets visit

Build and flash the linked profile on both ESP-Mosaico kits. Use the flash command so ESP-IDF also writes the linked profile’s partition table.

```sh
cd firmware
idf.py --preview -B build/link -D AEROCUB_PET_LINK=ON -p PORT flash monitor
```

Start both kits separately on a non-ferromagnetic surface. Wait for `Ready to dock` on each serial monitor, then bring one kit’s right edge against the other’s left edge. The pets wave and announce the visit in their thought bubbles when the boards pair. Tap your pet to send a wave to its docked neighbors. Separate the kits to end the visit. Attach one neighbor at a time so the boards can identify each contact. The kit-to-kit link uses local ESP-NOW and works without a Wi-Fi access point. [Espressif’s docking example](https://github.com/esp-mosaico/esp-mosaico-bsp/tree/841f6245850e84ec210ec1818db148e9c3172e4e/examples/magnetic_interaction_demo)

The linked profile supports the USB voice relay. For on-device speech recognition as well, use `-B build/voice-link` and add `-D AEROCUB_LOCAL_VOICE=ON` to the flash command.

To mock a visit in esp32sim, build the linked simulator profile and run the visit test. It exercises the contact handshake, greetings in both directions, separation, and reconnect with a simulated neighbor.

```sh
idf.py --preview -B build/link-sim -D AEROCUB_PET_LINK=ON \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.link.defaults;sdkconfig.sim.defaults' build
sh sim/pet_link.sh /path/to/esp32s31_rev0_rom.elf
```

For a manual preview, run `sim/run.sh` with `AEROCUB_SIM_BUILD=build/link-sim`. Send `[` on UART0 to dock, `^` for a greeting from the mock neighbor, and `]` to separate.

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

The simulator uses the same application and BSP with a separate output directory. Both builds use partial screen updates that fit the pinned BSP's SPI transfer limit. The simulator build adjusts the first pixel of a transfer when its color would be read as a display command by esp32sim v0.4.0. The smoke test checks touch, all three care actions, roaming, applying a color through Customize, gaze-gated waving, both board buttons, the motor, and the mic-to-speaker path. It saves `build/sim/screen.png`, `build/sim/audio.wav`, and `build/sim/smoke.log`.

For manual interaction, configure an ESP-Mosaico machine in the esp32sim browser app. Select `build/sim/bootloader/bootloader.bin`, `build/sim/partition_table/partition-table.bin`, and `build/sim/aerocub.bin` for the bootloader, partition table, and app. Boot the machine and create your pet. [esp32sim browser app](https://mikroverk.github.io/esp32sim/)

If you have the [esp32sim source checkout](https://github.com/mikroverk/esp32sim/tree/v0.4.0), you can also run the interactive emulator locally. From `firmware/`, use its `web` directory and open `http://127.0.0.1:8080` while the command runs.

```sh
sh sim/run.sh /path/to/roms/esp32s31_rev0_rom.elf \
  --web 8080 --web-dir /path/to/esp32sim/web --i2s-tone 0:900:0.25
```

The command feeds a continuous test tone into the simulated mic. With the relay stopped, click **Enable audio** and press the emulated **AI button** to hear the mic check. **Restart** shows the splash and restores the pet from the running emulator's flash. Starting a new emulator process begins with fresh flash. **Boot key** discards an open Customize draft. Use `sim/touch.txt` for examples of timed touch, key presses, and UART input. [esp32sim CLI reference](https://github.com/mikroverk/esp32sim/blob/v0.4.0/docs/cli.md)

The README gives the steps for testing a thought-bubble reply with a recording. The included clip was synthesized with Flite’s SLT voice and starts with a short pause so the emulator captures the start of the question. [Microphone test](../README.md#test-the-microphone) · [Flite](https://github.com/festvox/flite/tree/v2.2)

The Mosaico simulator tests gaze using UART0. Each `+` is one fresh sample of direct gaze. Send samples every 200 ms to model sustained eye contact. A `-` sample or loss of fresh samples ends the wave. Live camera testing requires the add-on and a calibrated gaze estimator that calls `aerocub_report_direct_gaze()`. [Attention input](../firmware/main/attention.h)

The emulator models the board revision used by the [esp32sim Mosaico reference](https://github.com/mikroverk/esp32sim/tree/v0.4.0/examples/mosaico-demo). Check the physical board for its revision, boot behavior, and touch alignment before taking the firmware to the demo.

### Test first-run setup

Start with fresh emulator flash and let the **3.2-second intro** play. Watch the clear bubbles rise, the glass wordmark appear, and the glint sweep the large bubble. Choose **Organic**, **Inorganic**, or **Hybrid**, customize the pet, enter its name, then preview and choose a home. Tap **Create Pet** and watch the name tag follow the first walk. Use **Restart** in the same emulator session to replay the complete intro and confirm that it opens the same pet and home directly. [Startup sequence diagram](features.md#first-run-pet-creation)

From `firmware/`, run the automated touch and restart check with Node.js 22.

```sh
node sim/first_run.mjs /path/to/roms/esp32s31_rev0_rom.elf
```

The check creates a hybrid pet from blank flash and restarts the simulated board. It checks the full screen duration and compares the opening, rise, reveal, and settled frames on both boots. It then verifies the moving name tag and saves `build/sim/first-run.log` and `build/sim/first-run-screen.png`.

### Test avatar customization

In the preview, tap **Customize**, pick a part, then choose **Style** or **Color**. Try painting the body and hands different colors. Change **Base** to see how it updates body and limb parts on **Default**. Drag sideways on the preview or use the arrows to rotate. Apply your changes to see them in the current enclosure. Open the editor again, change a part, and select **Cancel** or press **BOOT** to discard the draft. Reboot restores the appearance you saved during setup.

From `firmware/`, run the focused touch scenario against the simulator build.

```sh
sh sim/customize.sh /path/to/roms/esp32s31_rev0_rom.elf
```

It changes the styles and colors of all six parts, exercises Base, Default, Apply, Cancel, and BOOT, then feeds and plays with the customized pet. It writes `build/sim/customize.log` and `build/sim/customize-screen.png`.

## Emulator latency and frame delivery

The pet renderer draws at display scale for sprites at or below 1×. Moving sprites use native RGB565 with a separate 8-bit alpha plane, which stores each pixel in three bytes and preserves transparency. LVGL handles near-edge enlargement so stretched poses keep their margins. Walking and a live ball rally request an update every 14 ms, followed by a refresh of the changed regions. The intro updates every 45 ms.

From `firmware/`, run `node sim/frame_pacing.mjs "$rom"` to measure changing, completed preview frames during the splash, a guided walk, and a beach-ball rally. The test prints both virtual and local WebSocket wall-clock measurements. The preview samples at 50 Hz in emulated time and discards snapshots taken during a partial display update.

With the ESP-IDF environment active, run `node sim/frame_pacing.mjs "$rom" --lcd-rate` to measure the emulated LCD. It uses the simulator build's ELF and timestamps the firmware's frame marker after the display queue drains. The average counts all completed updates across the full walking and rally measurement windows. The splash is reported on its own.

### Measured display performance

The local run used esp32sim 0.4.0 on an Apple silicon Mac. Walking and play completed 209 LCD updates over 3.24 emulated seconds, averaging **64.5 FPS**. The same scripted windows averaged 40.4 FPS on baseline commit `d5ab197`.

| Phase | Completed LCD updates per emulated second |
| --- | ---: |
| Walking | 65.5 |
| Ball outbound | 59.1 |
| Ball chase | 61.8 |
| Ball return | 70.5 |
| **Walking and play average** | **64.5** |
| Splash | 22.2 |

The touch check measures 24 Care toggles from release to the first completed frame showing the change. It measured **60 ms p95** in emulated time, up from 40 ms on the baseline and equal to the CI limit. The touch workload used 922 million profiled instructions over 13 emulated seconds. Host speed and WebSocket delivery affect wall-clock measurements. Physical touch latency and display timing still need board measurements.

## Continuous integration

GitHub Actions builds the standard board and simulator firmware with compiler caching and runs the simulator checks on pull requests and pushes to `main`. It requires an average of at least 60 completed LCD updates per emulated second across the measured walking and rally windows. It also gates 24 Care toggles at 60 ms p95 in emulated time and caps CPU work at 1.05 billion profiled instructions over 13 emulated seconds. The workflow builds the linked board and simulator firmware and runs the docked-visit test. [Firmware workflow](../.github/workflows/ci.yml)

The standard board and simulator builds each have a 1,200 KiB app image budget and a 248 KiB static DIRAM budget. CI runs smoke and voice scenarios with saved pets. The voice test feeds recorded speech to the simulated mic, releases **AI**, and checks the pet's response in Lagoon. Both scenarios check headroom for the internal heap, PSRAM, the largest DMA-capable block, and the main, LVGL, and audio task stacks. The preview pacing check catches gaps in completed browser frames during movement. A separate scenario starts with blank flash and verifies creation, restart, and name tag tracking. The `emulator-reports` artifact includes `lcd-rate.txt` and `lcd-rate.log` alongside the preview pacing reports, budget measurements, and screenshots.

After building both variants, run the same checks locally from `firmware/` with Node.js 22+ and the ESP-IDF environment active.

```sh
rom=/path/to/roms/esp32s31_rev0_rom.elf
node sim/latency.mjs "$rom"
sh sim/smoke.sh "$rom"
python sim/check_budgets.py
node sim/first_run.mjs "$rom"
node sim/frame_pacing.mjs "$rom"
node sim/frame_pacing.mjs "$rom" --lcd-rate
```

Install the relay in a Python 3.13 environment, then run the voice check from `firmware/` with the ESP-IDF environment still active. [Relay setup](../README.md#install-the-voice-relay)

```sh
AEROCUB_VOICE_PYTHON="$HOME/aerocub-voice-env-313/bin/python" sh sim/voice.sh "$rom"
python sim/check_budgets.py --voice
```
