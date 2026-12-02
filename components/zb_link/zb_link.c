// zb_link.c: getting frames from one board to the other
//
// real board: esp-now. qemu: the console ("LINK> <hex>" out, "link <hex>" in), with the test acting as the radio
// either way, received frames go into one queue and one task decodes them and calls the callback,
// so the code that uses the link can't tell which one it's running on

#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "zb_link.h"

#if !CONFIG_ZB_LINK_SIM
#include "esp_mac.h"
#include "esp_now.h"
#include "esp_wifi.h"
#endif

static const char *TAG = "zb_link";

typedef struct
{
    uint8_t len;
    uint8_t buf[ZB_LINK_MAX_FRAME];
} rx_frame_t;

static QueueHandle_t s_rx_q;
static SemaphoreHandle_t s_tx_lock; // so two tasks sending at once can't get the same seq
static zb_link_rx_cb_t s_cb;
static uint16_t s_next_seq = 1;

// copies a raw frame into the queue. called from the esp-now callback or the console task
static esp_err_t queue_frame(const uint8_t *data, size_t len)
{
    if (s_rx_q == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (len == 0 || len > ZB_LINK_MAX_FRAME)
    {
        ESP_LOGW(TAG, "dropped a %u byte frame (max %d)", (unsigned)len, ZB_LINK_MAX_FRAME);
        return ESP_ERR_INVALID_SIZE;
    }
    rx_frame_t f = {.len = (uint8_t)len};
    memcpy(f.buf, data, len);
    return xQueueSend(s_rx_q, &f, 0) == pdTRUE ? ESP_OK : ESP_ERR_NO_MEM;
}

static void rx_task(void *arg)
{
    rx_frame_t f;
    zb_msg_t m;
    for (;;)
    {
        if (xQueueReceive(s_rx_q, &f, portMAX_DELAY) != pdTRUE)
        {
            continue;
        }
        const esp_err_t err = zb_link_decode(f.buf, f.len, &m);
        if (err != ESP_OK)
        {
            // logged and dropped, never passed on half trusted
            ESP_LOGW(TAG, "dropped a frame: %s", esp_err_to_name(err));
            continue;
        }
        if (s_cb != NULL)
        {
            s_cb(&m);
        }
    }
}

#if CONFIG_ZB_LINK_SIM

// ---------- qemu: the console is the radio ----------

static esp_err_t transport_start(void)
{
    ESP_LOGI(TAG, "fake radio on the console, protocol v%d", ZB_LINK_VERSION);
    return ESP_OK;
}

static esp_err_t transport_send(const uint8_t *buf, size_t len)
{
    static const char hex[] = "0123456789abcdef";
    char line[2 * ZB_LINK_MAX_FRAME + 1];
    for (size_t i = 0; i < len; i++)
    {
        line[2 * i] = hex[buf[i] >> 4];
        line[2 * i + 1] = hex[buf[i] & 0x0F];
    }
    line[2 * len] = '\0';
    // one printf so the whole line comes out together even if another task is logging
    printf("LINK> %s\n", line);
    fflush(stdout);
    return ESP_OK;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

esp_err_t zb_link_sim_rx_hex(const char *hex)
{
    uint8_t buf[ZB_LINK_MAX_FRAME];
    const size_t n = strlen(hex);
    if (n == 0 || n % 2 != 0 || n / 2 > ZB_LINK_MAX_FRAME)
    {
        ESP_LOGW(TAG, "dropped a frame: %u hex chars (max %d bytes)", (unsigned)n, ZB_LINK_MAX_FRAME);
        return ESP_ERR_INVALID_SIZE;
    }
    for (size_t i = 0; i < n / 2; i++)
    {
        const int hi = hex_val(hex[2 * i]);
        const int lo = hex_val(hex[2 * i + 1]);
        if (hi < 0 || lo < 0)
        {
            ESP_LOGW(TAG, "dropped a frame: not hex");
            return ESP_ERR_INVALID_ARG;
        }
        buf[i] = (uint8_t)((hi << 4) | lo);
    }
    return queue_frame(buf, n / 2);
}

#else

// ---------- real board: esp-now ----------
// esp-now rides on wi-fi, so wi-fi has to be started first. if the board's wi-fi code already started it
// (main controller's wifi_svc, or the camera connecting to the server) i just use it as is
// heads up for later: both boards have to be on the same wi-fi channel. if they both join the same
// access point that happens by itself, otherwise the channel has to be set by hand

static uint8_t s_peer[6];

static void on_espnow_rx(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    // runs in the wi-fi task, so just copy it and get out
    (void)info;
    if (len > 0)
    {
        queue_frame(data, (size_t)len);
    }
}

static esp_err_t parse_mac(const char *s, uint8_t out[6])
{
    unsigned int b[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6)
    {
        return ESP_ERR_INVALID_ARG;
    }
    for (int i = 0; i < 6; i++)
    {
        out[i] = (uint8_t)b[i];
    }
    return ESP_OK;
}

static esp_err_t transport_start(void)
{
    wifi_mode_t mode;
    if (esp_wifi_get_mode(&mode) == ESP_ERR_WIFI_NOT_INIT)
    {
        // nobody started wi-fi, so start it just for esp-now (station mode, not connected to anything)
        const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "wifi init");
        ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "wifi storage");
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "wifi mode");
        ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");
    }

    ESP_RETURN_ON_ERROR(esp_now_init(), TAG, "esp_now_init");
    ESP_RETURN_ON_ERROR(esp_now_register_recv_cb(on_espnow_rx), TAG, "recv cb");

    ESP_RETURN_ON_ERROR(parse_mac(CONFIG_ZB_LINK_PEER_MAC, s_peer), TAG, "bad ZB_LINK_PEER_MAC");
    esp_now_peer_info_t peer = {
        .channel = 0, // 0 = whatever channel wi-fi is on right now
        .ifidx = WIFI_IF_STA,
        .encrypt = false,
    };
    memcpy(peer.peer_addr, s_peer, sizeof(s_peer));
    ESP_RETURN_ON_ERROR(esp_now_add_peer(&peer), TAG, "add peer");

    ESP_LOGI(TAG, "esp-now up, peer " MACSTR ", protocol v%d", MAC2STR(s_peer), ZB_LINK_VERSION);
    return ESP_OK;
}

static esp_err_t transport_send(const uint8_t *buf, size_t len)
{
    return esp_now_send(s_peer, buf, len);
}

#endif

esp_err_t zb_link_start(zb_link_rx_cb_t cb)
{
    if (s_rx_q != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    s_cb = cb;
    s_rx_q = xQueueCreate(8, sizeof(rx_frame_t));
    s_tx_lock = xSemaphoreCreateMutex();
    if (s_rx_q == NULL || s_tx_lock == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    const esp_err_t err = transport_start();
    if (err != ESP_OK)
    {
        return err;
    }
    return xTaskCreate(rx_task, "zb_link_rx", 4096, NULL, 5, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t zb_link_send(zb_msg_t *m)
{
    if (s_tx_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[ZB_LINK_MAX_FRAME];
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    if (m->seq == 0)
    {
        m->seq = s_next_seq++;
        if (s_next_seq == 0)
        {
            s_next_seq = 1; // 0 never goes out, it means "not sent yet"
        }
    }
    const size_t len = zb_link_encode(m, buf, sizeof(buf));
    const esp_err_t err = len ? transport_send(buf, len) : ESP_ERR_INVALID_SIZE;
    xSemaphoreGive(s_tx_lock);
    return err;
}
