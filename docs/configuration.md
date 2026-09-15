# Configuration

## Build environment

Two things about this project's setup are not obvious and will waste your
afternoon otherwise.

**ESP-IDF will not run under Git Bash / MSys.** `export.sh` rejects it outright
with `ERROR: MSys/Mingw is not supported`. Use PowerShell.

**The Python venv must be pinned.** `export.ps1` picks the virtualenv from
whatever `python` is on PATH. If that is 3.14 it looks for `idf5.5_py3.14_env`,
does not find it, and gives up — even though `idf5.5_py3.11_env` is installed
and fine.

```powershell
$env:IDF_PYTHON_ENV_PATH="C:\Users\<you>\.espressif\python_env\idf5.5_py3.11_env"
. C:\Users\<you>\esp\v5.5.1\esp-idf\export.ps1
idf.py build
```

Built and tested against **ESP-IDF v5.5.1**, target **esp32**.

`.devcontainer/Dockerfile` is pinned to `espressif/idf:release-v5.5` to match.
It previously floated on `:latest`, which would silently move a rebuilt
container to a different ESP-IDF than the host, CI and `sdkconfig.defaults` are
built against. Change all four together.

## `sdkconfig.defaults` vs `sdkconfig`

`sdkconfig.defaults` is committed and is the real configuration. `sdkconfig` is
generated from it, is machine-local, and **must not be committed** — that is
exactly how Wi-Fi credentials leaked out of the previous firmware's repository.

To pick up a change to `sdkconfig.defaults`, delete `sdkconfig` and rebuild.
`idf.py menuconfig` edits `sdkconfig` only; anything worth sharing should be
copied into `sdkconfig.defaults` by hand.

## Wi-Fi credentials

Kconfig, not source:

```
idf.py menuconfig  →  ZotBins Wi-Fi  →  Wi-Fi SSID / Wi-Fi password
```

Both default to empty. With no SSID set, `wifi_svc_start()` logs
`no SSID configured` and returns `ESP_ERR_INVALID_ARG`; `radios_start()` treats
that as a warning and carries on. The bin still counts items. BLE is unaffected.

## Flash layout

`partitions.csv`:

| Name | Type | Offset | Size |
|---|---|---|---|
| `nvs` | data | 0x9000 | 0x6000 |
| `phy_init` | data | 0xf000 | 0x1000 |
| `factory` | app | 0x10000 | 0x300000 (3 MB) |

> ⚠️ **This assumes a 4 MB module.** Most ESP32-WROVERs have 4 MB, but confirm
> with `esptool.py flash_id` before flashing. Writing a 3 MB partition table to
> a 2 MB part fails.

The scaffold's original 2 MB / 1 MB-app layout does not have workable headroom:
the image with Wi-Fi and BLE is already ~938 KB, which is 92% of a 1 MB
partition before weight, publishing or OTA exist.

There is a single `factory` app and no OTA slots. Moving to `ota_0`/`ota_1`
later shifts offsets and needs a full reflash — normal, but do it before bins
are deployed rather than after.

## Radio configuration

Wi-Fi and BLE share one 2.4 GHz radio.

- `CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y` — software coexistence arbitrates air
  time between the two stacks. Without it they corrupt each other.
- `CONFIG_BT_NIMBLE_ENABLED=y` — NimBLE rather than Bluedroid.
- `CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1` — one central at a time is enough for a
  bin, and each slot costs RAM.
- `WIFI_PS_MIN_MODEM` is set in `wifi_svc.c`, not Kconfig.

## Runtime safety

A deployed bin has nobody watching the console, so failures must be loud,
self-describing and self-recovering.

| Setting | Effect |
|---|---|
| `CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT=y` | Panic reboots instead of halting at a prompt forever |
| `CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY=y` | Stack overflow becomes a panic naming the task, not silent corruption |
| `CONFIG_ESP_TASK_WDT_EN=y`, `CONFIG_ESP_TASK_WDT_TIMEOUT_S=10` | A wedged task is caught rather than leaving the bin alive but unresponsive |

The canary is the one that earns its keep here. Every pipeline stage runs on
`bin_task`'s 3584-byte stack, so stack exhaustion is the failure most likely to
appear as stages are added — see
[adding_a_stage.md](adding_a_stage.md#what-to-watch).

## Memory

Measured with both radios enabled, `idf.py size`:

| | |
|---|---|
| Binary | 959,669 B (938 KB), 69% of the app partition free |
| Static DRAM | 47,132 B of 124,580 (37.8%) |
| Heap remaining | ~77 KB before runtime allocation |

That last figure is the one to watch. Wi-Fi association and NimBLE advertising
both allocate from the heap at runtime, and ~77 KB is comfortable but not
generous. `app_main` logs free heap at the start and end of startup — read those
two lines on first boot.

If it gets tight, the cheapest reductions are
`CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM`, `CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM`,
and NimBLE's ACL buffer count.

## Pins

All assignments live in `main/board_pins.h` with `_Static_assert`s for the
mechanical checks.

| Pin | Use |
|---|---|
| GPIO18 | Breakbeam input (interrupt) |
| GPIO22 | Ultrasonic trigger |
| GPIO23 | Ultrasonic echo |

Reserved, do not reuse: GPIO6–11 (SPI flash), GPIO2 and GPIO12 (strapping pins —
GPIO2 is where the old firmware put HX711 data and caused boot failures),
GPIO34–39 (input only, no pull-ups), GPIO36/39 (interrupt errata with Wi-Fi).
