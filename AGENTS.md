# AGENTS.md

Guide for coding agents working in this repo. Read this before you change anything.

## Project

**aerocub**: our entry for the Physical AI Hackathon Malaysia 2026 (Kuala Lumpur, Sat 28 Nov 2026, run by Agora with Espressif, AWS and GEMOK as partners). The theme is voice-driven Physical AI: conversational AI running on real hardware.

**The idea:** a Tamagotchi-style virtual pet that lives on an ESP-Mosaico and learns from its surroundings. It senses the room and how it is handled, keeps needs and a mood that change over time, talks with its owner by voice, and slowly picks up habits from what it observes: when the owner is around, how loud the room usually is, how often it gets played with.

**The clock rules every choice.** Build time on the day is about 4 hours (12:30 to 16:30), with submission at 16:30 and judging after that. Pick the version that gives a working demo sooner. A pet that reacts on the device beats a smarter pet that only works on a laptop.

## Hardware: ESP-Mosaico (CoreBoard V1.0)

Check the silkscreen for the board revision; the docs go up to V1.2.

| Part | Detail | Pet use |
|---|---|---|
| SoC | ESP32-S31NRV16, dual-core RISC-V, 16 MB PSRAM. PIE SIMD runs on core 1 | Local speech recognition |
| Flash | 16 MB SPI NOR + 1 Gbit SPI NAND | NOR: firmware. NAND: saved pet state, sound and image assets |
| Display | 2.16" 480x480 AMOLED, QSPI, CO5300 driver | Pet face and animations |
| Touch | CST9220, I2C 0x5A | Petting, feeding, menu |
| IMU | BMI270 6-axis, I2C 0x69 | Picked up, shaken, dropped, put to sleep face-down |
| Magnetometer | 2x BMM150, I2C 0x11 / 0x12 | Heading; detects magnetic accessories ("toys") |
| Audio | ES8311 codec over I2S, onboard mic, NS4150B 3 W amp, speaker | Voice chat, sound level, pet sounds |
| Haptics | Vibration motor, GPIO8, active-high | Purr, reactions |
| LED | Orange status LED, GPIO3, active-low | |
| Buttons | AI/function button GPIO7 (active-low), BOOT, POWER | Push-to-talk on GPIO7 |
| Battery | 3.7 V 65 mAh Li-ion, BQ27220 fuel gauge at I2C 0x55 | Very small. Battery level can be the pet's "energy" |
| Radio | Wi-Fi 6 (2.4 GHz), BLE 5.4, 802.15.4 (Thread/Zigbee) | Cloud voice and AI; BLE presence of the owner's phone |
| Expansion | Left (H2) and right (H1) 2x10 headers; module EEPROMs at I2C 0x50 / 0x51 | Camera is an add-on module in the left slot. There is no onboard camera or light sensor |
| USB | USB-C 2.0 HS: power, flash, debug, charging | |

The I2C addresses above are taken. Check this table before you add a sensor.

Sources: [Espressif user guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp-mosaico/user_guide_v1.0.html), [Mosaico guide](https://mosaico.espressif.com/guide), [Wokwi part](https://docs.wokwi.com/parts/board-esp-mosaico).

## Toolchain

- Use ESP-IDF with target `esp32s31`. The pinned BSP requires ESP-IDF 6.2 or newer. See [bring-up](docs/bring-up.md) for the SDK revision and build commands.
- Use the pinned official `esp-mosaico-bsp` Git component for peripherals. The BSP detects the board revision.
- The current app uses the BSP's LVGL task. See the [feature design](docs/features.md) for the C decision and ESP-Claw evaluation.
- Build and flash:
  ```sh
  cd firmware
  idf.py --preview build
  idf.py --preview -p PORT flash monitor
  idf.py --preview -p PORT monitor --no-reset   # attach without rebooting
  ```
  If the first flash fails: power off, hold BOOT, power on (ROM download mode). The board can also be flashed from the browser Firmware Update page.
- Use the [esp32sim smoke test](docs/bring-up.md#emulate-the-board) for the shared BSP display, touch, buttons, motor, and audio. esp32sim models CoreBoard V1.2. Wokwi also offers a separate Mosaico board model.

## Likely software pieces

The display and touch baseline is in `firmware/`. Implementation details and acceptance checks for each feature are in the [feature design](docs/features.md).

- **Pet core** (on device): needs (hunger, energy, happiness, bond) that decay over time, a mood state machine driven by sensor events, and state saved to NAND so the pet survives a reboot.
- **Senses** (on device): IMU gestures, touch gestures, mic loudness/activity, battery level, time of day, and optionally BLE presence and the camera module.
- **Learning:** start with simple stats on device (running averages per hour of day: activity, noise, interaction). These shape the pet's routine and moods. Send summaries to the cloud LLM as memory. On-device ML is a stretch goal.
- **Voice:** Agora's Conversational AI (the host's stack) for real-time voice chat. An LLM through AWS (for example Bedrock) is the pet's brain and personality. Push-to-talk on GPIO7.
- **Face/UI:** Three selectable 2.5D enclosures with a 3D pet that walks, dashes, sits where it chooses, and shows thoughts. The wave accepts confirmed gaze observations, with scripted input in the simulator.
- **Backend** (optional): a small service that holds API keys, joins the Agora channel, and stores the pet's long-term memory.

Planned layout (create folders when they are first needed): `firmware/` for the ESP-IDF project, `server/` for any backend, `docs/` for notes and demo material.

## Rules

- Secrets (Wi-Fi credentials, Agora app ID and certificate, AWS keys) go in git-ignored files such as `.env` or `sdkconfig.defaults.local`, never in tracked files or `sdkconfig`. Before you commit, check the diff for keys.
- Test on the real board before you call firmware work done: flash it, watch the monitor output, and confirm the behaviour on the device. If no board was available, say so in the PR.
- Keep hardware facts in this file only. When a fact changes (revision, pin, address), edit the table above instead of adding notes elsewhere.
- Contribution flow, branches and commit style: [CONTRIBUTING.md](CONTRIBUTING.md).
- `README.md` will be rewritten for the submission. Leave it alone unless you are asked to change it.
