# Adding a stage

Three steps. `bin_task` is not one of them — it never changes.

Worked example: adding a weight sensor.

## 1. Write the driver as its own component

```
components/weight_sensor/
  include/weight_sensor.h
  weight_sensor.c
  CMakeLists.txt
```

```cmake
idf_component_register(SRCS "weight_sensor.c"
                       INCLUDE_DIRS "include"
                       REQUIRES driver freertos bin_types)
```

Give it a plain API that knows nothing about the pipeline:

```c
esp_err_t weight_sensor_configure(const weight_cfg_t *cfg);
esp_err_t weight_read(float *grams_out);
```

Keeping the driver pipeline-agnostic is what lets you exercise it on its own.

## 2. Add the two stage hooks

```c
/* weight_sensor.h */
esp_err_t weight_stage_init(void);
esp_err_t weight_stage_run(bin_reading_t *r);
```

```c
/* weight_sensor.c */
esp_err_t weight_stage_run(bin_reading_t *r)
{
    return weight_read(&r->weight_g);
}
```

Thin adapters, nothing more. They are the only part of the component that knows
`bin_reading_t` exists.

## 3. Add a field, a bit, and a row

`bin_reading_t` already carries `weight_g` and `BIN_VALID_WEIGHT`; a genuinely
new measurement needs both added to `components/bin_types/include/bin_types.h`.

Then in `main/main.c`:

```c
static const bin_stage_t k_stages[] = {
    { .name = "weight",   .init = weight_stage_init,   .run = weight_stage_run,
      .pre_delay_ms = SETTLE_MS, .required = false, .valid_bit = BIN_VALID_WEIGHT },

    { .name = "fullness", .init = fullness_stage_init, .run = fullness_stage_run,
      .pre_delay_ms = 0,         .required = false, .valid_bit = BIN_VALID_FULLNESS },
};
```

and add `weight_sensor` to `REQUIRES` in `main/CMakeLists.txt`.

Note the settle delay moved onto weight, the stage that now runs first.
`pre_delay_ms` is charged before its own stage, so reordering carries the delay
along instead of stranding it.

## Sinks

A sink — publish, SD card, a display — has the same signature. It reads the
reading rather than writing to it, and carries `valid_bit 0`:

```c
{ .name = "publish", .init = publish_stage_init, .run = publish_stage_run,
  .pre_delay_ms = 0, .required = false, .valid_bit = 0 },
```

Put it last. Check `r->valid` inside it and serialise only the fields whose bits
are set — that is the whole point of the bitmask.

## Choosing the fields

**`pre_delay_ms`** — settle time this stage needs before it can read anything
truthful. Only the first physical measurement after a disposal normally needs
one; later stages run immediately.

**`required`**
- `false` for any sensor. A dead sensor should degrade the reading, not discard
  the item. Its `valid_bit` stays clear and later stages can tell.
- `true` only when the rest of the chain is genuinely pointless without it.

**`valid_bit`** — `0` for sinks, otherwise the `BIN_VALID_*` bit for the field
this stage fills.

## What you get for free

- **Init failure handling.** If `init()` returns non-`ESP_OK` the stage is
  logged as an error and skipped for the life of the run. `run()` is never
  called on an unconfigured driver.
- **Failure logging** by stage name, with the decoded `esp_err_t`.
- **Ordering.** Array order is execution order. There is no other place order
  is expressed, so it cannot drift out of sync.

## Before you push

Run clang-format over anything you touched � CI checks it and there are no
exemptions. See [development.md](development.md#formatting).

## What to watch

`bin_task`'s stack is **3584 bytes** and every stage runs on it. A stage that
builds JSON, formats floats, or does TLS will need that raised — see the
`xTaskCreate` call at the bottom of `app_main`. The old firmware ran its
equivalent in 2048 bytes while doing exactly that.

`CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY` is enabled, so an overflow panics
and names the task rather than corrupting memory quietly.
