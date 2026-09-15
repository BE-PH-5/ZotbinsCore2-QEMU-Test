# Architecture

## The shape of the system

One trigger, then an ordered chain:

```
  breakbeam ─▶ ISR ─▶ edge queue ─▶ [bin_task] ─▶ stage ─▶ stage ─▶ ...
                                        │
                                        └─ fullness, then weight, publish, ...
```

Everything about the design follows from one observation: the order is always
the same. An item is disposed, *then* we measure it. There is no case where
fullness is interesting without a disposal having happened first.

So the chain is literal. `usage_wait()` is the loop condition of `bin_task`, and
every measurement after it is a row in a table the task walks in order.
Usage-first is not a convention anyone has to remember; it is the control flow.

## Execution model

| | Priority | Stack | What it does |
|---|---|---|---|
| Breakbeam ISR | — | — | Timestamps a beam edge, queues it, returns |
| `bin_task` | 5 | 3584 B | Drains the edge queue, runs the stage chain |
| NimBLE host | (IDF default) | — | Owned by `nimble_port_freertos_init()` |
| Wi-Fi / event loop | (IDF default) | — | Owned by ESP-IDF |

One application task. Splitting acquisition across several tasks would buy
concurrency the hardware cannot use — the chain is inherently sequential — at
the cost of synchronisation between them.

### Why the ISR only timestamps

The ISR reads the clock, reads the pin, and pushes both onto a queue. Nothing
else: no counting, no logging, no event group.

The timestamp has to be taken there. If `bin_task` stamped edges instead, an
edge that sat in the queue while the chain ran — 2 seconds, easily — would be
stamped on arrival, sail through the 400 ms refractory check, and double-count
the item.

This is also what makes a single task safe. While `bin_task` is off waiting for
an item to settle and pinging the ultrasonic, the ISR keeps firing and the queue
keeps filling. Nothing is lost and no timing is corrupted; the next
`usage_wait()` drains the backlog with the original timestamps intact.

## The data contract

`bin_types.h` defines two types and depends on nothing. Sensors depend on it; it
depends on no sensor. That is what keeps the component graph acyclic.

```c
typedef struct {
    uint32_t count;        // always valid
    int64_t  t_mono_us;    // ISR timestamp of the disposal
    uint32_t valid;        // bitmask: which fields below are real
    float    fullness_pct;
    float    weight_g;
} bin_reading_t;
```

Plain data, no pointers, no ownership. It is copied by value, so there is no
buffer for anyone to forget to free.

`valid` is the important field. A stage sets its bit only on success, so a
downstream sink can tell a real measurement from a field that was never
written. A failed reading is reported as failed — never silently dropped, never
published as whatever happened to be on the stack.

## A stage

```c
typedef struct {
    const char *name;
    esp_err_t (*init)(void);
    esp_err_t (*run)(bin_reading_t *r);
    uint16_t    pre_delay_ms;
    bool        required;
    uint32_t    valid_bit;
} bin_stage_t;
```

- **`pre_delay_ms`** is charged before the stage runs. Settle time is declared
  next to the stage that needs it rather than buried in the task body, so
  reordering stages moves their delays with them.
- **`required`** is the failure policy. `false` degrades the reading and carries
  on; `true` abandons the rest of the chain for this item. Either way the
  failure is logged with the stage name.
- **`valid_bit`** is `0` for sinks. A sink — publish, SD card, a display — has
  the same signature as a sensor and reads the reading instead of writing to it,
  so it is just another row.

If a stage's `init()` fails it is logged as an error and disabled for the life
of the run; `run()` is never called on an unconfigured driver, and the stages
that do work still run.

## Boot sequence

`app_main` in `main/main.c`:

1. NVS (erase and retry if the partition is stale)
2. `esp_netif_init()`, default event loop
3. `radios_start()` — Wi-Fi and BLE, **started but never waited on**
4. `gpio_install_isr_service()` — once, here
5. `usage_sensor_init()`, `fullness_sensor_configure()`
6. `pipeline_init()` — every stage's `init()`
7. `xTaskCreate(bin_task, ...)`

Two of these are deliberate corrections of the previous firmware:

**The radios are not waited on.** The old `app_main` blocked on an MQTT
connection before touching a sensor, so a bin with a flaky uplink recorded
nothing at all. Acquisition must never be gated on the network. This is also
what makes offline buffering possible later rather than a retrofit.

**The ISR service is installed in `app_main`, not in a sensor.** The old code
called `gpio_install_isr_service()` inside the breakbeam init, so the second
peripheral that wanted an interrupt got `ESP_ERR_INVALID_STATE`.

## Design rules

1. **Acquisition never depends on the network.** Radios are best-effort.
2. **A failure is reported, not swallowed.** Every `esp_err_t` is checked; a bad
   reading travels with its bit clear rather than as a plausible number.
3. **Drivers do not know about the pipeline.** Each sensor exposes a plain API;
   a thin `*_stage_run()` adapter bridges it to `bin_reading_t`. The driver
   stays testable on its own.
4. **Pins live in one file.** `main/board_pins.h`, with `_Static_assert`s for
   the mechanical checks.
5. **Secrets are not committed.** `sdkconfig` is generated and machine-local.
