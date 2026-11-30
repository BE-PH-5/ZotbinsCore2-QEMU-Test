# Running ZotBinsCore2 in QEMU

This branch runs ZotBinsCore2's real bin logic on an emulated ESP32 (Espressif's QEMU), with fake break-beam, ultrasonic and INA219 power sensors, and tests it on every push.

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

For the power sensors I faked the chip one level lower, at its registers. `power in 12000 850` tells a fake INA219 that it sees 12 V and 850 mA. It works out its shunt, current and power registers the way the datasheet says the real chip does (using the calibration value my driver wrote to it), and my driver reads and decodes those registers like it would on real I2C. So the driver's math gets tested, not just copied.

## What I changed

- `components/sim_console/` (new): reads `beam` and `dist` commands from the serial port
- `usage_sensor` and `fullness_sensor`: small sim hooks, only compiled when `CONFIG_ZB_SIM_SENSORS=y`
- `ble_link.c`: stub functions when Bluetooth is off. QEMU has no Bluetooth hardware, and BT init asserts and reboot loops there
- `main.c`: starts the sim console (it does nothing when sim is off), and adds the two power stages
- `components/power_sensor/` (new): my INA219 driver for Urmila's two V/I boards, plus the two stage hooks. Added the way `docs/adding_a_stage.md` says: own component, plain API, thin hooks, new fields and valid bits in `bin_types.h`, rows in the stage table
- `board_pins.h`: placeholder I2C pins (21 SDA, 19 SCL) with the same kind of `_Static_assert` checks as the other pins
- 3 `CMakeLists.txt`: `driver` changed to `esp_driver_gpio`, since `driver` is deprecated in ESP-IDF 6 (the new name also works on 5.5.1)
- `sdkconfig.qemu` (new): Bluetooth off, sim on, fake INA219 on, only for the QEMU build
- `pytest_zotbins_sim.py` (new): the tests
- `conftest.py` (new): fixes a Windows bug in pytest-embedded-qemu, which tries to launch `esptool.py` and can't find it on Windows
- `.github/workflows/qemu-tests.yml` (new): runs the tests on GitHub on every push

## Running it

In the ESP-IDF terminal (ESP-IDF PowerShell on Windows), in the repo folder:

```
idf.py "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.qemu" set-target esp32
idf.py build
pip install "pytest-embedded-idf~=2.0" "pytest-embedded-qemu~=2.0"
pytest pytest_zotbins_sim.py --embedded-services idf,qemu --target esp32 --app-path . -v
```
The whole -D argument is in quotes on purpose. Without them PowerShell can mangle it, sdkconfig.qemu gets skipped, and Bluetooth crashes the boot in a loop.

You should get `5 passed` in about 30 seconds.

To go back to a real board build, delete `sdkconfig` and the `build` folder, then run `idf.py set-target esp32` without the `-D` part.

Sim commands, in case you want to type them yourself:

- `beam <dur_ms> [gap_ms]`: an item blocks the beam for `dur_ms`, starting `gap_ms` after the last edge (1000 by default)
- `dist <mm> [mm ...]`: distances the next ultrasonic pings will return (up to 32)
- `dist none`: clears them, so the pings time out like a dead sensor
- `power <in|out> <bus_mV> <current_mA>`: what the fake INA219 on that V/I board sees (negative current = flowing backwards)
- `power <in|out> none`: that board stops answering on I2C

## What the tests check

| Test | What it checks |
|---|---|
| Item counts and fullness | One item gets counted once, and 450 mm shows as 46% full. With empty = 750 mm and full = 100 mm, that's 100 x (750 - 450) / 650 = 46.15 |
| Noise and tumble | A 5 ms glitch (under the 8 ms minimum) and the same item re-breaking the beam 200 ms later (inside the 400 ms window) don't count. The next real item is item 2, and there's no item 3 |
| Blocked beam, dead sensor | Blocking the beam for 5 s (over the 3 s max) isn't counted as an item. If the ultrasonic dies, the item still counts but fullness shows `(stale)` instead of a fake number |
| Power in and out | Both V/I boards are found and calibrated at boot. 12 V and 850 mA reads as `12.000 V 850.0 mA 10200 mW`, and 5 V and 1500 mA reads as `5.000 V 1500.0 mA 7500 mW` (worked out by hand from the datasheet: 850 mA through 0.1 ohm is 85 mV, and 12 V x 0.85 A = 10.2 W) |
| Reverse current, dead board | -200 mA comes out negative. If the output board stops answering, its stage fails but the item and the other readings still go through |

To make sure the tests actually catch something, I planted bugs one at a time (tumble window 400 to 100 ms, glitch minimum 8 to 2 ms, median picking the smallest reading). Each one made its test fail. Same for the power driver: calibration off by 10x, bus voltage not shifted right by 3, current read as unsigned, and both boards set to address 0x40 (which is how the real boards are strapped today). Each one got caught.

## CI results (Nov 29, 2026)

- `qemu-tests` (mine): green on this branch, and red on a test branch where I set the tumble window to 100 ms
- `Build` (Chad's, ESP-IDF 5.5.1): green, so my changes still build on the team's version
- `Format` (Chad's clang-format check): green

## What this doesn't cover

- **Wi-Fi and Bluetooth.** QEMU has neither. Wi-Fi fails gracefully, and Bluetooth is off in the QEMU build.
- **Pins, wiring and timing.** This only tests logic. Whether the board actually connects the sensors to the pins in `board_pins.h` has to be checked in KiCad and on hardware.
- **The GPIO expander.** This follows `main`, which has no expander. If the beam ends up going through one, the sim hooks move into that driver, but the tests stay the same.
- **Bin size.** The 750 mm and 100 mm in `main.c` are marked "TODO: measure on the real bin". The fullness test uses whatever `main.c` says, so if those change, the expected 46% changes too.
- **The power sensors are faked inside the firmware.** The fake follows the datasheet, but it isn't real I2C traffic. The next step is a QEMU model of the INA219 (practice problem P15): set `CONFIG_ZB_SIM_INA219=n` and the driver's real I2C code runs against the emulated chip instead. Right now, with that off and no model yet, both power stages fail at boot and get disabled, and everything else keeps running.
- **Power settings are placeholders.** The addresses (0x40 in, 0x41 out) are the plan, but today both boards are 0x40 and the designer is changing it. The 100 uA current step covers the full range the chip starts in (3.2 A with 0.1 ohm) and should change once we know the max current per board. The I2C pins are made up because the newest main board doesn't have an I2C bus yet.
- I ran the tests on ESP-IDF 6.1.1 (Linux and Windows). On 5.5.1 I only know it builds, from the `Build` workflow.

## Questions I still have

1. Is ZotBinsCore2 what the main controller will run after the relayout?
2. Are we staying on ESP-IDF 5.5.1 or moving to 6?
3. Is the GPIO expander staying? If the beam goes through it, will its INT pin be connected? The beam code timestamps each edge in an interrupt, so it needs one.
4. Should power be read once per item (how I added it, as a stage) or on its own timer? And should the main controller do anything with it, like warn above a limit, or just report it?
5. What's the max current on each V/I board, and which I2C pins and addresses will the boards end up with?
