# Running ZotBinsCore2 in QEMU

This branch runs ZotBinsCore2's real bin logic on an emulated ESP32 (Espressif's QEMU), with fake break-beam, ultrasonic and INA219 power sensors, plus a fake radio link to the camera module, and tests it on every push.

## Why I did this

Our boards are being re-laid out and are delayed, so right now the only way to run the main controller code is on a board we don't have yet. I wanted a way to check the firmware logic before the boards come in, so when they do, bring-up is about hardware problems and not firmware bugs.

It's opt-in. A normal build for a real board doesn't change (sim off, Bluetooth on).

## How it works

QEMU doesn't emulate GPIO pins, so the test acts as the sensors. For the beam and the ultrasonic I only replaced the two lowest-level pieces: the beam interrupt and the ultrasonic ping. Everything above that (the filters, the stage table, the fullness math) is Chad's code, untouched.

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

For the camera module, the plan from the meeting is ESP-NOW between the main controller and the camera module (an ESP32-S3), and Wi-Fi from the camera module to the server. QEMU has no radio, so I put ESP-NOW behind a small link (`components/zb_link`). On a real board it uses ESP-NOW. In QEMU every frame goes out as a `LINK> <hex>` line on the console and comes in with the `link <hex>` command, and the test acts as the radio. The frame format, retries and duplicate handling are the same code either way.

```
item passes the beam
  -> camera stage sends PHOTO_REQ(item)          (LINK> ... on the console)
  -> camera module acks it                       (the test, or the real camera module, sends it back)
  -> later the camera module sends RESULT(item, class) and main acks it
  -> main logs "camera: item 1  class 2  (87%)  photo 2443 bytes"
```

The camera stage is off by default on a real board (`CONFIG_ZB_CAMERA_LINK`), so the firmware behaves exactly like before until the camera module exists. The QEMU build turns it on. The code is compiled either way, so Chad's Build check still covers it.

The stage only waits for the ack, not the class, so a slow server never holds up counting the next item. If there's no ack it sends the same frame again (same seq), up to 3 sends in total, then gives up and the item still counts. The camera module side is its own repo (zb-camera-module), and its tests run both boards together.

## What I changed

- `components/sim_console/` (new): reads `beam` and `dist` commands from the serial port
- `usage_sensor` and `fullness_sensor`: small sim hooks, only compiled when `CONFIG_ZB_SIM_SENSORS=y`
- `ble_link.c`: stub functions when Bluetooth is off. QEMU has no Bluetooth hardware, and BT init asserts and reboot loops there
- `main.c`: starts the sim console (it does nothing when sim is off), adds the two power stages, and adds the camera stage first so the photo request goes out right when the item passes
- `components/power_sensor/` (new): my INA219 driver for Urmila's two V/I boards, plus the two stage hooks. Added the way `docs/adding_a_stage.md` says: own component, plain API, thin hooks, new fields and valid bits in `bin_types.h`, rows in the stage table
- `components/zb_link/` (new): the frame format and the link (ESP-NOW on a board, the console in QEMU). The same folder is in the camera module repo, keep them identical
- `components/camera_link/` (new): the camera stage. Sends the photo request, waits for the ack, resends, and logs the class when it comes back. Uses the `BIN_VALID_IMAGE` bit that was already in `bin_types.h`. Off by default (`CONFIG_ZB_CAMERA_LINK`), on in `sdkconfig.qemu`
- `zb_link_proto.py` (new): the frame format written again in Python, so the tests can play the camera module. Writing it separately from the C means a mismatch shows up as a failing test
- `board_pins.h`: placeholder I2C pins (21 SDA, 19 SCL) with the same kind of `_Static_assert` checks as the other pins
- 3 `CMakeLists.txt`: `driver` changed to `esp_driver_gpio`, since `driver` is deprecated in ESP-IDF 6 (the new name also works on 5.5.1)
- `sdkconfig.qemu` (new): Bluetooth off, sim on, fake INA219 on, fake radio on (with a 1 s ack timeout, since the test relays frames by hand), only for the QEMU build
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

You should get `8 passed` in about a minute.

To go back to a real board build, delete `sdkconfig` and the `build` folder, then run `idf.py set-target esp32` without the `-D` part.

Sim commands, in case you want to type them yourself:

- `beam <dur_ms> [gap_ms]`: an item blocks the beam for `dur_ms`, starting `gap_ms` after the last edge (1000 by default)
- `dist <mm> [mm ...]`: distances the next ultrasonic pings will return (up to 32)
- `dist none`: clears them, so the pings time out like a dead sensor
- `power <in|out> <bus_mV> <current_mA>`: what the fake INA219 on that V/I board sees (negative current = flowing backwards)
- `power <in|out> none`: that board stops answering on I2C
- `link <hex>`: a frame arrives over the "radio" (the tests build these with `zb_link_proto.py`)

## What the tests check

| Test | What it checks |
|---|---|
| Item counts and fullness | One item gets counted once, and 450 mm shows as 46% full. With empty = 750 mm and full = 100 mm, that's 100 x (750 - 450) / 650 = 46.15 |
| Noise and tumble | A 5 ms glitch (under the 8 ms minimum) and the same item re-breaking the beam 200 ms later (inside the 400 ms window) don't count. The next real item is item 2, and there's no item 3 |
| Blocked beam, dead sensor | Blocking the beam for 5 s (over the 3 s max) isn't counted as an item. If the ultrasonic dies, the item still counts but fullness shows `(stale)` instead of a fake number |
| Power in and out | Both V/I boards are found and calibrated at boot. 12 V and 850 mA reads as `12.000 V 850.0 mA 10200 mW`, and 5 V and 1500 mA reads as `5.000 V 1500.0 mA 7500 mW` (worked out by hand from the datasheet: 850 mA through 0.1 ohm is 85 mV, and 12 V x 0.85 A = 10.2 W) |
| Reverse current, dead board | -200 mA comes out negative. If the output board stops answering, its stage fails but the item and the other readings still go through |
| Camera request, ack, result | An item sends a photo request for that item. Once it's acked the stage passes, and the class that comes back later gets logged and acked. The same result arriving twice is logged once |
| Camera retry, then give up | If the first request gets lost, the resend has the same seq and gets acked on try 2. If the camera module never answers, the stage fails after 3 tries but the item still counts |
| Link drops bad frames | A frame with a bad CRC, a different format version, or over the 250 byte ESP-NOW limit gets dropped and logged |

To make sure the tests actually catch something, I planted bugs one at a time (tumble window 400 to 100 ms, glitch minimum 8 to 2 ms, median picking the smallest reading). Each one made its test fail. Same for the power driver: calibration off by 10x, bus voltage not shifted right by 3, current read as unsigned, and both boards set to address 0x40 (which is how the real boards are strapped today). Each one got caught.

For the camera link I planted these, and each failed a test: a resend getting a new seq number, no check for a repeated result, and the item number written big endian. In the camera module repo, the two-board test also caught the camera side bumping the format version without main.

## CI results (Dec 1, 2026, commit c644919)

- `qemu-tests` (mine): green on this branch. On Nov 29 it went red on a test branch where I set the tumble window to 100 ms, so I know it can fail
- `Build` (Chad's, ESP-IDF 5.5.1): green, so my changes still build on the team's version
- `Format` (Chad's clang-format check): green

## What this doesn't cover

- **Wi-Fi, Bluetooth and ESP-NOW.** QEMU has none of them. Wi-Fi fails gracefully, Bluetooth is off in the QEMU build, and the ESP-NOW part of `zb_link` only gets built, not run. Things only hardware can test: both boards being on the same Wi-Fi channel, the peer MAC (`CONFIG_ZB_LINK_PEER_MAC`, broadcast for now), range, and how long a real round trip takes.
- **Pins, wiring and timing.** This only tests logic. Whether the board actually connects the sensors to the pins in `board_pins.h` has to be checked in KiCad and on hardware.
- **The GPIO expander.** This follows `main`, which has no expander. If the beam ends up going through one, the sim hooks move into that driver, but the tests stay the same.
- **Bin size.** The 750 mm and 100 mm in `main.c` are marked "TODO: measure on the real bin". The fullness test uses whatever `main.c` says, so if those change, the expected 46% changes too.
- **The power sensors are faked inside the firmware.** The fake follows the datasheet, but it isn't real I2C traffic. The next step is a QEMU model of the INA219: set `CONFIG_ZB_SIM_INA219=n` and the driver's real I2C code runs against the emulated chip instead. Right now, with that off and no model yet, both power stages fail at boot and get disabled, and everything else keeps running.
- **Power settings are placeholders.** The addresses (0x40 in, 0x41 out) are the plan, but today both boards are 0x40 and the designer is changing it. The 100 uA current step covers the full range the chip starts in (3.2 A with 0.1 ohm) and should change once we know the max current per board. The I2C pins are made up because the newest main board doesn't have an I2C bus yet. The power stages don't have an off switch like the camera stage, so a real board built from this branch sets up I2C on 21 and 19 at boot (with no INA219 there, both stages fail at boot and switch off, and everything else runs). On the ESP-WROVER Custom board files I checked, 19 and 21 are camera data lines, so pick the real pins before flashing a board that still has the camera.
- **The camera flow is my assumption.** Request, ack, then the class later is how I read the meeting diagram. If the main controller has to wait for the class (for example to sort the item with the servos), the stage waits for the RESULT instead of the ack. That's a change in `camera_link.c`, and the frame format stays the same.
- The tests pass with ESP-IDF 6.1.1 (Linux and Windows) and 5.5.1 (Linux), and the real-board build compiles on both, so this doesn't decide the 5.5.1 vs 6 question either way.

## Changing the link later

- **New message type:** add it to the enum and `payload_len()` in `zb_link_msg.c`, the encode and decode cases, and `zb_link_proto.py`. Old firmware drops a type it doesn't know (`ESP_ERR_NOT_SUPPORTED`), so this doesn't need a version bump.
- **Changing an existing message:** bump `ZB_LINK_VERSION`. A board drops frames from a different version, so a half-updated pair fails loudly instead of misreading fields.
- `components/zb_link` and `zb_link_proto.py` are copied into the camera module repo. Change both copies in the same go. That repo's CI diffs them against this branch and fails if they drifted.

## Why I did it this way

I didn't make this up from scratch. Each piece is a pattern other people already use:

- **pytest + QEMU:** this is Espressif's own way to run ESP-IDF tests without a board (`pytest.mark.qemu` with pytest-embedded). The only addition is the sim console that feeds fake sensors.
- **Faking at the lowest layer:** Zephyr's I2C emulators work the same way as my INA219 fake. The real driver runs unchanged and talks to a fake chip's registers. In the discussion on Memfault's Renode testing post, someone who ported the Pebble firmware to QEMU says they had to write alternate drivers and service layers for it too.
- **A fake radio between two emulated boards:** Renode connects emulated boards through a virtual wireless medium (802.15.4 or BLE), and can lose packets based on range. Renode has the Espressif CPU cores, but I didn't find a ready-made ESP32 platform for it, and nothing for Wi-Fi or ESP-NOW, so the test does the same job at the message level.
- **Ack, resend and sequence numbers on top of ESP-NOW:** Espressif's ESP-NOW guide says delivery to the application isn't guaranteed, and recommends exactly this: ack received data, resend when the ack times out, and use a sequence number to drop duplicates.
- **Why not Wokwi:** Wokwi simulates the ESP32 down to the pins, with Wi-Fi and sensor parts, which QEMU can't. But its CI needs an account token, its CI minutes are capped per month by plan, and the simulation normally runs on Wokwi's servers. QEMU runs anywhere with no account, which matters for whoever takes this over. Wokwi could still be added later for pin-level tests.

## If someone else picks this up

- The branches are on my fork (BE-PH-5). If the team wants them under the zotbins organization, GitHub's repo transfer keeps the history, and old links redirect. After that, update the `ZBC2_REPO` line in the camera module repo's CI.
- Tested with ESP-IDF 5.5.1 and 6.1.1, Espressif QEMU `esp_develop_9.2.2_20260417`, pytest-embedded 2.9.3, clang-format 18.
- Everything QEMU-only sits behind a Kconfig switch (`ZB_SIM_SENSORS`, `ZB_SIM_INA219`, `ZB_LINK_SIM`, all in `sdkconfig.qemu`). Deleting `sdkconfig.qemu` and those `#if` blocks gives back the firmware with no sim code in it. Nothing in the real-board path depends on the tests.

## Questions I still have

1. Is ZotBinsCore2 what the main controller will run after the relayout?
2. Are we staying on ESP-IDF 5.5.1 or moving to 6?
3. Is the GPIO expander staying? If the beam goes through it, will its INT pin be connected? The beam code timestamps each edge in an interrupt, so it needs one.
4. Should power be read once per item (how I added it, as a stage) or on its own timer? And should the main controller do anything with it, like warn above a limit, or just report it?
5. What's the max current on each V/I board, and which I2C pins and addresses will the boards end up with?
6. Does the main controller need the class before the item moves on (for the servos), or is logging and publishing it enough?
7. For ESP-NOW: will both boards join the same Wi-Fi access point (that keeps them on the same channel), and how do we want to pair them (fixed MAC addresses, or broadcast)?
