# zb_link_proto.py: the zb_link frame format in python, so the tests can play the other board
# has to match components/zb_link exactly. if it doesn't, every test that talks over the link fails
import binascii
import re
import struct

VERSION = 1
MAX_FRAME = 250

PHOTO_REQ = 1
ACK = 2
RESULT = 3

RESULT_OK = 0
RESULT_CAMERA_FAIL = 1
RESULT_SERVER_FAIL = 2

LINK_LINE = re.compile(rb'LINK> ([0-9a-f]+)\r?\n')


def crc16(data: bytes) -> int:
    # crc-16/ccitt-false, same as zb_link_msg.c
    return binascii.crc_hqx(data, 0xFFFF)


def encode(msg_type: int, seq: int, payload: bytes, version: int = VERSION) -> bytes:
    body = b'ZB' + bytes([version, msg_type]) + struct.pack('<H', seq) + bytes([len(payload)]) + payload
    return body + struct.pack('<H', crc16(body))


def photo_req(seq: int, item: int) -> bytes:
    return encode(PHOTO_REQ, seq, struct.pack('<I', item))


def ack(seq: int, acked_seq: int) -> bytes:
    return encode(ACK, seq, struct.pack('<H', acked_seq))


def result(seq: int, item: int, status: int, class_id: int = 0, confidence: int = 0, jpeg_bytes: int = 0) -> bytes:
    return encode(RESULT, seq, struct.pack('<IBBBI', item, status, class_id, confidence, jpeg_bytes))


def decode(frame: bytes) -> dict:
    # only for frames the firmware sent, so a bad one should fail the test loudly
    assert frame[:2] == b'ZB', frame.hex()
    assert frame[2] == VERSION, f'version {frame[2]}'
    assert crc16(frame[:-2]) == struct.unpack('<H', frame[-2:])[0], 'bad crc from firmware'
    msg_type, (seq,), plen = frame[3], struct.unpack('<H', frame[4:6]), frame[6]
    p = frame[7:7 + plen]
    out = {'type': msg_type, 'seq': seq}
    if msg_type == PHOTO_REQ:
        out['item'] = struct.unpack('<I', p)[0]
    elif msg_type == ACK:
        out['acked_seq'] = struct.unpack('<H', p)[0]
    elif msg_type == RESULT:
        item, status, class_id, conf, jpeg = struct.unpack('<IBBBI', p)
        out.update(item=item, status=status, class_id=class_id, confidence=conf, jpeg_bytes=jpeg)
    return out


def next_frame(dut, timeout: float = 10) -> tuple[bytes, dict]:
    # waits for the next LINK> line the board prints, gives back the raw bytes and the decoded message
    raw = bytes.fromhex(dut.expect(LINK_LINE, timeout=timeout).group(1).decode())
    return raw, decode(raw)


def send_frame(dut, frame: bytes) -> None:
    # "the radio delivers" a frame: type it into the board's console
    dut.write('link ' + frame.hex())
