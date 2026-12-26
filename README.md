# Commander Link for ESPHome

Read and set regenerative braking on a Tesla from Home Assistant, by letting an ESP32 talk directly to an Enhance Auto S3XY Commander over Bluetooth. It connects the way a phone does, so no virtual button is involved.

> **Version 0.1.1** builds for M5StickC Plus with ESPHome 2026.12.2 and passes simulated Commander tests. It has not been tested in a vehicle.

## What you get

| Entity | What it does |
| --- | --- |
| **Regen level** | The level the Commander reports: 0, 25, 50, 75 or 100 % |
| **Set regen** | Choose a level. It is sent once |
| **Hold regen** | Checks regularly and sends the chosen level only when the car has a different one. Off by default |
| **Check interval** | How often to connect, 60 seconds by default |
| **Car battery** | State of charge |
| **Status** | What happened last, in plain words |
| **Pair with Commander**, **Check now** | Buttons |

Hold regen runs on the device, so it also works in the car without Wi-Fi or a phone.
It can change a level set on your phone back to the selected level at the next check.
Turn it off before using another app to control regen. Turning it off cancels unsent
requests. You can still use **Set regen** afterwards.

## Install on an M5StickC Plus

Needs ESPHome 2026.11 or newer. This firmware replaces what is on the device, including [BLE Button Bridge](https://github.com/usernamefourzerofour/ble-button-bridge). Install that again to go back.

1. In **ESPHome Device Builder**, create a device or edit the one you have. Keep its name, Wi-Fi, API and OTA settings. Check that it uses `board: m5stick-c` and the `esp-idf` framework.
2. Replace any existing `packages:` block with this one:

```yaml
packages:
  link:
    url: https://github.com/usernamefourzerofour/esphome-commander-link
    ref: main
    files: [m5stickc-plus.yaml]
    refresh: always
```

3. Select **Save → Install**. Use USB the first time.

For another ESP32 with Bluetooth, use `files: [commander-link.yaml]`.

## Pair

Do this once, parked and with the car awake.
Starting pairing clears pending commands and turns **Hold regen** off. Changes made
during pairing are not sent. After pairing, check the selected level before turning
**Hold regen** back on.

1. Close the S3XY app and other apps that use the Commander.
2. Press **Pair with Commander** in Home Assistant, or hold the front button on the M5Stick for 3 seconds and let go.
3. When **Status** asks for it, or the red LED blinks, double-press the **right scroll wheel**. You have a minute.
4. **Status** shows **Paired** and **Regen level** appears.

If several Commanders are nearby, add the right one to your YAML:

```yaml
commander_link:
  mac_address: AA:BB:CC:DD:EE:FF
```

## First test

Stay parked and leave **Hold regen** off. Compare **Regen level** with the S3XY app, then close the app. Choose another level under **Set regen** and check that **Status** says **Regen set**. Try **Hold regen** last.

Regen changes how the car slows down when you lift your foot. Be ready to brake, and set the level you are used to if anything feels wrong.

## Good to know

- The Commander accepts one phone-like connection at a time. This device connects for a few seconds and lets go. While it is connected, the phone apps cannot connect, and the other way round. Raise **Check interval** if that gets in the way.
- **Regen sent, but the car did not confirm it** means the Commander accepted the request but no matching reading arrived. Hold regen pauses for 10 minutes after three of those in a row.
- A new selection replaces any pending one. Manual requests expire after 60 seconds, even if the device is still connecting. A command already sent cannot be recalled.
- The battery and regen readings can arrive separately. A completed check marks a missing or invalid reading as unknown without clearing the other reading.
- The M5StickC Plus powers off 30 seconds after USB power disappears and starts again when it returns. Its screen stays off.

## Develop

`tests/run.sh` runs the protocol tests. `tests/build.sh` builds the firmware from the checkout. See [NOTES.md](NOTES.md) for the protocol.

## Credits

MIT licensed. The secure session code comes from [Wattline Embedded](https://github.com/cchvuth/wattline-embedded). Message formats also follow the S3XYCommander Swift library by Niklas. See [NOTICE.md](NOTICE.md).

Independent project, not affiliated with or endorsed by Tesla or Enhance Auto.
