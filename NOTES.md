# Developer notes

## Layout

- `components/commander_link/commander_session.*`: one conversation with the Commander and the hold limits. No ESPHome code.
- `components/commander_link/commander_link.*`: Bluetooth, timing, storage and entities.
- `commander-link.yaml`: entities. `m5stickc-plus.yaml`: buttons, LED, display and power management.
- `stick_controls.h`, `stick_display.h` and `stick_motion.h` implement the M5StickC Plus features. The generic package needs none of the board peripherals.

## Protocol

Service `5857a678-87c6-11eb-8dcd-0242ac130003`. Characteristics are identified by their user description (0x2901): `prov-session`, `enhapi`, `push-enhapi`. Write a request, then read the same characteristic for the reply.

1. ESP-IDF protocomm Security1 with the firmware's fixed proof of possession. Device type 1 (phone). Flag 1 asks for unencrypted pushes. One AES-CTR stream covers requests and replies in order, so a lost reply ends the session.
2. SendUUID (32) with a stable phone ID. An unknown ID is refused until the owner double-presses the right scroll wheel. The physical approval is always required.
3. Subscribe (124) to field 67 (regen) only, then refresh (48).
4. TryAction (28): action 5, switch type 1, state 10 to 14 for 0 to 100 %.

Regen raw values: 0 is 0 %, 1–50 is 25 %, 51–100 is 50 %, 101–150 is 75 %, 151–200 is 100 %.

## Rules

- An action is sent once per session and never repeated after a lost reply.
- A manual choice expires 60 seconds after selection. The last check before a write compares the request generation, the live Hold setting for automatic jobs, and the approved Commander. Claiming a manual choice consumes it before transmission. Late replies cannot clear a later choice.
- Turning Hold off or starting pairing cancels pending work. Pairing is read-only. Preserve the 100% factory default on first approval. Re-pairing disarms Hold even if pairing fails.
- Read and verify each have a four-second window. Complete a read as soon as a valid regen sample arrives. Ignore unrelated pushes. Only a post-write regen sample can confirm a change.
- Hold acts only on a known reading.
- Only actions that set a fixed regen level are used, not toggles.

## M5StickC Plus

The display reads the actual session approval deadline. The home screen rounds up the time to the later of the next poll and retry deadlines. Only redraw when the visible frame changes. Closing a session removes the prompt. Sleep waits for valid motion samples, no pending work, stable power and no active update. The MPU6886 and AXP192 share GPIO35. The side button wakes on GPIO39. Capture latched cable events before configuring the peripherals and keep the last stable cable state in RTC memory.

USB removal takes priority over Hold and normal work. The reset uses a separate job on the approved address only. Read back 100% before calling it confirmed. Stop starting writes three seconds before power-off. Never repeat an ambiguous write. Recheck physical power before sending and powering off.

The Hold switch restores its saved state, defaulting to on. The selector loads its existing ESPHome index key after setup and publishes the value without queuing a command. Persist accepted selections immediately. Ignore selector changes during pairing or shutdown. Unplugging preserves both preferences. An automatic Hold job needs stable USB both when planned and when claimed, plus a fresh reading. An explicit one-time selection can still run on the internal battery.

## Verification

The owner reported pairing and a manual regen change verified in the S3XY app after the 0.1.1 update. Exact installed build and ESPHome version were not reported. The owner also supplied a photo of the earlier display running on the M5StickC Plus. Version 0.2.1 was built with ESPHome 2026.12.2 and ESP-IDF 6.1.1. The preview and USB, button, persistence and countdown tests use simulated data.

## Not verified on hardware

- Version 0.2.1 button alignment, check timing, Hold persistence, USB reset, resume and wake sensitivity. Test awake and asleep with the car parked. Check a cancelled countdown and an unavailable Commander as well as a successful reset.
- Free memory and connection time on the M5StickC Plus.
- Running together with BLE Button Bridge on one device. The Commander would then hold two links with the same Bluetooth address, which may not work. Use one firmware at a time.
- Whether the short connections disturb the phone apps in daily use.

Keep device logs, Bluetooth addresses, phone IDs and Wi-Fi credentials out of the repository.
