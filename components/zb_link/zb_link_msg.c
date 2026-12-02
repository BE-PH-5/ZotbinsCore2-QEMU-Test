// zb_link_msg.c: turning messages into bytes and back
// kept separate from the radio code so the same functions run on a real board and in qemu

#include <string.h>

#include "zb_link.h"

// crc-16/ccitt-false (poly 0x1021, start 0xFFFF), the same one python's binascii.crc_hqx(data, 0xFFFF) gives
// so the tests can build frames the exact same way
static uint16_t crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++)
    {
        crc ^= (uint16_t)p[i] << 8;
        for (int b = 0; b < 8; b++)
        {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

// little endian on purpose, written out byte by byte so it doesn't depend on struct packing
static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// how many payload bytes each type has, the decoder checks the length byte against this
static int payload_len(uint8_t type)
{
    switch (type)
    {
    case ZB_MSG_PHOTO_REQ:
        return 4;
    case ZB_MSG_ACK:
        return 2;
    case ZB_MSG_RESULT:
        return 11;
    default:
        return -1;
    }
}

size_t zb_link_encode(const zb_msg_t *m, uint8_t *buf, size_t cap)
{
    const int plen = payload_len(m->type);
    if (plen < 0)
    {
        return 0;
    }
    const size_t total = ZB_LINK_HEADER_LEN + (size_t)plen + ZB_LINK_CRC_LEN;
    if (total > cap || total > ZB_LINK_MAX_FRAME)
    {
        return 0;
    }

    buf[0] = 'Z';
    buf[1] = 'B';
    buf[2] = ZB_LINK_VERSION;
    buf[3] = m->type;
    put16(&buf[4], m->seq);
    buf[6] = (uint8_t)plen;

    uint8_t *p = &buf[ZB_LINK_HEADER_LEN];
    switch (m->type)
    {
    case ZB_MSG_PHOTO_REQ:
        put32(p, m->photo_req.item);
        break;
    case ZB_MSG_ACK:
        put16(p, m->ack.acked_seq);
        break;
    case ZB_MSG_RESULT:
        put32(p, m->result.item);
        p[4] = m->result.status;
        p[5] = m->result.class_id;
        p[6] = m->result.confidence_pct;
        put32(&p[7], m->result.jpeg_bytes);
        break;
    }

    put16(&buf[total - ZB_LINK_CRC_LEN], crc16(buf, total - ZB_LINK_CRC_LEN));
    return total;
}

esp_err_t zb_link_decode(const uint8_t *buf, size_t len, zb_msg_t *out)
{
    // check the size and the crc before trusting any field
    if (len < ZB_LINK_HEADER_LEN + ZB_LINK_CRC_LEN || len > ZB_LINK_MAX_FRAME)
    {
        return ESP_ERR_INVALID_SIZE;
    }
    if (crc16(buf, len - ZB_LINK_CRC_LEN) != get16(&buf[len - ZB_LINK_CRC_LEN]))
    {
        return ESP_ERR_INVALID_CRC;
    }
    if (buf[0] != 'Z' || buf[1] != 'B' || buf[2] != ZB_LINK_VERSION)
    {
        return ESP_ERR_INVALID_VERSION;
    }

    const int plen = payload_len(buf[3]);
    if (plen < 0)
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (buf[6] != plen || len != ZB_LINK_HEADER_LEN + (size_t)plen + ZB_LINK_CRC_LEN)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    memset(out, 0, sizeof(*out));
    out->type = buf[3];
    out->seq = get16(&buf[4]);

    const uint8_t *p = &buf[ZB_LINK_HEADER_LEN];
    switch (out->type)
    {
    case ZB_MSG_PHOTO_REQ:
        out->photo_req.item = get32(p);
        break;
    case ZB_MSG_ACK:
        out->ack.acked_seq = get16(p);
        break;
    case ZB_MSG_RESULT:
        out->result.item = get32(p);
        out->result.status = p[4];
        out->result.class_id = p[5];
        out->result.confidence_pct = p[6];
        out->result.jpeg_bytes = get32(&p[7]);
        break;
    }
    return ESP_OK;
}
