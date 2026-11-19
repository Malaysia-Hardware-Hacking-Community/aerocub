# Aerocub

**A Frutiger Aero virtual pet for the Espressif ESP-Mosaico.**

Built for the Physical AI Hackathon Malaysia 2026. Aerocub explores three habitats, sits when it wants a rest, and reacts when you care for it. Ask it about its mood, needs, or habitat and it answers in a thought bubble.

<p align="center">
  <img src="docs/preview.gif" width="400" alt="Aerocub drinking a golden dewdrop and returning a beach ball in the emulator">
</p>

## Run the emulator

Install ESP-IDF, add `esp32sim-s31` to your `PATH`, and prepare the ESP32-S31 ROM. For the browser preview, use the `web` directory from the esp32sim source checkout. [Toolchain setup](docs/bring-up.md#install-the-firmware-toolchain) · [Emulator setup](docs/bring-up.md#emulate-the-board)

From the repo root, build and launch the preview with your ROM and esp32sim paths. The included recording asks “Where are you?”

```sh
cd firmware
idf.py --preview -B build/sim -D SDKCONFIG=build/sim/sdkconfig \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.sim.defaults' build
sh sim/run.sh /path/to/roms/esp32s31_rev0_rom.elf \
  --web 8080 --web-dir /path/to/esp32sim/web \
  --mic-wav sim/where-are-you.wav
```

[Open the local preview](http://127.0.0.1:8080/).

## Test the microphone

The simulator feeds a WAV recording into the pet’s microphone. **Enable audio** controls speaker playback. The pet’s voice replies appear as text.

### Install the voice relay

From the repo root, install the relay into a Python 3.12 environment once.

```sh
python3.12 -m venv ~/aerocub-voice-env
~/aerocub-voice-env/bin/python -m pip install --no-deps -r server/voice-requirements.txt
```

### Try a voice turn

In a second terminal at the repo root, connect the relay to the running preview.

```sh
~/aerocub-voice-env/bin/python server/voice.py --emulator 8080
```

Once the relay says it’s ready, hold the emulated **AI button** for about two emulated seconds, then release. From the starting habitat, the pet should answer “I’m in Meadow.”

To test your own voice, point `--mic-wav` at a 16-bit PCM WAV recording. The emulator plays the file once, so relaunch the preview and reconnect the relay for each new test.

## Pet controls

| Control | What it does |
| --- | --- |
| **Care → Feed** | Drops golden dew on the floor. The pet walks over to drink it and lowers its hunger. |
| **Care → Play** | Starts a beach-ball rally. Tap the returned ball to send it back. Use **Care → Stop** to end the rally. |
| **Care → Clean** | Washes the pet with bubbles and restores cleanliness. |
| **Color** | Changes the pet to Aqua, Mint, Lilac, or Peach for the session. |
| **Enclosure tabs** | Switch between Meadow, Lagoon, and Glasshouse. |
| **Floor or pet** | Tap the pet for a reaction, tap the floor to guide it, or double-tap the floor to dash. |

## How the pet thinks

The firmware chooses replies based on the pet’s current state. Ask if it’s hungry, for example, and its answer depends on its hunger level.

The emulator relay transcribes English speech and matches supported topics such as hunger, mood, play, cleanliness, and location. Phrasing can vary. The optional board build uses MultiNet7, a smaller model designed for a configured set of English phrases that can run offline on the ESP32-S31. [On-device voice setup](docs/bring-up.md#recognize-commands-on-the-board)

### Planned learning and conversation

1. **Save the pet’s needs and bond.** Care and rest shape its mood, and a local save carries that state across reboots.
2. **Learn a routine on the board.** Record hourly patterns of interaction, motion, and noise. If you often play around 7 p.m., the pet could start looking expectant around that time.
3. **Handle free-form conversation.** Use Agora for voice and Amazon Bedrock for replies grounded in the pet’s mood, needs, and learned habits.

## Development

- [Build and flash the ESP-Mosaico](docs/bring-up.md#build-and-flash)
- [Run the smoke, voice, and latency checks](docs/bring-up.md#continuous-integration)
- [Read the feature design and milestones](docs/features.md)
