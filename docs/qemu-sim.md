# Running ZotBinsCore2 in QEMU

This branch runs ZotBinsCore2's real bin logic on an emulated ESP32 (Espressif's QEMU), with fake break-beam and ultrasonic sensors, and tests it on every push.

## Why I did this

Our boards are being re-laid out and are delayed, so right now the only way to run the main controller code is on a board we don't have yet. I wanted a way to check the firmware logic before the boards come in, so when they do, bring-up is about hardware problems and not firmware bugs.

It's opt-in. A normal build for a real board doesn't change (sim off, Bluetooth on).

## How it works

QEMU doesn't emulate GPIO pins, so the test acts as the sensors. I only replaced the two lowest-level pieces: the beam interrupt and the ultrasonic ping. Everything above that is Chad's code, untouched.

```
pytest types "beam 50"
  -> sim_console reads it from the serial port
  -> usage_sensor_sim_edge() puts a fake edge in the same queue the real beam ISR uses
  -> usage_wait() runs the real filters (noise, blocked beam, tumble)
  -> bin_task runs the stage table
  -> fullness stage pings the ultrasonic, which returns the distance pytest queued ("dist 450")
  -> real median + percent math, logs "item 1  fullness 46%"
pytest reads that line and checks it
```

The fake edges use exact timestamps from a sim clock, so the tests don't depend on how fast QEMU runs.

## What I changed

- `components/sim_console/` (new): reads `beam` and `dist` commands from the serial port
- `usage_sensor` and `fullness_sensor`: small sim hooks, only compiled when `CONFIG_ZB_SIM_SENSORS=y`
- `ble_link.c`: stub functions when Bluetooth is off. QEMU has no Bluetooth hardware, and BT init asserts and reboot loops there
- `main.c`: starts the sim console (it does nothing when sim is off)
- 3 `CMakeLists.txt`: `driver` changed to `esp_driver_gpio`, since `driver` is deprecated in ESP-IDF 6 (the new name also works on 5.5.1)
- `sdkconfig.qemu` (new): Bluetooth off, sim on, only for the QEMU build
- `pytest_zotbins_sim.py` (new): the tests
- `conftest.py` (new): fixes a Windows bug in pytest-embedded-qemu, which tries to launch `esptool.py` and can't find it on Windows
- `.github/workflows/qemu-tests.yml` (new): runs the tests on GitHub on every push

## Running it

In the ESP-IDF terminal (ESP-IDF PowerShell on Windows), in the repo folder:

```
idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.qemu" set-target esp32
idf.py build
pip install "pytest-embedded-idf~=2.0" "pytest-embedded-qemu~=2.0"
pytest pytest_zotbins_sim.py --embedded-services idf,qemu --target esp32 --app-path .
```

You should get `3 passed` in about 20 seconds.

To go back to a real board build, delete `sdkconfig` and the `build` folder, then run `idf.py set-target esp32` without the `-D` part.

Sim commands, in case you want to type them yourself:

- `beam <dur_ms> [gap_ms]`: an item blocks the beam for `dur_ms`, starting `gap_ms` after the last edge (1000 by default)
- `dist <mm> [mm ...]`: distances the next ultrasonic pings will return (up to 32)
- `dist none`: clears them, so the pings time out like a dead sensor

## What the tests check

| Test | What it checks |
|---|---|
| Item counts and fullness | One item gets counted once, and 450 mm shows as 46% full. With empty = 750 mm and full = 100 mm, that's 100 x (750 - 450) / 650 = 46.15 |
| Noise and tumble | A 5 ms glitch (under the 8 ms minimum) and the same item re-breaking the beam 200 ms later (inside the 400 ms window) don't count. The next real item is item 2, and there's no item 3 |
| Blocked beam, dead sensor | Blocking the beam for 5 s (over the 3 s max) isn't counted as an item. If the ultrasonic dies, the item still counts but fullness shows `(stale)` instead of a fake number |

To make sure the tests actually catch something, I planted bugs one at a time (tumble window 400 to 100 ms, glitch minimum 8 to 2 ms, median picking the smallest reading). Each one made its test fail.

## CI results (Nov 29, 2026)

- `qemu-tests` (mine): green on this branch, and red on a test branch where I set the tumble window to 100 ms
- `Build` (Chad's, ESP-IDF 5.5.1): green, so my changes still build on the team's version
- `Format` (Chad's clang-format check): green

## What this doesn't cover

- **Wi-Fi and Bluetooth.** QEMU has neither. Wi-Fi fails gracefully, and Bluetooth is off in the QEMU build.
- **Pins, wiring and timing.** This only tests logic. Whether the board actually connects the sensors to the pins in `board_pins.h` has to be checked in KiCad and on hardware.
- **The GPIO expander.** This follows `main`, which has no expander. If the beam ends up going through one, the sim hooks move into that driver, but the tests stay the same.
- **Bin size.** The 750 mm and 100 mm in `main.c` are marked "TODO: measure on the real bin". The fullness test uses whatever `main.c` says, so if those change, the expected 46% changes too.
- I ran the tests on ESP-IDF 6.1.1 (Linux and Windows). On 5.5.1 I only know it builds, from the `Build` workflow.

## Questions I still have

1. Is ZotBinsCore2 what the main controller will run after the relayout?
2. Are we staying on ESP-IDF 5.5.1 or moving to 6?
3. Is the GPIO expander staying? If the beam goes through it, will its INT pin be connected? The beam code timestamps each edge in an interrupt, so it needs one.
