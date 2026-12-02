// camera_link.c: main controller side of the camera module link
//
// the stage only waits for the ack, not the photo. the result (class from the server) shows up later
// in on_msg() and gets logged with the item number, since the item number is in the result itself

#include "camera_link.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "sdkconfig.h"
#include "zb_link.h"

static const char *TAG = "camera";

// these only exist in sdkconfig when ZB_CAMERA_LINK is on. the file still compiles when it's off
#ifndef CONFIG_ZB_CAMERA_ACK_TIMEOUT_MS
#define CONFIG_ZB_CAMERA_ACK_TIMEOUT_MS 300
#endif
#ifndef CONFIG_ZB_CAMERA_TRIES
#define CONFIG_ZB_CAMERA_TRIES 3
#endif

static QueueHandle_t s_ack_q;  // acked seq numbers, from the link task to the stage
static uint32_t s_last_result; // last item i logged a result for, so a repeated RESULT gets logged once

static const char *status_name(uint8_t s)
{
    switch (s)
    {
    case ZB_RESULT_OK:
        return "ok";
    case ZB_RESULT_CAMERA_FAIL:
        return "camera failed";
    case ZB_RESULT_SERVER_FAIL:
        return "server failed";
    default:
        return "unknown status";
    }
}

// runs in the link's task for every good frame from the camera module
static void on_msg(const zb_msg_t *m)
{
    if (m->type == ZB_MSG_ACK)
    {
        xQueueSend(s_ack_q, &m->ack.acked_seq, 0);
        return;
    }

    if (m->type == ZB_MSG_RESULT)
    {
        // ack it either way, so the camera stops resending
        zb_msg_t ack = {.type = ZB_MSG_ACK, .ack = {.acked_seq = m->seq}};
        zb_link_send(&ack);

        const zb_result_t *res = &m->result;
        if (res->item == s_last_result)
        {
            ESP_LOGI(TAG, "item %lu result came in again, already have it", (unsigned long)res->item);
            return;
        }
        s_last_result = res->item;

        if (res->status == ZB_RESULT_OK)
        {
            ESP_LOGI(TAG, "item %lu  class %u  (%u%%)  photo %lu bytes",
                     (unsigned long)res->item, res->class_id, res->confidence_pct,
                     (unsigned long)res->jpeg_bytes);
        }
        else
        {
            ESP_LOGW(TAG, "item %lu  no class: %s", (unsigned long)res->item, status_name(res->status));
        }
        return;
    }

    ESP_LOGW(TAG, "ignored a type %u frame", m->type);
}

esp_err_t camera_stage_init(void)
{
    s_ack_q = xQueueCreate(4, sizeof(uint16_t));
    if (s_ack_q == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    return zb_link_start(on_msg);
}

esp_err_t camera_stage_run(bin_reading_t *r)
{
    zb_msg_t req = {.type = ZB_MSG_PHOTO_REQ, .photo_req = {.item = r->count}};

    for (int attempt = 1; attempt <= CONFIG_ZB_CAMERA_TRIES; attempt++)
    {
        xQueueReset(s_ack_q); // throw away late acks for older requests
        const esp_err_t err = zb_link_send(&req);
        if (err != ESP_OK)
        {
            return err;
        }

        // wait for an ack with this seq. anything else in the queue is an old ack, skip it
        // (elapsed time is worked out with unsigned subtraction so it still works when the tick count wraps)
        const TickType_t start = xTaskGetTickCount();
        const TickType_t wait = pdMS_TO_TICKS(CONFIG_ZB_CAMERA_ACK_TIMEOUT_MS);
        uint16_t seq;
        TickType_t waited;
        while ((waited = xTaskGetTickCount() - start) < wait && xQueueReceive(s_ack_q, &seq, wait - waited) == pdTRUE)
        {
            if (seq == req.seq)
            {
                ESP_LOGI(TAG, "item %lu photo request acked (try %d)", (unsigned long)r->count, attempt);
                return ESP_OK;
            }
        }
        ESP_LOGW(TAG, "item %lu no ack on try %d of %d", (unsigned long)r->count, attempt,
                 CONFIG_ZB_CAMERA_TRIES);
    }
    return ESP_ERR_TIMEOUT;
}
