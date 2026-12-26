# Developer notes

## Layout

- `components/commander_link/commander_session.*`: one conversation with the Commander and the hold limits. No ESPHome code.
- `components/commander_link/commander_link.*`: Bluetooth, timing, storage and entities.
- `commander-link.yaml`: entities. `m5stickc-plus.yaml`: button, LED and power for that board.

## Protocol

Service `5857a678-87c6-11eb-8dcd-0242ac130003`. Characteristics are identified by their user description (0x2901): `prov-session`, `enhapi`, `push-enhapi`. Write a request, then read the same characteristic for the reply.

1. ESP-IDF protocomm Security1 with the firmware's fixed proof of possession. Device type 1 (phone). Flag 1 asks for unencrypted pushes. One AES-CTR stream covers requests and replies in order, so a lost reply ends the session.
2. SendUUID (32) with a stable phone ID. An unknown ID is refused until the owner double-presses the right scroll wheel. The physical approval is always required.
3. Subscribe (124) to fields 67 (regen) and 111 (battery), then refresh (48).
4. TryAction (28): action 5, switch type 1, state 10 to 14 for 0 to 100 %.

Regen raw values: 0 is 0 %, 1–50 is 25 %, 51–100 is 50 %, 101–150 is 75 %, 151–200 is 100 %.

## Rules

- An action is sent once per session and never repeated after a lost reply.
- A manual choice expires 60 seconds after selection. The last check before a write compares the request generation, the live Hold setting for automatic jobs, and the approved Commander. Claiming a manual choice consumes it before transmission. Late replies cannot clear a later choice.
- Turning Hold off or starting pairing cancels pending work. Pairing is read-only and disarms Hold even if pairing fails.
- Read and verify each have a four-second window. Keep collecting separate pushes for fields 67 and 111 within that window. Only a post-write regen sample can confirm a change.
- Hold acts only on a known reading.
- Only actions that set a fixed regen level are used, not toggles.

## Not verified on hardware

- Pairing, reading and setting from an ESP32.
- Free memory and connection time on the M5StickC Plus.
- Running together with BLE Button Bridge on one device. The Commander would then hold two links with the same Bluetooth address, which may not work. Use one firmware at a time.
- Whether the short connections disturb the phone apps in daily use.

Keep device logs, Bluetooth addresses, phone IDs and Wi-Fi credentials out of the repository.
