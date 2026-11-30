# conftest.py: pytest loads this automatically before the tests in this folder.
# Fixes a Windows bug in pytest-embedded-qemu (2.9.3 and 2.10.2): it runs the program
# "esptool.py", which Windows can't find (pip installs it as esptool.py.exe).
# We make it run "python -m esptool" instead, which works on every OS.
import sys                                            # sys.executable = the Python running pytest
import pytest_embedded_qemu.app as qemu_app           # the module that calls esptool.py

_original_call = qemu_app.live_print_call             # keep the real function


def _call_via_python(cmd, *args, **kwargs):           # same arguments as the original
    if isinstance(cmd, list) and cmd and cmd[0] in ('esptool.py', 'espsecure.py'):
        tool = cmd[0][:-3]                            # 'esptool.py' -> 'esptool'
        cmd = [sys.executable, '-m', tool] + cmd[1:]  # run it as a Python module instead
    return _original_call(cmd, *args, **kwargs)       # then do exactly what pytest-embedded wanted


qemu_app.live_print_call = _call_via_python           # swap it in for this test run only


def pytest_configure(config):                         # pytest calls this once at startup
    config.addinivalue_line('markers', 'qemu: test runs in QEMU instead of on a board')   # register @pytest.mark.qemu, so no "Unknown mark" warning


def pytest_configure(config):                         # pytest calls this once at startup
    config.addinivalue_line('markers', 'qemu: test runs in QEMU, not on a board')     # register our marker (silences "Unknown pytest.mark.qemu")
    config.addinivalue_line('filterwarnings', 'ignore::pytest.PytestExperimentalApiWarning')   # hide the plugin's harmless "record_xml_attribute is experimental" note
