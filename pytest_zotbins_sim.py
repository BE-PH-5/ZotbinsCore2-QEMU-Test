# tests for zotbinscore2's real bin logic, running in qemu with fake sensors
# the fake sensors come from sim_console.c, so the debounce, median and percent math under test is the real code
import pexpect
import pytest
from pytest_embedded import Dut


def send(dut: Dut, line: str) -> None:
    # type one command and wait for the firmware to say it got it
    dut.write(line)
    dut.expect(r'SIM ok', timeout=5)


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
