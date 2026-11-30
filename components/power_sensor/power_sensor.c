// ina219 driver, numbers from the ti datasheet (SBOS448G):
//   registers: 00 config, 01 shunt voltage, 02 bus voltage, 03 power, 04 current, 05 calibration
//   cal = trunc(0.04096 / (current_lsb * r_shunt)), bit 0 of cal is void (always 0)
//   current reg = shunt reg * cal / 4096, power reg = current reg * bus reg / 5000
//   shunt lsb = 10 uV (two's complement), bus voltage = bits 15..3, lsb 4 mV
//   bus reg bit 1 = CNVR (conversion ready), bit 0 = OVF (current or power math overflowed)
//   power lsb = 20 * current lsb
//   registers are 16 bit, sent msb first, after writing the register pointer

#include "power_sensor.h"

#include <stdlib.h>

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "power";

#define REG_CONFIG 0x00
#define REG_SHUNT 0x01
#define REG_BUS 0x02
#define REG_POWER 0x03
#define REG_CURRENT 0x04
#define REG_CAL 0x05

#define BUS_OVF (1u << 0)

#define I2C_TIMEOUT_MS 50

static ina219_cfg_t s_cfg[POWER_CH_COUNT];
static bool s_configured[POWER_CH_COUNT];

/* ------------------------------------------------------------------------ */
/* register access: real i2c, or a fake chip for qemu                        */
/* ------------------------------------------------------------------------ */

#if CONFIG_ZB_SIM_INA219

// fake ina219s that behave like the datasheet says, so the driver's real math gets tested
// they sit at the addresses the boards will be strapped to (0x40 in, 0x41 out), not at
// whatever the driver was told, so a wrong address in the config shows up as a failure
#define SIM_SHUNT_MOHM 100      // the real shunt on the v/i board (R4 = 0.1 ohm)
#define SIM_SHUNT_FS_10UV 32000 // +-320 mV at the power-on pga setting (/8)

typedef struct
{
    uint8_t addr;
    bool present;
    uint16_t config;
    uint16_t cal;
    int32_t bus_mv;
    int32_t current_ma;
} sim_chip_t;

static sim_chip_t s_sim[POWER_CH_COUNT] = {
    {.addr = 0x40, .present = true, .config = 0x399F},
    {.addr = 0x41, .present = true, .config = 0x399F},
};
static portMUX_TYPE s_sim_mux = portMUX_INITIALIZER_UNLOCKED;

static sim_chip_t *sim_find(uint8_t addr)
{
    for (int i = 0; i < POWER_CH_COUNT; i++)
    {
        if (s_sim[i].addr == addr && s_sim[i].present)
        {
            return &s_sim[i];
        }
    }
    return NULL; // nobody at that address, like a nack on the real bus
}

esp_err_t power_sensor_sim_set(power_ch_t ch, bool present, int32_t bus_mv, int32_t current_ma)
{
    if (ch >= POWER_CH_COUNT)
    {
        return ESP_ERR_INVALID_ARG;
    }
    // the chip can only measure +-320 mV across the shunt at this pga setting,
    // i don't know exactly what it reads past that so i don't let the sim go there
    if (abs((int)(current_ma * SIM_SHUNT_MOHM / 10)) > SIM_SHUNT_FS_10UV || bus_mv < 0 || bus_mv > 26000)
    {
        return ESP_ERR_INVALID_ARG;
    }
    taskENTER_CRITICAL(&s_sim_mux);
    s_sim[ch].present = present;
    s_sim[ch].bus_mv = bus_mv;
    s_sim[ch].current_ma = current_ma;
    taskEXIT_CRITICAL(&s_sim_mux);
    return ESP_OK;
}

static esp_err_t reg_read(power_ch_t ch, uint8_t reg, uint16_t *val)
{
    esp_err_t err = ESP_OK;
    taskENTER_CRITICAL(&s_sim_mux);
    sim_chip_t *c = sim_find(s_cfg[ch].addr);
    if (c == NULL)
    {
        err = ESP_ERR_NOT_FOUND;
    }
    else
    {
        // what the chip measures (shunt voltage in 10 uV steps) and what it calculates from it
        const int32_t shunt = c->current_ma * SIM_SHUNT_MOHM / 10; // mA * mohm = uV
        const int32_t bus = c->bus_mv / 4;
        const int32_t current = (int32_t)((int64_t)shunt * c->cal / 4096); // stays 0 until cal is written
        // power for negative current isn't spelled out in what i read, so i use the size of it
        const int32_t power = (int32_t)((int64_t)abs(current) * bus / 5000);
        const bool ovf = current > INT16_MAX || current < INT16_MIN || power > UINT16_MAX;

        switch (reg)
        {
        case REG_CONFIG:
            *val = c->config;
            break;
        case REG_SHUNT:
            *val = (uint16_t)(int16_t)shunt;
            break;
        case REG_BUS:
            *val = (uint16_t)((bus << 3) | (1u << 1) | (ovf ? BUS_OVF : 0));
            break;
        case REG_POWER:
            *val = ovf ? 0 : (uint16_t)power;
            break;
        case REG_CURRENT:
            *val = ovf ? 0 : (uint16_t)(int16_t)current;
            break;
        case REG_CAL:
            *val = c->cal;
            break;
        default:
            err = ESP_ERR_INVALID_ARG;
            break;
        }
    }
    taskEXIT_CRITICAL(&s_sim_mux);
    return err;
}

static esp_err_t reg_write(power_ch_t ch, uint8_t reg, uint16_t val)
{
    esp_err_t err = ESP_OK;
    taskENTER_CRITICAL(&s_sim_mux);
    sim_chip_t *c = sim_find(s_cfg[ch].addr);
    if (c == NULL)
    {
        err = ESP_ERR_NOT_FOUND;
    }
    else if (reg == REG_CONFIG)
    {
        c->config = val;
    }
    else if (reg == REG_CAL)
    {
        c->cal = val & 0xFFFE; // bit 0 is void on the real chip
    }
    else
    {
        err = ESP_ERR_INVALID_ARG; // the other registers are read only
    }
    taskEXIT_CRITICAL(&s_sim_mux);
    return err;
}

esp_err_t power_sensor_bus_init(i2c_port_num_t port, gpio_num_t sda, gpio_num_t scl)
{
    (void)port;
    (void)sda;
    (void)scl;
    return ESP_OK; // no real bus in the sim
}

static esp_err_t add_device(power_ch_t ch)
{
    (void)ch;
    return ESP_OK;
}

#else

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev[POWER_CH_COUNT];

esp_err_t power_sensor_bus_init(i2c_port_num_t port, gpio_num_t sda, gpio_num_t scl)
{
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = port,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        // the v/i boards have their own pull-ups, the internal ones are just a backup
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&bus_cfg, &s_bus);
}

static esp_err_t add_device(power_ch_t ch)
{
    if (s_bus == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_dev[ch] != NULL)
    {
        return ESP_OK;
    }
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = s_cfg[ch].addr,
        .scl_speed_hz = 100000,
    };
    return i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev[ch]);
}

static esp_err_t reg_read(power_ch_t ch, uint8_t reg, uint16_t *val)
{
    uint8_t buf[2];
    // write the register pointer, then read 2 bytes back, msb first
    esp_err_t err = i2c_master_transmit_receive(s_dev[ch], &reg, 1, buf, sizeof(buf), I2C_TIMEOUT_MS);
    if (err == ESP_OK)
    {
        *val = (uint16_t)((buf[0] << 8) | buf[1]);
    }
    return err;
}

static esp_err_t reg_write(power_ch_t ch, uint8_t reg, uint16_t val)
{
    const uint8_t buf[3] = {reg, (uint8_t)(val >> 8), (uint8_t)(val & 0xFF)};
    return i2c_master_transmit(s_dev[ch], buf, sizeof(buf), I2C_TIMEOUT_MS);
}

#endif

/* ------------------------------------------------------------------------ */
/* driver                                                                    */
/* ------------------------------------------------------------------------ */

esp_err_t ina219_configure(power_ch_t ch, const ina219_cfg_t *cfg)
{
    if (ch >= POWER_CH_COUNT || cfg == NULL || cfg->shunt_mohm == 0 || cfg->current_lsb_ua == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    s_cfg[ch] = *cfg;
    s_configured[ch] = true;
    return ESP_OK;
}

esp_err_t ina219_start(power_ch_t ch)
{
    if (ch >= POWER_CH_COUNT || !s_configured[ch])
    {
        return ESP_ERR_INVALID_STATE;
    }

    // datasheet equation 1, with current_lsb in uA and the shunt in mohm so it stays integer:
    // 0.04096 / (lsb_ua * 1e-6 * r_mohm * 1e-3) = 40960000 / (lsb_ua * r_mohm)
    const uint64_t denom = (uint64_t)s_cfg[ch].current_lsb_ua * s_cfg[ch].shunt_mohm;
    const uint64_t cal = 40960000ULL / denom;
    if (cal == 0 || cal > 0xFFFE)
    {
        ESP_LOGE(TAG, "calibration %llu doesn't fit the register, check current_lsb and shunt", (unsigned long long)cal);
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = add_device(ch);
    if (err != ESP_OK)
    {
        return err;
    }

    // reading config first is just a check that something answers at that address
    uint16_t config = 0;
    err = reg_read(ch, REG_CONFIG, &config);
    if (err != ESP_OK)
    {
        return err;
    }

    // i leave config at the power-on value (0x399F: 32 V bus range, +-320 mV shunt range,
    // 12 bit, continuous) and only write the calibration
    const uint16_t cal_word = (uint16_t)(cal & 0xFFFE);
    err = reg_write(ch, REG_CAL, cal_word);
    if (err != ESP_OK)
    {
        return err;
    }

    // read it back so a wrong chip or a bad write shows up now, not as weird numbers later
    uint16_t check = 0;
    err = reg_read(ch, REG_CAL, &check);
    if (err != ESP_OK)
    {
        return err;
    }
    if (check != cal_word)
    {
        ESP_LOGE(TAG, "0x%02x: wrote cal 0x%04x, read back 0x%04x", s_cfg[ch].addr, cal_word, check);
        return ESP_ERR_INVALID_RESPONSE;
    }
    ESP_LOGI(TAG, "0x%02x ready, config 0x%04x", s_cfg[ch].addr, config);
    return ESP_OK;
}

esp_err_t ina219_read(power_ch_t ch, ina219_reading_t *out)
{
    if (ch >= POWER_CH_COUNT || !s_configured[ch] || out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    uint16_t bus = 0, shunt = 0, current = 0, power = 0;
    esp_err_t err = reg_read(ch, REG_BUS, &bus);
    if (err != ESP_OK)
    {
        return err;
    }
    if (bus & BUS_OVF)
    {
        // current or power went out of range, so those two registers can't be trusted
        ESP_LOGW(TAG, "0x%02x: math overflow, current too big for this calibration", s_cfg[ch].addr);
        return ESP_ERR_INVALID_SIZE;
    }
    if ((err = reg_read(ch, REG_SHUNT, &shunt)) != ESP_OK ||
        (err = reg_read(ch, REG_CURRENT, &current)) != ESP_OK ||
        (err = reg_read(ch, REG_POWER, &power)) != ESP_OK)
    {
        return err;
    }

    const float lsb_ma = s_cfg[ch].current_lsb_ua / 1000.0f;
    out->bus_v = (bus >> 3) * 4 / 1000.0f;       // bits 15..3, 4 mV each
    out->shunt_mv = (int16_t)shunt * 0.01f;      // signed, 10 uV each
    out->current_ma = (int16_t)current * lsb_ma; // signed
    out->power_mw = power * 20.0f * lsb_ma;      // power lsb = 20 x current lsb
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* stage hooks                                                               */
/* ------------------------------------------------------------------------ */

static esp_err_t stage_run(power_ch_t ch, const char *name, float *bus_v, float *current_ma)
{
    ina219_reading_t rd;
    esp_err_t err = ina219_read(ch, &rd);
    if (err != ESP_OK)
    {
        return err;
    }
    *bus_v = rd.bus_v;
    *current_ma = rd.current_ma;
    ESP_LOGI(TAG, "%s: %.3f V  %.1f mA  %.0f mW", name, rd.bus_v, rd.current_ma, rd.power_mw);
    return ESP_OK;
}

esp_err_t power_in_stage_init(void)
{
    return ina219_start(POWER_IN);
}

esp_err_t power_in_stage_run(bin_reading_t *r)
{
    return stage_run(POWER_IN, "in", &r->in_bus_v, &r->in_current_ma);
}

esp_err_t power_out_stage_init(void)
{
    return ina219_start(POWER_OUT);
}

esp_err_t power_out_stage_run(bin_reading_t *r)
{
    return stage_run(POWER_OUT, "out", &r->out_bus_v, &r->out_current_ma);
}
