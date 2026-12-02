#pragma once

// zb_link: messages between the main controller (esp32) and the camera module (esp32-s3)
//
// the plan from the meeting diagram: they talk over esp-now, the camera sends photos to the
// server over wi-fi, so esp-now only carries short control messages
//
// the flow i went with (an assumption until chad confirms it):
//   main:   item counted -> PHOTO_REQ(item)
//   camera: ACK right away, then takes the photo, gets it classified, then RESULT(item, class)
//
// every frame on the air:
//   'Z' 'B' | version | type | seq (2 bytes, little endian) | payload length | payload | crc16 (2 bytes)
// the crc covers everything before it. a board drops frames with a bad crc or a different version,
// so if an existing message changes and the version gets bumped, an old board drops the new frames
// instead of misreading them. forget the bump and only a change in a message's size gets caught (length check)

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

#define ZB_LINK_VERSION 1

// esp-now v1.0 limit. v2.0 (esp-idf 5.4+) allows 1470 but 250 works with every version
#define ZB_LINK_MAX_FRAME 250

#define ZB_LINK_HEADER_LEN 7
#define ZB_LINK_CRC_LEN 2
#define ZB_LINK_MAX_PAYLOAD (ZB_LINK_MAX_FRAME - ZB_LINK_HEADER_LEN - ZB_LINK_CRC_LEN)

typedef enum
{
    ZB_MSG_PHOTO_REQ = 1, // main -> camera: take a photo of this item
    ZB_MSG_ACK = 2,       // either way: i got your frame with this seq
    ZB_MSG_RESULT = 3,    // camera -> main: what the photo turned out to be
} zb_msg_type_t;

typedef enum
{
    ZB_RESULT_OK = 0,
    ZB_RESULT_CAMERA_FAIL = 1, // the camera didn't give a usable jpeg
    ZB_RESULT_SERVER_FAIL = 2, // the photo was fine but the server didn't classify it
} zb_result_status_t;

typedef struct
{
    uint32_t item; // the main controller's item count
} zb_photo_req_t;

typedef struct
{
    uint16_t acked_seq; // seq of the frame this acks
} zb_ack_t;

typedef struct
{
    uint32_t item;          // which item the photo was for
    uint8_t status;         // zb_result_status_t
    uint8_t class_id;       // what the server said, only means something when status is OK
    uint8_t confidence_pct; // 0-100
    uint32_t jpeg_bytes;    // size of the photo, 0 if there wasn't one
} zb_result_t;

typedef struct
{
    uint8_t type; // zb_msg_type_t
    uint16_t seq; // 0 until zb_link_send() gives it one, each board counts its own
    union
    {
        zb_photo_req_t photo_req;
        zb_ack_t ack;
        zb_result_t result;
    };
} zb_msg_t;

// turns a message into bytes. returns the frame length, or 0 if it doesn't fit in cap
size_t zb_link_encode(const zb_msg_t *m, uint8_t *buf, size_t cap);

// turns bytes back into a message. ESP_OK, or why it got dropped:
//   ESP_ERR_INVALID_SIZE      too short, too long, or the length byte doesn't match
//   ESP_ERR_INVALID_CRC       bytes got damaged
//   ESP_ERR_INVALID_VERSION   the other board speaks a different version of this format
//   ESP_ERR_NOT_SUPPORTED     a message type i don't know
esp_err_t zb_link_decode(const uint8_t *buf, size_t len, zb_msg_t *out);

// called from the link's own task for every good frame that comes in
typedef void (*zb_link_rx_cb_t)(const zb_msg_t *m);

// starts the link (esp-now on a real board, the console on qemu) and the task that calls cb
esp_err_t zb_link_start(zb_link_rx_cb_t cb);

// sends m. if m->seq is 0 it gets the next seq number first, otherwise it goes out as is,
// so sending the same message again is a resend with the same seq and the other side can spot it.
// no retry in here, the caller decides what to do without an ack
esp_err_t zb_link_send(zb_msg_t *m);

#if CONFIG_ZB_LINK_SIM
// qemu only: the console's "link <hex>" command hands the frame over here, like the radio would
esp_err_t zb_link_sim_rx_hex(const char *hex);
#endif
