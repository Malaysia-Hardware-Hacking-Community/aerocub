# Aerocub feature design

The demo starts with a pet that boots offline, shows its mood, and reacts on the device. The first two milestones are the display firmware and a simulated board test. Pet care, sensing, and one voice turn follow. The baseline repository contained the project brief, contribution guide, issue and PR templates, and license. [Project brief](../AGENTS.md)

## Language

**Use C for the firmware, including the pet core, sensing, face, and audio.** Compile the same C sources for the board and the emulator. Use shell for the existing emulator runner. If a backend becomes necessary, start with Agora’s Python SDK and a small HTTP service. [ESP-IDF C++ guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/cplusplus.html) · [Agora platform SDKs](https://docs.agora.io/en/ai/platform)

| Criterion | C | C++ |
| --- | --- | --- |
| CPU and latency | Direct calls into the BSP, LVGL and FreeRTOS. Fixed-size buffers and queues are straightforward. | Equivalent algorithms, memory layouts, and compiler settings can produce the same machine code. Compile-time abstractions and fixed-size containers can preserve that cost. Heap growth, locking, virtual dispatch, and exceptions can add jitter or overhead when used. |
| Stability | Fewer language boundaries in the vendor examples. Explicit cleanup and bounds checks are the caller’s responsibility. | RAII makes resource cleanup harder to forget. Stronger types can catch ownership or state mistakes, while pointer misuse and races remain possible. Uncaught exceptions can terminate the process when exceptions are enabled. |
| RAM, flash and startup | Explicit storage and initialization make the firmware map easy to inspect. | Simple C++ can have a comparable footprint. RTTI, global constructors, and library templates can increase flash use or startup work. ESP-IDF disables exceptions and RTTI by default. |
| Integration | Matches the APIs and examples the team will use for board bring-up. | Can call the C APIs. `app_main` needs C linkage, and any interface shared with C needs a compatible boundary. |

C fits the current scope with the fewest integration choices. A future component can use C++ behind a C interface if a required SDK uses it or RAII materially simplifies a resource lifecycle. Compare map size, internal heap low-water mark, stack margins, and p95 event latency on the same hardware and workload before making that change. These are design judgments. A head-to-head board benchmark remains open.

## Planned data flow

```mermaid
flowchart LR
    Boot["Aerocub startup"] --> Profile["Saved name, appearance and enclosure"]
    Profile -->|"Apply after the intro"| Pet
    Input["Touch, motion, noise, time"] --> Pet["Pet state and hourly summaries"]
    Pet --> Display["Face and haptics"]
    Pet --> Save["Local save"]
    Button["Push-to-talk"] --> Voice["Audio capture and playback"]
    Pet -->|"Bounded context snapshot"| Voice
    Voice <-->|"Audio and session state"| Cloud["Agora agent with Amazon Bedrock"]
```

The first firmware uses the BSP’s LVGL task. When more inputs land, give one task ownership of pet state. Sensor and UI callbacks timestamp events and send them to a fixed-size FreeRTOS queue without blocking. Keep the latest environmental samples in overwriteable slots and count any dropped discrete events. The pet task publishes an immutable snapshot for UI, persistence, and voice. LVGL updates run on its task or under the BSP lock. Flash writes and network calls run outside that lock. Keep audio buffers preallocated and use sample timestamps to measure capture and playback latency.

## Milestones

| Order | Deliverable | Acceptance |
| --- | --- | --- |
| 1 | Boot the C firmware into a 2.5D enclosure through the official BSP. | The splash leads to pet creation on first boot and to the saved home on later boots. The pet walks, sits on its own, and reacts to petting. A missing touch device is reported in the serial log. |
| 2 | Run the same source on an emulated Mosaico with scripted touch and gaze observations. | The emulator creates a pet and reboots into its chosen home. The smoke test verifies guide, dash, rest, and sustained-gaze wave behavior and saves a screenshot. A physical flash and touchscreen check verify board bring-up. |
| 3 | Add button-driven care, motion, and a persistent save. | Feed, Play, Clean, and petting work with Wi-Fi off. Reboot restores the pet's identity and its initial look. Automatic care checkpoints and face-down sleep are planned. Target event-to-visible-reaction p95 is at most 100 ms on the board over 30 taps. |
| 4 | Add one live push-to-talk turn and an offline response. | Hold and release once to hear a short answer that uses current mood. Repeat after disconnecting Wi-Fi and see the offline state. |
| 5 | Add the hourly routine and use it in personality. | A seeded routine changes a greeting or local idle mood after reboot. |

### Care controls

The aqua-styled **Care** menu works offline and shows fullness, happiness, and cleanliness. A new pet has 80 fullness. Food raises fullness, and each minute lowers it as the pet gets hungry.

- **Feed** drops a jelly-like golden dew that squashes, bounces, and jiggles as it settles. The pet scoops it up with both hands and drinks it. Fullness rises by up to 25 points, with a maximum of 100.
- **Play** starts a 3D beach-ball rally. Each shot takes a slightly different path, bounces, and rolls to a stop. The pet chases the ball and nudges it back. Tap the ball when it returns to send it out again. Each return adds 12 happiness and 4 bond, spends dash energy, and lowers cleanliness by 15. Choose **Stop** in the Care menu to end the rally.
- **Clean** restores cleanliness. The pet scrubs as bubbles rise off its body. Cleanliness falls by one each minute.

The emulator smoke test exercises each button and checks the resulting state. Care values live for the current session. Saving them across reboots is part of the persistence milestone.

Three rapid face taps cost 8 happiness once per burst. Stopping a rally costs 4. Turning down play costs 3 once per stretch of low energy. Hunger at 65 or higher and cleanliness at 45 or lower each cost 1 happiness per minute. A feed or bath that resolves one of those needs restores 4 happiness. At 30 happiness or below, the pet looks subdued and a rest restores up to 18 energy. A rest normally restores up to 24.

Run `sh firmware/sim/mood.sh "$rom"` from the repository root to check tap bursts, low-happiness rest, stopping play, and recovery in the emulator. Pass the same ROM ELF path used for the smoke test.

### Pet core and persistence

- The pet starts with hunger 20, energy 76, happiness 75, bond 0, and cleanliness 100. Values stay between 0 and 100. Hunger and cleanliness change by elapsed minutes. Happiness also changes when those needs go unmet or the owner interacts with the pet.
- Greetings, listening, and active care have their own expressions. Otherwise, brief reactions take priority over sleepiness, unmet needs, and sustained low happiness. Sleepiness starts when the pet rests or has 24 energy or less.
- First-run setup writes the initial pet profile once to a dedicated flash partition shared by all firmware profiles. It validates the format, checksum, name, enclosure, and appearance before opening the saved home.
- For planned care checkpoints, use the BSP’s NAND storage component with two save files. Alternate writes and close the new file before advancing the saved generation. Include a schema version, generation, payload length, and checksum. On boot, select the newest valid supported record or start with defaults. Checkpoint dirty state once per minute and before orderly sleep. A sudden power loss can drop the latest interval. Time decay resumes from boot unless a reliable wall clock is available.
- Test rate calculations with a fake clock, clamping, care cooldown, mood priority, unsupported schema, and recovery with the newest save truncated. Test a power cut during a write on the board.

### Senses and physical feedback

- Use a face tap for petting and labeled buttons for care. Recognize one action on release. Reserve the AI button for push-to-talk and act on debounced edges.
- Sample movement at 25 Hz. Start from the BSP gesture example and log readings while the board is laid down, picked up, and shaken. Require a stable face-down orientation for two seconds before sleeping and a stable face-up orientation for one second before waking. Add a one-second shake cooldown. Tune thresholds on actual hardware.
- Calculate a local RMS level from 20 ms PCM frames outside voice turns and speaker playback. Aggregate one-second buckets and persist only the levels. Poll battery every 30 seconds and mark its reading stale after two missed polls. Keep it independent of pet energy.
- Use a 60 ms haptic pulse for accepted touch or shake, with at most one pulse per second. Physical testing covers false gestures, haptic feedback, microphone gain, and battery readings. [BSP examples](https://github.com/esp-mosaico/esp-mosaico-bsp/tree/841f6245850e84ec210ec1818db148e9c3172e4e/examples)
- Once local care is reliable, try opt-in BLE presence from a known beacon and magnetic toy detection relative to a baseline. Test that brief signal loss and normal board rotation leave the pet usable.
- A wave requires at least 720 ms of confirmed eye contact with observations no more than 360 ms old. An uncertain, missing, or away observation clears the gesture. A continued look earns one wave. A future camera estimator must estimate gaze toward the device and report false when it cannot confirm it. Espressif’s face detector supplies face landmarks for that pipeline. The current firmware tests the gesture with simulated gaze observations. [ESP-DL face model](https://github.com/espressif/esp-dl/tree/master/models/human_face_detect)
- The Interaction module, when present, adds a second AI push-to-talk key (KEY_L) and a BOOT key (KEY_R). Its LEDs glow blue while the AI button is active and dim green on PIR motion. Until the camera lands, PIR motion stands in for confirmed gaze, so the pet waves at someone who moves in front of it. A toast on the LVGL top layer confirms every AI press on every screen, including setup. [Interaction driver](https://github.com/esp-mosaico/esp-mosaico-bsp/tree/841f6245850e84ec210ec1818db148e9c3172e4e/components/mosaico_module_interact)
- The camera is not built in yet. The BSP's `mosaico_module_camera` driver supports the module, but it adds `esp_video` and `esp_cam_sensor`. At configure time it also `git apply`s a DVP patch into `$IDF_PATH`, which changes the shared ESP-IDF checkout for every build. Two 1280x720 UYVY buffers take about 3.7 MB of PSRAM. Add it behind a default-off option once a pinned, patched ESP-IDF is available and the sensor has been checked on the board. [Camera driver](https://github.com/esp-mosaico/esp-mosaico-bsp/tree/841f6245850e84ec210ec1818db148e9c3172e4e/components/mosaico_module_camera)

### Learning and memory

- Maintain 24 local-hour buckets for movement, noise, and interaction. Close a sample every minute, advancing each bucket’s count and running mean using only available sources. Skip hourly classification until local time has been set. Use the same versioned save as the pet state.
- Once an hour has at least ten samples, compare its interaction rate with the overall average. When the overall average is positive, a rate at least 50% higher can trigger an expectant idle expression while curious. Send only current mood, need levels, and at most three short routine facts to the voice agent. Test zero interactions, minute rollover, clock correction, and warm reboot with injected time and samples.

### Face and UI

- Keep the capsule pet on the selected enclosure’s walkable floor. Perspective scales the pet with depth. Plant one foot as the other swings forward. A double tap speeds up travel. Tint the contact shadow for the enclosure floor and keep geometry and LVGL objects allocated across frames.
- The pet sits upright at a spot it reaches while exploring. It sits after the first autonomous walk in an enclosure, then after two to four further autonomous walks or when low on energy. Walks and dashes spend energy. Seated rest restores it. The thought bubble reflects the pet's energy, mood, surroundings, and confirmed gaze greetings.
- The pet blinks and glances during quiet moments. It smiles or tilts its head when petted. Three rapid face taps make it scowl and tense briefly. Hunger or the end of a rally can make it droop, and low cleanliness makes it wrinkle its face and recoil. It tucks its arms and scans when a voice turn fails or it needs a break from play. The beach-ball rally brings a wide grin and quick bobs. Ask about its mood and it answers in its thought bubble.
- The pet settles into a sit with a small smile, gradually closes its eyes, and opens them again before standing. It lifts the dew to sip and raises its arm before waving. Its upper body shifts over planted feet. Expression-only updates reuse the rendered body.
- Walking and ball rallies request animation updates every 14 ms, then refresh the changed regions on the same LVGL task. Movement and ball physics use elapsed time, and turns adjust to the animation interval. [Frame pacing benchmark](bring-up.md#emulator-latency-and-frame-delivery)
- The thought bubble shows **Listening** during capture and **Thinking** while it waits for a voice reply.
- Use simulator captures to check layout and scripted taps. Confirm contrast, visibility from typical demo angles, physical touch alignment, display orientation, and tap-to-pixels latency on the board.

Run the renderer check from the repository root to verify face refreshes, sprite bounds, occlusion, foot contact, the dew grip, and prop rebounds.

```sh
cc -std=c11 -O2 -I firmware/main firmware/sim/check_pet_model.c \
  firmware/main/blob_model.c firmware/main/care_objects.c -lm -o /tmp/aerocub-check-pet-model
/tmp/aerocub-check-pet-model
```

### Avatar customization

**Customize** opens a full-screen, touch-driven editor on the board and in the emulator. Eyes, mouth, body, arms, hands, and feet each have three styles and a separate palette with Aqua, Mint, Lilac, Peach, and Default. Body and limb parts on Default follow Base. Default eyes and mouth use the original dark ink, and explicit colors use darker shades of the selected hue to keep expressions readable. Drag the preview or use the arrows to turn the mesh through 360°. Apply changes the look for the current session. Cancel and BOOT discard the draft and return to the saved home.

The editor and enclosure share a part catalog, an appearance record, and the same geometric renderer. Body profiles also shape the surface used for eyes, brows, and mouth. Limb variants use the same joints, sole profile, and inner grip alignment. The editor reuses the sprite buffer and updates the preview as you turn it or choose a new style. Its widgets are allocated on entry and released on exit. Needs, movement, and care continue while the in-world editor is open. [Try the editor](bring-up.md#test-avatar-customization)

### First-run pet creation

Every boot plays the **3.2-second Aerocub intro**. Sunlit Meadow opens the sequence. Transparent bubbles rise from the pond on staggered paths, the glass wordmark appears, and a glint sweeps the largest bubble as it bends the background behind it. The settled wordmark stays on screen before the handoff. First launch opens **Create Pet**. A valid saved profile goes directly to its enclosure.

```mermaid
sequenceDiagram
    participant B as Board
    participant S as Profile storage
    participant D as Display
    B->>S: Load and validate the pet profile
    B->>D: Show the sunlit Meadow
    B->>D: Rise and drift
    B->>D: Reveal Aerocub, refract the scene and sweep the glint
    B->>D: Hold the final scene through 3.2 seconds
    alt Valid saved profile
        B->>D: Show the named pet in its saved home
    else First launch
        B->>D: Open Create Pet
        D->>B: Confirm the name, appearance and enclosure
        B->>S: Write and verify the profile
        B->>D: Open the chosen home
    end
```

The intro reuses Meadow's decoded image and stores the native-size bubble sprites in the pet's raster during startup. Only the moving areas redraw. The renderer computes the settled bubble's lens effect once using the Meadow pixels behind it. The splash widgets release the shared raster when setup or the enclosure takes over.

1. Choose **Organic** for the gel pet, **Inorganic** for a robot with a steel casing, animated visor, articulated arms, and dark boot soles, or **Hybrid** to mix organic and robotic parts.
2. Rotate the 3D preview and choose styles and colors for each part. On a hybrid, select **Finish** under Body, Arms, Hands, or Feet to choose each part's surface.
3. Enter a name with the touchscreen keyboard. Names can contain up to 16 letters, digits, and spaces.
4. Preview Meadow, Lagoon, and Glasshouse. **Create Pet** saves the name, initial appearance, and selected home together, then opens that home.

A translucent name tag follows the pet while it walks. Thought bubbles appear above the tag when both are visible. Reboot returns the pet to its chosen home with its original appearance. [Try first-run setup and restart](bring-up.md#test-first-run-setup)

### Docked visits

Two physically docked kits running the linked build negotiate a contact session over ESP-NOW. Each pet waves and gets a small happiness boost when a neighbor joins. Tapping the pet sends a greeting on its committed edges. The receiver shows a thought bubble and finishes any current walk before waving. A release or expired session ends the visit.

The firmware uses Espressif’s magnetic classifier and session handshake. A dedicated task polls the sensors and handles bounded message queues. The radio starts on confirmed contact and stops after the last neighbor is removed. Test changes to pairing and greeting with the mock neighbor, then check calibration, alignment, and radio behavior on two kits. [Build and test a visit](bring-up.md#let-two-pets-visit)

### Voice and optional backend

The optional board build uses ESP-SR MultiNet7 to recognize configured English phrases on the ESP32-S31. The USB PocketSphinx relay provides the same pet topics and runs in the emulator. Both paths send a recognized topic to the firmware, which selects a reply from live pet state and displays it in the thought bubble. The CI voice test exercises the relay path from an I2S microphone fixture to the displayed reply. [Voice setup](bring-up.md#talk-to-the-pet)

The hackathon relay now sends board microphone audio through Agora RTC to the saved Aerocub agent. It maps the final user transcript from Signaling to a topic and sends it back to the board. The existing firmware still owns the displayed answer. [Run the saved agent](bring-up.md#use-the-saved-agora-agent)

The following behavior and targets apply to future free-form conversation and spoken playback.

- Press starts a half-duplex turn and immediately shows **Listening**. Release or a ten-second hold ends capture and shows **Thinking**. First received audio starts **Speaking**. Ignore new presses during thinking or playback. Successful playback returns to idle. Disconnect or five seconds without a response shows **Offline** with a local reaction. Keep a session warm during the demo to avoid paying connection setup latency on each press.
- Verify that the Agora transport SDK links on the S31 and can stream both ways before selecting it for the board. The published ESP32 reference demonstrates S3 support. If S31 transport is unavailable, prove a laptop relay that carries board audio into Agora through a supported client. Keep provider credentials on the relay or service, and give the board a short-lived session token. Configure Agora’s Bedrock integration and keep raw audio and conversation logs out of persistent pet memory. [Agora ESP32 reference](https://github.com/AgoraIO-Community/ag-iot-callkit-esp32-demo) · [Agora’s Bedrock integration](https://docs.agora.io/en/ai/platform/models/llm/amazon)
- Measure button-to-listening feedback on the board and button-release-to-first-audio separately. Target p95 under 100 ms locally and under two seconds for a warm session on the demo network. Log the stages separately to distinguish device, network and model delays. Test silence, long holds, disconnection during playback, and a failed session credential.
- Use a backend only for session creation, expiring tokens, and the relay if needed. Keep long-term routine data on the board. If the service is needed, give it one authenticated session endpoint and redact credentials and audio from logs.

## Alternatives and remaining checks

| Choice | Decision |
| --- | --- |
| Display with the dedicated BSP, Board Manager, or raw drivers | Use the dedicated BSP. It initializes the device display and touch with revision detection. Board Manager bundles more peripheral configuration than this milestone uses. Raw drivers would duplicate revision handling and display setup. |
| ESP-Claw or direct ESP-IDF tasks | Start with the BSP and LVGL task. ESP-Claw provides an agent runtime, tool execution, Lua, and memory. Bring it in only if a later voice spike shows it simplifies the Agora path or provides a concrete feature the demo needs. [ESP-Claw](https://github.com/espressif/esp-claw) |
| Local board emulator, Wokwi, or a host-only mock | Use esp32sim to exercise the ESP-IDF boot chain, BSP, LCD, and touch locally. Wokwi has a board example and remains an option for supported peripherals. Host tests can isolate the future state machine and clock, with separate coverage for display and board bring-up. [esp32sim Mosaico example](https://github.com/mikroverk/esp32sim/tree/v0.4.0/examples/mosaico-demo) · [Wokwi Mosaico example](https://github.com/wokwi/esp-mosaico-demo) |
| Hourly statistics or on-device ML | Use hourly means. They need fixed storage, are explainable in the demo, and can be shown from a short seeded history. A trained model would add data collection and evaluation work. |

The emulator covers the modeled board and deterministic inputs. Physical verification still covers the repository’s target board revision, power and reset behavior, panel timing, sensor calibration, sound, NAND reliability, and real network latency. [Build and test instructions](bring-up.md)
