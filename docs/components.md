# Components

One section per component: what it is for, what it exposes, and the behaviour
worth knowing before you change it.

---

## `bin_types`

The shared data contract — `bin_reading_t` and `bin_stage_t` — and nothing else.
No source file, just a header.

It exists so that sensors and the pipeline can agree on a type without
depending on each other. It requires no component and every other component may
require it. Keep it that way: the moment `bin_types` includes a sensor header,
the dependency graph has a cycle in it.

See [architecture.md](architecture.md#the-data-contract) for the types.

---

## `usage_sensor`

The breakbeam item counter, and the trigger for everything else.

```c
esp_err_t usage_sensor_init(const usage_cfg_t *cfg);
bool      usage_wait(uint32_t *count_out, int64_t *t_us_out, TickType_t timeout);
uint32_t  usage_count(void);
```

This is deliberately **not** a stage. It is the loop condition of `bin_task`;
nothing in the chain runs until it reports a validated item.

### How an item is recognised

The GPIO is configured `GPIO_INTR_ANYEDGE`. The ISR timestamps each edge, reads
the current pin level, and queues both. `usage_wait()` runs the state machine:

```
IDLE   ── beam broken ──▶  remember t_break, state = BROKEN
BROKEN ── beam restored ─▶ duration = now - t_break
                           < min_break_ms   -> noise, drop
                           > max_break_ms   -> obstruction, log and drop
                           within refractory of the last item -> same item, drop
                           otherwise        -> count it, return true
```

Three consequences worth understanding:

- **The event fires when the beam is restored**, not when it breaks — so the
  item has already passed. The settle delay on the next stage is measured from
  the right instant. The old firmware sampled weight and distance while the item
  was still in mid-air.
- **`min_break_ms` / `max_break_ms` bound what counts as an object.** Below the
  minimum is electrical noise; above the maximum is a bag leaning on the
  emitter, not a disposal.
- **`refractory_ms` collapses bounce.** A tumbling bottle breaks the beam three
  or four times. The old firmware counted that as four items and fired the
  manager four times.

The ISR re-reads the pin level rather than inferring it from the edge type, so
a dropped edge self-corrects — the task always learns the *current* beam state.

### Defaults

Set in `main/main.c`. `min_break_ms 8`, `max_break_ms 3000`, `refractory_ms 400`.
These are starting points and have not been checked against the real sensor.

---

## `fullness_sensor`

HC-SR04 ultrasonic distance, converted to a fullness percentage. Runs as a
pipeline stage.

```c
esp_err_t fullness_sensor_configure(const fullness_cfg_t *cfg);
esp_err_t fullness_read(float *pct_out);

esp_err_t fullness_stage_init(void);
esp_err_t fullness_stage_run(bin_reading_t *r);
```

### Why this driver is written by hand

The obvious choice is esp-idf-lib's `ultrasonic` component, which the previous
firmware used. It busy-waits inside `portENTER_CRITICAL` for the *entire*
measurement — at the old `max_distance` of 1000 cm, roughly 58 ms with
interrupts disabled on that core. That reliably drops breakbeam edges.

Here, only the 10 µs trigger pulse sits in a critical section; the echo poll
runs with interrupts enabled. The tradeoff is that a preemption mid-echo
overshoots and reads too far — which the median absorbs. A lost item would not
be recoverable.

### Revisit this when testing on hardware

The polling approach is a deliberate middle path, not the end state. Two ways to
remove the preemption weakness entirely, to be weighed once there is a real
sensor to measure against:

1. **ISR-timed echo.** `GPIO_INTR_ANYEDGE` on the echo pin, timestamp both edges
   in the ISR, task blocks on a queue. No polling, no critical section, and the
   same pattern `usage_sensor` already uses.
2. **MCPWM capture.** The echo pulse is timed in hardware with no CPU
   involvement at all. ESP-IDF ships a worked example at
   `examples/peripherals/mcpwm/mcpwm_capture_hc_sr04`. Most accurate, most
   hardware-specific.

**The signal to act on** is the burst-spread warning this component already
emits. If `burst spread NNmm exceeds ...` appears routinely rather than
occasionally, preemption during the echo poll is a likely cause and option 1 is
worth the afternoon.

**Prior art, with a caveat.** The old firmware's branch
`origin/feature/fullnessthreadsafety` (commits `28fdf66`, `b660566`, `55bd5dc`)
already attempted option 1 and got the architecture right — ISR timestamps into
a queue, task waits on an event group, critical section removed. It was never
merged. Read it for the shape, do not lift it: it passes a microsecond constant
through `pdMS_TO_TICKS` so the timeout is 1000x too long, calls `RETURN_CRITICAL`
on a spinlock it no longer takes, logs over UART between the trigger pulse and
the echo wait, and keeps its state in globals despite a per-device API.

An earlier attempt was abandoned in Nov 2024 with the commit message *"abandoned
interrupt scheme in favor of ultrasonic library already implementing
interrupts"* — which is not true of that library; it busy-polls. Worth knowing
so the same wrong turn is not taken a third time.

### Median, not mean

Each call takes `samples` readings `gap_ms` apart, discards the ones that
errored, and takes the **median** of the rest. Fewer than three usable readings
returns `ESP_ERR_TIMEOUT`; a burst whose spread exceeds `max_spread_mm` logs a
warning but still returns the median.

A single spurious long reading off tilted trash is the normal HC-SR04 failure
mode in a bin. A median ignores it; a mean does not.

### Calibration

```c
pct = 100 * (d_empty_mm - measured) / (d_empty_mm - d_full_mm)
```

- `d_empty_mm` — sensor face to the bin floor, bin empty
- `d_full_mm` — sensor face to the trash surface at the "full" line

Both are **physical properties of a specific bin** and must be measured. The old
firmware divided by the sensor's 400 cm maximum range instead, which made an
empty 50 cm bin read about 87% full.

> ⚠️ The values in `main/main.c` are placeholders (750 / 100) with TODOs.
> Fullness output is meaningless until they are measured. These belong in NVS
> eventually, so one firmware image serves every bin and recalibration is a
> field operation rather than a rebuild.

---

## `wifi_svc`

Station-mode Wi-Fi that comes up at boot and stays up.

```c
esp_err_t wifi_svc_start(const wifi_svc_cfg_t *cfg);
bool      wifi_svc_is_connected(void);
bool      wifi_svc_wait_connected(TickType_t timeout);
esp_err_t wifi_svc_get_ip(char *out, size_t len);
esp_err_t wifi_svc_stop(void);
```

`wifi_svc_start()` returns as soon as the attempt is under way — it does not
block on association. Callers that need the link either poll
`wifi_svc_is_connected()` or wait with a timeout they are willing to lose.
**Nothing in the acquisition path may wait on it.**

On disconnect it reconnects with exponential backoff, 1 s doubling to a 30 s
ceiling, reset on a successful connection. The backoff is armed on an
`esp_timer` one-shot rather than slept inline, because the handler runs on the
default event loop task and blocking it would stall every other system event.

Credentials come from Kconfig (`CONFIG_ZB_WIFI_SSID` / `CONFIG_ZB_WIFI_PASSWORD`),
not from source. See [configuration.md](configuration.md#wi-fi-credentials).

Power save is set to `WIFI_PS_MIN_MODEM`, which cuts idle current and hands the
BT controller air time on the shared radio.

---

## `ble_link`

A BLE peripheral that advertises and waits. No GATT services yet.

```c
esp_err_t   ble_link_start(const char *name);   // NULL -> derive from MAC
bool        ble_link_is_advertising(void);
const char *ble_link_name(void);
esp_err_t   ble_link_stop(void);
```

NimBLE, not Bluedroid — roughly 30 KB less RAM and much less flash, and the
supported host for a BLE-only design.

Named `ble_link` rather than `ble_svc` because NimBLE already owns the
`ble_svc_*` namespace for its own GAP and GATT service layer.

Passing `NULL` derives the advertised name from the last two bytes of the base
MAC — `ZotBin-3F2A` — so bins are distinguishable on air without per-device
builds. The previous firmware hardcoded one MQTT client ID for every bin, which
meant two bins would kick each other off the broker.

Advertising is connectable and generally discoverable, and restarts on
disconnect. It begins from the host sync callback, not from `ble_link_start()`,
because the controller is not usable until then.

To add a service later: register it before calling `ble_link_start()`. Nothing
in this component needs to change.

---

## `main`

`app_main`, the stage table, `bin_task`, and `board_pins.h`.

The application owns the *policy* — which stages run, in what order, with what
settle time — while components stay dumb drivers that know nothing about each
other. That is what keeps the dependency graph acyclic without anyone having to
think about it.

`board_pins.h` holds every pin assignment in one file with `_Static_assert`s for
the checks a compiler can make: input-only pins, the GPIO36/39 interrupt errata,
and duplicate assignment. It also lists the pins reserved for SPI flash and
strapping, which is where the old firmware's GPIO2 boot failures came from.
