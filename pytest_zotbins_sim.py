# tests for zotbinscore2's real bin logic, running in qemu with fake sensors
# the fake sensors come from sim_console.c, so the debounce, median and percent math under test is the real code
import pexpect
import pytest
from pytest_embedded import Dut

import zb_link_proto as zl


def send(dut: Dut, line: str) -> None:
    # type one command and wait for the firmware to say it got that command
    # (matching the command name too, so a leftover "SIM ok" from an earlier command can't fool it)
    dut.write(line)
    dut.expect('SIM ok ' + line.split()[0], timeout=5)


def boot(dut: Dut) -> None:
    # sim_console prints this once app_main has set everything up
    dut.expect_exact('SIM ready', timeout=60)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32'], indirect=True)
def test_item_counts_and_fullness(dut: Dut) -> None:
    boot(dut)
    # 750 mm = empty, 100 mm = full (main.c), so 450 mm is 100*(750-450)/650 = 46.15 -> 46%
    send(dut, 'dist 450 452 449 451 450')
    send(dut, 'beam 50')
    dut.expect(r'median 450mm over 5 readings -> 46%', timeout=15)
    dut.expect(r'item 1  fullness 46%', timeout=5)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32'], indirect=True)
def test_noise_and_tumble_are_not_counted(dut: Dut) -> None:
    boot(dut)
    send(dut, 'dist 450 450 450 450 450 450 450 450 450 450')
    send(dut, 'beam 5')         # 5 ms glitch, under min_break_ms=8: ignored
    send(dut, 'beam 50')        # real item -> item 1
    send(dut, 'beam 50 200')    # same item tumbling 200 ms later, inside refractory_ms=400: ignored
    send(dut, 'beam 50 1000')   # next real item -> item 2
    dut.expect(r'item 1  fullness 46%', timeout=15)
    dut.expect(r'item 2  fullness 46%', timeout=15)
    # the glitch and the tumble must not have been counted, so there can't be a third item
    with pytest.raises(pexpect.TIMEOUT):
        dut.expect(r'item 3 ', timeout=5)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32'], indirect=True)
def test_blocked_beam_and_dead_ultrasonic(dut: Dut) -> None:
    boot(dut)
    # over max_break_ms=3000: an obstruction, not an item
    # bin_task runs at a higher priority than the sim task, so this warning can print before "SIM ok": accept either order
    dut.write('beam 5000')
    dut.expect([r'beam blocked for 5000ms, not counting', r'SIM ok'], expect_all=True, timeout=10)
    send(dut, 'dist none')      # ultrasonic never answers
    send(dut, 'beam 50')
    dut.expect_exact('only 0/5 readings usable', timeout=15)
    dut.expect(r'item 1  fullness \(stale\)', timeout=5)   # counted, but fullness marked untrusted


# power (ina219 v/i boards). expected numbers worked out by hand from the ina219 datasheet:
#   850 mA through the 0.1 ohm shunt = 85 mV, the chip should report 850.0 mA, and 12 V x 0.85 A = 10200 mW
#   1500 mA = 150 mV, reads 1500.0 mA, and 5 V x 1.5 A = 7500 mW
@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32'], indirect=True)
def test_power_in_and_out(dut: Dut) -> None:
    dut.expect_exact('0x40 ready, config 0x399f', timeout=60)   # driver found the input board and calibrated it
    dut.expect_exact('0x41 ready, config 0x399f', timeout=5)    # and the output board
    boot(dut)
    send(dut, 'power in 12000 850')
    send(dut, 'power out 5000 1500')
    send(dut, 'dist 450 450 450 450 450')
    send(dut, 'beam 50')
    dut.expect_exact('in: 12.000 V  850.0 mA  10200 mW', timeout=15)
    dut.expect_exact('out: 5.000 V  1500.0 mA  7500 mW', timeout=5)
    dut.expect(r'item 1  fullness 46%', timeout=5)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32'], indirect=True)
def test_power_reverse_current_and_dead_board(dut: Dut) -> None:
    boot(dut)
    send(dut, 'power in 12000 -200')    # current flowing backwards through the shunt has to come out negative
    send(dut, 'power out none')         # output board stops answering on i2c
    send(dut, 'dist 450 450 450 450 450')
    send(dut, 'beam 50')
    dut.expect(r'in: 12\.000 V  -200\.0 mA', timeout=15)
    dut.expect_exact("stage 'power_out' failed: ESP_ERR_NOT_FOUND", timeout=5)
    dut.expect(r'item 1  fullness 46%', timeout=5)   # a dead power board doesn't lose the item


# camera module link (zb_link). the test plays the camera module: it reads the frames the main controller
# prints as "LINK> <hex>" and answers with "link <hex>", which is what the radio would deliver
# the frame format comes from zb_link_proto.py, written separately from the c code, so a mismatch fails here


def deliver(dut: Dut, frame: bytes) -> None:
    # the radio delivers a frame. no waiting for "SIM ok link": the link task can answer before the console does
    zl.send_frame(dut, frame)


def item_and_photo_request(dut: Dut, item: int) -> dict:
    # drop one item through the beam and catch the photo request it causes
    # bin_task runs at a higher priority than the console, so the request can print before "SIM ok beam":
    # that's why this doesn't wait for "SIM ok beam" first
    send(dut, 'dist 450 450 450 450 450')
    dut.write('beam 50')
    _, req = zl.next_frame(dut)
    assert req['type'] == zl.PHOTO_REQ and req['item'] == item, req
    return req


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32'], indirect=True)
def test_camera_request_ack_and_result(dut: Dut) -> None:
    boot(dut)
    req = item_and_photo_request(dut, 1)
    deliver(dut, zl.ack(seq=1, acked_seq=req['seq']))
    dut.expect_exact('item 1 photo request acked (try 1)', timeout=5)
    dut.expect(r'item 1  fullness 46%', timeout=10)       # the item goes on through the other stages

    # later the class comes back from the server through the camera module
    res = zl.result(seq=2, item=1, status=zl.RESULT_OK, class_id=2, confidence=87, jpeg_bytes=5120)
    deliver(dut, res)
    _, ack = zl.next_frame(dut)
    assert ack['type'] == zl.ACK and ack['acked_seq'] == 2, ack    # main acks the result so the camera stops resending
    dut.expect_exact('item 1  class 2  (87%)  photo 5120 bytes', timeout=5)

    # the radio delivers the same result twice: logged once, acked again
    deliver(dut, res)
    _, ack = zl.next_frame(dut)
    assert ack['acked_seq'] == 2, ack
    dut.expect_exact('item 1 result came in again, already have it', timeout=5)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32'], indirect=True)
def test_camera_retry_then_give_up(dut: Dut) -> None:
    boot(dut)
    # item 1: the first request gets lost, the resend has the same seq and gets acked
    req = item_and_photo_request(dut, 1)
    dut.expect_exact('item 1 no ack on try 1 of 3', timeout=5)
    _, again = zl.next_frame(dut)
    assert again == req, (again, req)                    # same item, same seq: a resend, not a new request
    deliver(dut, zl.ack(seq=1, acked_seq=req['seq']))
    dut.expect_exact('item 1 photo request acked (try 2)', timeout=5)
    dut.expect(r'item 1  fullness 46%', timeout=10)

    # item 2: the camera module never answers. the stage gives up but the item is still counted
    item_and_photo_request(dut, 2)
    dut.expect_exact('item 2 no ack on try 3 of 3', timeout=10)
    dut.expect_exact("stage 'camera' failed: ESP_ERR_TIMEOUT", timeout=5)
    dut.expect(r'item 2  fullness 46%', timeout=10)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32'], indirect=True)
def test_link_drops_bad_frames(dut: Dut) -> None:
    boot(dut)
    good = zl.ack(seq=5, acked_seq=1)
    broken = good[:-1] + bytes([good[-1] ^ 0xFF])                       # crc no longer matches
    deliver(dut, broken)
    dut.expect_exact('dropped a frame: ESP_ERR_INVALID_CRC', timeout=5)

    newer = zl.encode(zl.ACK, 6, bytes([1, 0]), version=2)              # a board on a newer format
    deliver(dut, newer)
    dut.expect_exact('dropped a frame: ESP_ERR_INVALID_VERSION', timeout=5)

    dut.write('link ' + '00' * 251)                                      # one byte over the esp-now limit
    dut.expect_exact('dropped a frame: 502 hex chars (max 250 bytes)', timeout=5)
    dut.expect_exact('SIM err link', timeout=5)
