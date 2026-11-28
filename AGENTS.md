# AGENTS.md

Shared instructions for agents working on Aerocub. Read this before changing the repository, regardless of the harness or model you use.

## Project

**Aerocub** is our entry for the Physical AI Hackathon Malaysia 2026 in Kuala Lumpur on Saturday, 28 November. Agora runs the event with Espressif, AWS, and GEMOK as partners. The theme is voice-driven Physical AI on real hardware.

**The idea:** a Tamagotchi-style virtual pet that lives on an ESP-Mosaico and learns from its surroundings. It senses the room and how it is handled, keeps needs and a mood that change over time, talks with its owner by voice, and slowly picks up habits from what it observes: when the owner is around, how loud the room usually is, how often it gets played with.

**Track and deadline.** Aerocub is preparing for **Best Innovation**. Build time is 11:00–15:30 on 28 November 2026 in Kuala Lumpur (MYT, UTC+8), with lunch 12:00–13:00. Submit by **15:30**. Prioritize one working Agora voice interaction on the physical pet and capture it for the two-minute submission video. [Hackathon task queue](docs/hackathon.md) · [Participant handbook, pp. 10–13](https://www.canva.com/design/DAHaZPA1tVw/9AQni-Er5oBlhfzI521caQ/view#10)

**Submission requirements:**

- **Build:** use the ESP-Mosaico with Agora Conversational AI and/or RTC.
- **Artifacts:** submit the repository revision, a README with the exact run command, a video of at most **2:00**, an architecture overview of the demonstrated path, and an explanation of what Agora contributes. Label emulator evidence and unfinished features.
- **Judging:** first-round judges have about 3 minutes 15 seconds per entry and do not run the code. The video must show the user, the real board and the interaction.
- **Scorecard (all tracks):** Physical AI and technical execution 25%. Agora integration, reliability, originality, real-world value and presentation 15% each.
- **Track:** select exactly one track. It locks at the deadline. The other tracks don't fit Aerocub: Social Impact needs a demonstrated community or environmental benefit, and Best Human-AI Experience asks for shop-inspection findings with photo evidence.
- **Finals, if shortlisted:** a three-minute live pitch with the board demo, then two minutes of Q&A.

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
| Interaction module | Right slot (EEPROM 0x51, GPIO39 high). Right-slot GPIOs: KEY_L 11, KEY_R 10 (touch mode, GPIO fallback), PIR 5, light sensor (ADC) 46, IR LED 47, 6x WS2812 on 38. Left-slot equivalents: 13, 12, 4, 53, 48, 15 | KEY_L = second AI push-to-talk, KEY_R = BOOT, PIR = presence, LEDs = listening state |
| Camera module | Left slot only, OV3640 or SC101IOT DVP sensor. D0-D7 = GPIO16, 15, 33, 4, 14, 12, 18, 13; VSYNC 55, HREF 19, PCLK 17, RESET 53, PWDN 48 (high = sleep), flash LED 34, no XCLK. EEPROM fixed at 0x50; GPIO14 is D4 while streaming | Not used yet; see feature design |
| USB | USB-C 2.0 HS: power, flash, debug, charging | |

The I2C addresses above are taken. Check this table before you add a sensor.

Module pins come from the `mosaico_module_interact` and `mosaico_module_camera` drivers at the pinned BSP revision. On V1.0 the module I2C bus (SDA GPIO0, SCL GPIO1) is the main I2C0 bus.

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

## Repository map

- [Repository layout](README.md#repository-layout) maps the firmware, emulator, optional components, and voice relay.
- [Bring-up guide](docs/bring-up.md) covers the pinned toolchain, build profiles, and validation commands.
- [Feature design](docs/features.md) describes current features and planned work.
- [Contributor guide](CONTRIBUTING.md) covers issues, pull requests, harness setup, and worktree handoffs.

## Shared workflow

- Before editing, record the starting commit and existing changes. Coordinate concurrent writers through separate branches and worktrees. Include the issue, worktree, branch, and verification status when handing off work.
- Restore failing checks before starting unrelated improvements. Record the commit, first failing step, and error. Reproduce it with the workflow’s pinned tools and build profile where possible. Fix the cause and rerun the affected checks at their existing limits.
- Before changing performance-sensitive firmware, record the baseline commit, hardware or emulator, tool versions, and measurement command. Compare the same scenario and environment after the change. Label local, hosted, and physical-board results with the environment that produced them.
- Test every affected build profile. Record whether you tested on two physical kits for docking changes. [CI definition](.github/workflows/ci.yml) · [Local checks](docs/bring-up.md#continuous-integration)

## Codex CLI workflow

This section applies to work in Codex CLI.

EGM artifact directory: .egm

- Use EGM for changes with material behavior, resource, or hardware trade-offs. Write a brief with the goal, affected profiles, and acceptance checks. Give a Goldfish reviewer the brief or complete diff and explicitly selected files without parent conversation turns. Resolve material findings against code or test evidence. Record which reviewer completed and any unverified behavior.
- Use the installed EGM skills and the [Codex CLI contributor workflow](CONTRIBUTING.md#codex-cli-and-egm) for setup, skill selection, and review. Save working briefs and reports under `.egm/`.

## Rules

- Secrets (Wi-Fi credentials, Agora app ID and certificate, AWS keys) go in git-ignored files such as `.env` or `sdkconfig.defaults.local`, never in tracked files or `sdkconfig`. Before you commit, check the diff for keys.
- Test on the real board before you call firmware work done: flash it, watch the monitor output, and confirm the behaviour on the device. If no board was available, say so in the PR.
- Keep hardware facts in this file only. When a fact changes (revision, pin, address), edit the table above instead of adding notes elsewhere.
- `README.md` will be rewritten for the submission. Leave it alone unless you are asked to change it.
