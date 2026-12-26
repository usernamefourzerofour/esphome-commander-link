# Commander Link for ESPHome

Read and set regenerative braking on a Tesla from Home Assistant, by letting an ESP32 talk directly to an Enhance Auto S3XY Commander over Bluetooth. It connects the way a phone does, so no virtual button is involved.

**0.2.0** adds an on-device display, a regen picker, motion sleep and a 30-second shutdown sequence. The owner confirmed pairing and manual regen changes in the car with the previous firmware. The new features have been simulated and built with ESPHome 2026.12.2. Vehicle testing is still pending.

![Simulated M5Stick screens showing regen, the picker, pairing and USB removal](docs/screens.png)

## On the M5StickC Plus

**A** is the large front button. **B** is the small side button. The power button is separate.

| Button | Action |
| --- | --- |
| Tap A | Check the car now |
| Hold A for three seconds, then release | Pair with the Commander |
| Tap B | Wake a dark screen. When lit and paired, open the blue level picker |
| Tap B in the picker | Cycle through 0, 25, 50, 75 and 100% |
| Tap A in the picker | Confirm through the same **Set regen** control as Home Assistant |
| Hold B for one second or wait ten seconds | Cancel the preview without sending anything |

The green display shows the last reported regen level. **CAR** is the car battery. **HOLD** means the device will enforce the selected target. The blue display is a preview. Confirming it also changes the target used by Hold.

## Unplugging USB

After half a second without USB, the M5Stick turns **Hold regen** off, cancels pending requests and starts a 30-second countdown. It checks the paired car and requests 100% if needed. The device remembers your preferred level but leaves Hold off, even after you plug it back in.

**Wait for Confirmed.** This requires a fresh reading of 100%. A sleeping car, a busy Commander or a flat M5Stick battery can prevent the reset. Close other Commander apps. If the screen shows a failure or no confirmation, verify the setting in the car. A reset is skipped during pairing and without an approved Commander.

Reconnecting USB cancels shutdown and any unsent reset. It cannot recall a write already sent. Starting on battery alone sends no reset. A loss of USB power from any cause can start the countdown, including a switched outlet. Test with the car parked.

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

Use ESPHome 2026.12.2 or newer for the tested M5Stick setup. This firmware replaces what is on the device, including [BLE Button Bridge](https://github.com/usernamefourzerofour/ble-button-bridge). Install that again to go back.

1. In **ESPHome Device Builder**, create a device or edit the one you have. Keep its name, Wi-Fi, API and OTA settings. Check that it uses `board: m5stick-c` and the `esp-idf` framework.
2. For private GitHub access, store a fine-grained token with read-only **Contents** permission for this repository as `commander_github_token` in ESPHome's `secrets.yaml`. Set `github_username` there too. Keep the token and local ESPHome cache private. Add the following entry to your existing packages. For a public checkout omit the two credential lines.

```yaml
packages:
  link:
    url: https://github.com/usernamefourzerofour/esphome-commander-link
    username: !secret github_username
    password: !secret commander_github_token
    ref: main
    files: [m5stickc-plus.yaml]
    refresh: always
```

3. Select **Save → Install**. Use USB the first time. For OTA updates, keep the unit awake on USB and use **Wirelessly**. A normal update keeps the existing pairing.

The package loads `components` from the same checkout. If your device YAML already has a sibling directory called `components`, ESPHome searches it first. To install without a GitHub token, extract this repository to a folder called `commander-link` next to your device YAML and use `link: !include commander-link/m5stickc-plus.yaml` under `packages`. ESPHome downloads the Inter font at build time.

For another ESP32 with Bluetooth, use `files: [commander-link.yaml]`.

## Pair

Do this once, parked and with the car awake.
Starting pairing clears pending commands and turns **Hold regen** off. Changes made
during pairing are not sent. After pairing, check the selected level before turning
**Hold regen** back on.

1. Close the S3XY app and other apps that use the Commander.
2. Press **Pair with Commander** in Home Assistant, or hold the front button on the M5Stick for 3 seconds and let go.
3. Wait while the display says **Searching** or **Connecting**. When the right roller turns amber and **Double-click** appears, press the right steering wheel scroll button twice. The LED blinks and the screen counts down the actual one-minute window. An already authorized device may skip this step.
4. **Status** shows **Paired** and **Regen level** appears.

If several Commanders are nearby, add the right one to your YAML:

```yaml
commander_link:
  mac_address: AA:BB:CC:DD:EE:FF
```

## First test

Stay parked and leave **Hold regen** off. Compare **Regen level** with the S3XY app, then close the app. Choose another level under **Set regen** and check that **Status** says **Regen set**. Try **Hold regen** last.

Regen changes how the car slows down when you lift your foot. Be ready to brake, and set the level you are used to if anything feels wrong.

## Sleep and wake

| Home Assistant setting | Default | Meaning |
| --- | --- | --- |
| **Screen timeout** | 60 seconds | Backlight only. Zero keeps it on while awake |
| **Sleep when stationary** | On | Enter deep sleep even with USB attached |
| **Stillness sleep delay** | 10 minutes | Adjustable from 1 to 120 minutes |
| **Wake motion threshold** | 16 | Higher values require stronger motion to wake. Range 1 to 64 |
| **Stillness sleep remaining** | Diagnostic | Seconds until sleep, unknown when disabled or without valid samples |

Move the unit or press B to wake it. USB changes also wake it. During deep sleep the M5Stick cannot talk to Home Assistant or maintain Hold. The motion sensor measures vibration and can miss smooth travel. It cannot tell whether the car is parked. Disable stationary sleep when testing at a bench.

## Good to know

- The Commander accepts one phone-like connection at a time. This device connects for a few seconds and lets go. While it is connected, the phone apps cannot connect, and the other way round. Raise **Check interval** if that gets in the way.
- **Regen sent, but the car did not confirm it** means the Commander accepted the request but no matching reading arrived. Hold regen pauses for 10 minutes after three of those in a row.
- A new selection replaces any pending one. Manual requests expire after 60 seconds, even if the device is still connecting. A command already sent cannot be recalled.
- The battery and regen readings can arrive separately. A completed check marks a missing or invalid reading as unknown without clearing the other reading.

## Develop

`tests/run.sh` runs the protocol, control, power and motion tests. `tests/build.sh` builds the firmware from the checkout. See [NOTES.md](NOTES.md) for the protocol.

## Credits

MIT licensed. The secure session code comes from [Wattline Embedded](https://github.com/cchvuth/wattline-embedded). Message formats also follow the S3XYCommander Swift library by Niklas. See [NOTICE.md](NOTICE.md).

Independent project, not affiliated with or endorsed by Tesla or Enhance Auto.
