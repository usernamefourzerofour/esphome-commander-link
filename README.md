# Commander Link for ESPHome

Read and set regenerative braking on a Tesla from Home Assistant, by letting an ESP32 talk directly to an Enhance Auto S3XY Commander over Bluetooth. It connects the way a phone does, so no virtual button is involved.

**0.2.1** shows the time to the next check, adds Hold controls to the M5Stick and remembers your settings across restarts and USB changes. It requests only the regen level from the Commander. This build has been tested in simulation and compiled with ESPHome 2026.12.2. In-car testing of these changes is still pending.

**Hold starts on at 100% on a new installation.** An upgrade keeps the saved switch state and selected level. If an earlier version switched Hold off when you unplugged USB, turn it on once to resume automatically in future.

![Simulated M5Stick screens showing the button guide, next check, level picker, Hold, pairing and USB removal](docs/screens.png)

## On the M5StickC Plus

Hold the device with the USB connector on the right. The arrows point to **A**, the large front button to the right of the screen, and **B**, the small button on the top edge. The power button is separate.

| Button | Action |
| --- | --- |
| Tap A | Check the car now |
| Hold A for three seconds, then release | Pair with the Commander |
| Tap B | Wake a dark screen. When lit and paired, open the blue level picker |
| Tap B in the picker | Cycle through 0, 25, 50, 75 and 100% |
| Tap A in the picker | Apply the displayed level and save it as the new Hold target |
| Hold B on the home screen for one second, then release | Review the saved target and the proposed change to Hold |
| Tap A on the amber Hold screen | Confirm the change. Tap B instead to cancel |
| Hold B for one second in the picker or wait ten seconds in either preview | Cancel without changing anything |

The large number on the home screen is the last reported regen level. **HOLD 25%** in the footer is the saved target. They can differ. **Next 0:42** means the next automatic check is due in 42 seconds. A manual check starts a new interval once the connection closes. **Checking...** and **Updating...** replace the countdown while the device is busy.

## Unplugging USB

After half a second without USB, the M5Stick pauses Hold, cancels pending requests and starts a 30-second countdown. It checks the paired car and requests 100% if needed. The reset leaves your saved target and Hold switch unchanged.

**Wait for Confirmed.** This requires a fresh reading of 100%. A sleeping car, a busy Commander or a flat M5Stick battery can prevent the reset. Close other Commander apps. If the screen shows a failure or no confirmation, verify the setting in the car. A reset is skipped during pairing and without an approved Commander.

Reconnecting USB cancels shutdown and any unsent reset. It cannot recall a write already sent. If Hold is enabled, the device checks the car and reapplies your saved level when needed, even after a restart. Starting on the internal battery alone sends no reset and leaves automatic Hold paused. Manual requests still work. A loss of USB power from any cause can start the countdown, including a switched outlet. Test with the car parked.

## What you get

| Entity | What it does |
| --- | --- |
| **Regen level** | The level the Commander reports, from 0 to 100% in 25% steps |
| **Set regen** | Send a one-time request and save the target for Hold |
| **Hold regen** | Checks regularly and sends the chosen level only when the car has a different one. On by default |
| **Check interval** | How often to connect, 60 seconds by default |
| **Status** | What happened last, in plain words |
| **Pair with Commander**, **Check now** | Buttons |

Hold regen runs on the device, so it also works in the car without Wi-Fi or a phone.
It can change a level set on your phone back to the selected level at the next check.
Turn it off before using another app to control regen. Turning it off cancels unsent
requests. You can still use **Set regen** afterwards.

## Install on an M5StickC Plus

Use ESPHome 2026.12.2 or newer for the tested M5Stick setup. This firmware replaces what is on the device, including [BLE Button Bridge](https://github.com/usernamefourzerofour/ble-button-bridge). Install that again to go back.

1. In **ESPHome Device Builder**, create a device or edit the one you have. Keep its name, Wi-Fi, API and OTA settings. Check that it uses `board: m5stick-c` and the `esp-idf` framework.
2. Add this entry to your existing packages.

```yaml
packages:
  link:
    url: https://github.com/usernamefourzerofour/esphome-commander-link
    ref: main
    files: [m5stickc-plus.yaml]
    refresh: always
```

3. Select **Save → Install**. Use USB the first time. For OTA updates, keep the unit awake on USB and use **Wirelessly**. A normal update keeps the existing pairing.

The package loads `components` from the same checkout. If your device YAML already has a sibling directory called `components`, ESPHome searches it first. For a local installation, extract this repository to a folder called `commander-link` next to your device YAML and use `link: !include commander-link/m5stickc-plus.yaml` under `packages`. ESPHome downloads the Inter font at build time.

For another ESP32 with Bluetooth, use `files: [commander-link.yaml]`.

## Pair

Do this once, parked and with the car awake.
Pairing is read-only. On first approval, the factory Hold setting stays enabled unless you switched it off. Pairing again turns Hold off and cancels pending commands so the old target cannot carry over to another Commander. Check your target before turning Hold back on.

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

Stay parked and switch **Hold regen** off for the first manual test. Compare **Regen level** with the S3XY app, then close the app. Choose another level under **Set regen** and check that **Status** says **Regen set**. Try **Hold regen** last.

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
- A completed check with no valid regen reading reports an unknown level. Automatic Hold waits for a valid reading.

## Develop

`tests/run.sh` runs the protocol, control, power and motion tests. `tests/build.sh` builds the firmware from the checkout. See [NOTES.md](NOTES.md) for the protocol.

## Credits

MIT licensed. The secure session code comes from [Wattline Embedded](https://github.com/cchvuth/wattline-embedded). Message formats also follow the S3XYCommander Swift library by Niklas. See [NOTICE.md](NOTICE.md).

Independent project, not affiliated with or endorsed by Tesla or Enhance Auto.
