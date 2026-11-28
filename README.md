# Aerocub

**A Frutiger Aero virtual pet for the Espressif ESP-Mosaico.**

Built for the Physical AI Hackathon Malaysia 2026. Create your pet in 3D, choose its home, and watch it explore, rest, and react to your care. Ask about its mood, needs, or habitat and it answers in a thought bubble.

## Best Innovation submission

Aerocub is a pocket pet for people who enjoy short care routines. Play changes how dirty it gets. Ask “Do you need a bath?” and the pet checks its cleanliness. Touch **Care → Clean** and the same question gets a different answer. [Demo video](docs/aerocub-demo.mp4) · [Event checklist](docs/hackathon.md)

The pet captures the question on push-to-talk. A laptop connected over USB publishes those microphone samples to Agora RTC. The saved **Aerocub** agent transcribes the player, and Agora Signaling returns the final transcript. The relay sends the question topic back to the board. The firmware chooses the reply using its current care values and draws it in a thought bubble. [Agent in Studio Preview](https://console.agora.io/v3/agents) · [Run the live relay](docs/bring-up.md#use-the-saved-agora-agent)

```text
Pet microphone → USB relay → Agora RTC → saved Aerocub agent
Pet screen ← pet state + question topic ← USB relay ← Agora Signaling
```

The demo footage uses the ESP-Mosaico emulator with a live Agora connection. The event kit is needed to verify the physical microphone, touch and USB connection. On the standard build, local care works with the network disconnected. The optional on-device speech build also recognizes supported questions offline. [Offline voice profile](docs/bring-up.md#recognize-commands-on-the-board)

<p align="center">
  <img src="docs/splash.gif" width="400" alt="Clear bubbles rise from a sunlit Meadow pond. The largest catches a glint as the Aerocub wordmark blooms into view.">
</p>

Try it in the emulator or flash it to an ESP-Mosaico. The optional linked build lets two docked kits exchange greetings. [Board setup](docs/bring-up.md#build-and-flash) · [Docked visits](docs/bring-up.md#let-two-pets-visit)

## First launch and restart

Every boot plays the complete **3.2-second Frutiger Aero intro**. On first launch, choose Organic, Inorganic, or Hybrid, customize and name the pet, then choose Meadow, Lagoon, or Glasshouse as its home. **Create Pet** saves the name, appearance, and home together. After a restart, the intro leads straight back to the saved pet. [First-run test and diagram](docs/bring-up.md#test-first-run-setup)

```mermaid
flowchart TD
    Boot["Power on or restart"] --> Intro["Play the full Aerocub intro"]
    Intro --> Saved{"Saved pet?"}
    Saved -->|Yes| Home["Open the saved enclosure"]
    Saved -->|First launch| Create["Choose material and appearance"]
    Create --> Name["Name the pet"]
    Name --> Choose["Choose one enclosure and save"]
    Choose --> Home
```

## Run the emulator

Install ESP-IDF, add `esp32sim-s31` to your `PATH`, and prepare the ESP32-S31 ROM. For the browser preview, use the `web` directory from the esp32sim source checkout. [Toolchain setup](docs/bring-up.md#install-the-firmware-toolchain) · [Emulator setup](docs/bring-up.md#emulate-the-board)

From the repo root, build and launch the preview with your ROM and esp32sim paths. The included recording asks “Where are you?”

```sh
cd firmware
idf.py --preview -B build/sim -D SDKCONFIG=build/sim/sdkconfig \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.sim.defaults' build &&
sh sim/run.sh /path/to/roms/esp32s31_rev0_rom.elf \
  --web 8080 --web-dir /path/to/esp32sim/web \
  --mic-wav sim/where-are-you.wav
```

[Open the local preview](http://127.0.0.1:8080/run.html).

For a scripted self-test, stop the preview with **Ctrl+C** and run `sh sim/smoke.sh /path/to/roms/esp32s31_rev0_rom.elf` from `firmware/`.

### Check frame rate

Aerocub averaged **64.5 FPS on the emulated LCD** during walking and beach-ball play. CI requires a 60 FPS average for that scenario. The browser preview samples at 50 Hz in emulated time, and physical-board FPS still needs measurement. [Benchmark results and methodology](docs/bring-up.md#measured-display-performance)

With the simulator firmware built, run this from `firmware/` with Node.js 22 and the ESP-IDF environment active.

```sh
node sim/frame_pacing.mjs /path/to/roms/esp32s31_rev0_rom.elf --lcd-rate
```

## Test the microphone

The simulator feeds a WAV recording into the pet’s microphone. **Enable audio** controls speaker playback. The pet’s voice replies appear as text.

### Install the voice relay

From the repo root, install the relay into a Python 3.13 environment once. PocketSphinx publishes prebuilt wheels for this version.

```sh
python3.13 -m venv ~/aerocub-voice-env-313
~/aerocub-voice-env-313/bin/python -m pip install --only-binary=:all: --no-deps -r server/voice-requirements.txt
```

### Try a voice turn

In a second terminal at the repo root, connect the relay to the running preview.

```sh
~/aerocub-voice-env-313/bin/python server/voice.py --emulator 8080
```

Once the relay says it’s ready and the pet is in its home, hold the emulated **AI button** for about two emulated seconds, then release. The pet should name the enclosure you chose during setup.

To test your own voice, point `--mic-wav` at a 16-bit PCM WAV recording. The emulator plays the file once, so relaunch the preview and reconnect the relay for each new test.

## Pet controls

**Care** shows Fullness, happiness, and cleanliness. A new pet starts at **80 Fullness** and reaches **100** after its first feeding. Fullness falls by one point per minute as the pet gets hungry again.

| Control | What it does |
| --- | --- |
| **Care → Feed** | Drops a bean-shaped golden dew. The pet walks over, scoops it up with both hands, and tilts it to sip. |
| **Care → Play** | Starts a beach-ball rally. The pet turns toward the ball and nudges it back. Tap it when it returns, or use **Care → Stop** to end the rally. |
| **Care → Clean** | Restores cleanliness as the pet scrubs and bubbles rise. |
| **Customize** | Change the style and color of the pet’s eyes, mouth, body, arms, hands, and feet in 3D. |
| **Floor or pet** | Tap the pet for a reaction, tap the floor to guide it, or double-tap the floor to dash. |

### Customize your pet

Open **Customize**, choose a part, then tap **Style** or **Color**. **Base** sets the color for the body and limbs using **Default**. Drag across the pet or tap the arrows to rotate it. **Apply** updates the pet for the current session. **Cancel** discards the draft. [Editor preview](docs/customize.gif) · [Editor test](docs/bring-up.md#test-avatar-customization)

## How the pet thinks

The firmware chooses replies based on the pet’s current state. Ask if it’s hungry, for example, and its answer depends on its hunger level.

The emulator relay transcribes English speech and matches supported topics such as hunger, mood, play, cleanliness, and location. Phrasing can vary. The optional board build uses MultiNet7, a smaller model designed for a configured set of English phrases that can run offline on the ESP32-S31. [On-device voice setup](docs/bring-up.md#recognize-commands-on-the-board)

### Planned learning and conversation

1. **Save the pet’s needs and bond.** Care and rest shape its mood, and a local save carries that state across reboots.
2. **Learn a routine on the board.** Record hourly patterns of interaction, motion, and noise. If you often play around 7 p.m., the pet could start looking expectant around that time.
3. **Handle free-form conversation.** Use Agora for voice and Amazon Bedrock for replies grounded in the pet’s mood, needs, and learned habits.

## Repository layout

| Path | Contents |
| --- | --- |
| [firmware/main/](firmware/main/) | ESP-IDF application, pet behavior, hardware I/O, rendering, and enclosure art |
| [firmware/sim/](firmware/sim/) | Emulator runner, input fixtures, and smoke, voice, docking, latency, and frame pacing tests |
| [firmware/speech/](firmware/speech/) and [firmware/pet_link/](firmware/pet_link/) | Optional on-device speech recognition and docked visits |
| [server/](server/) | Local Python speech relay |
| [docs/](docs/) | Hardware bring-up, feature design, and demo preview |

## Contributing

Use the contributor guide to set up a development environment, choose checks for your build profile, and coordinate work across coding agents. [Contributing](CONTRIBUTING.md) · [Feature design and milestones](docs/features.md) · [Code of conduct](CODE_OF_CONDUCT.md) · [Security policy](SECURITY.md)

## License

See the [GNU General Public License v3.0](LICENSE).
