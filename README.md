# Aerocub

**A Frutiger Aero virtual pet for the Espressif ESP-Mosaico.**

Built for the Physical AI Hackathon Malaysia 2026. Aerocub explores three habitats, sits when it wants a rest, and reacts when you care for it.

<p align="center">
  <img src="docs/preview.gif" width="400" alt="Aerocub drinking a golden dewdrop and returning a beach ball in the emulator">
</p>

## Run the emulator

Install ESP-IDF and esp32sim, then prepare the ESP32-S31 ROM using the [setup guide](docs/bring-up.md#emulate-the-board).

From the repo root, build the preview and launch it with your ROM and esp32sim paths.

```sh
cd firmware
idf.py --preview -B build/sim -D SDKCONFIG=build/sim/sdkconfig \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.sim.defaults' build
sh sim/run.sh /path/to/roms/esp32s31_rev0_rom.elf \
  --web 8080 --web-dir /path/to/esp32sim/web
```

Open [localhost:8080](http://127.0.0.1:8080/) to try the controls.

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

### Current behavior

The firmware runs local rules and selects prewritten bubbles based on what happens. Taps can make the pet say “That made me happy!” or “I wonder what is over there.” Resting in Lagoon can prompt “I like the sound of water.” Tiredness, needing food or a wash, care actions, and sustained simulated eye contact each have their own reactions. The AI button currently runs a mic and speaker check.

### Planned learning and conversation

1. **Save the pet’s needs and bond.** Care and rest shape its mood, and a local save carries that state across reboots.
2. **Learn a routine on the board.** Record hourly patterns of interaction, motion, and noise. If you often play around 7 p.m., the pet could start looking expectant around that time.
3. **Talk about what it knows.** Use Agora for push-to-talk audio and Amazon Bedrock for replies. Give the model the current mood, needs, and a short summary of learned habits. The device can continue roaming and responding to care offline.

## Development

- [Build and flash the ESP-Mosaico](docs/bring-up.md#build-and-flash)
- [Run the emulator smoke test](docs/bring-up.md#emulate-the-board)
- [Read the feature design and milestones](docs/features.md)
