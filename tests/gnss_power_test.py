#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Exercise backup framing, identity gate, acknowledgement and wake GPIO."""
import ast
import contextlib
from pathlib import Path
import runpy
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import Mock

source = Path(__file__).resolve().parents[1] / "src/platform/helpers/gnss-power"
tree = ast.parse(source.read_text())
names = {"frame", "sentence_body", "pending_for", "prepare_backup", "wake"}
parts = [node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name in names]
namespace = {}
exec(compile(ast.Module(body=parts, type_ignores=[]), str(source), "exec"), namespace)

frame = namespace["frame"]
body = namespace["sentence_body"]
assert frame("PAIR650,0") == b"$PAIR650,0*25\r\n"
assert body(frame("PAIR001,650,0")) == b"PAIR001,650,0"
assert body(b"$PAIR001,650,0*00\r\n") == b""

with tempfile.TemporaryDirectory() as raw:
    root = Path(raw)
    marker = root / "gnss-backup-pending"
    led = root / "ext_5v_out" / "brightness"
    led.parent.mkdir()
    led.write_text("255")
    selected = SimpleNamespace(switch="", key="test-uart")
    writes = []
    fake_os = SimpleNamespace(O_RDWR=1, O_NOCTTY=2, O_NONBLOCK=4, O_CLOEXEC=8,
                              open=lambda *_: 10, write=lambda _fd, data: writes.append(data),
                              close=lambda _fd: None)
    termios = SimpleNamespace(error=OSError, B115200=115200, B9600=9600, B38400=38400, B460800=460800,
                              TCSANOW=0, TCIFLUSH=0, tcgetattr=lambda _fd: [0, 0, 0, 0, 0, 0, []],
                              tcsetattr=lambda *_: None, tcflush=lambda *_: None)
    @contextlib.contextmanager
    def supply():
        yield
    namespace.update(contextlib=contextlib, os=fake_os, SERIAL=Path("/dev/serial0"), fcntl=SimpleNamespace(LOCK_EX=1, LOCK_NB=2,
                     flock=lambda *_: None), termios=termios, tty=SimpleNamespace(cfmakeraw=lambda *_: None),
                     temporary_uart_power=supply, replies=lambda _fd, _seconds: iter(
                         [b"PQTMVERNO,LC29HAANR11A06S"] if len(writes) == 1 else [b"PAIR001,650,0"]),
                     state_path=lambda: marker)
    assert namespace["prepare_backup"](selected).startswith("Backup prepared")
    assert writes == [frame("PQTMVERNO"), frame("PAIR650,0")]
    assert marker.read_text().strip() == selected.key
    assert namespace["pending_for"](selected.key)

    marker.unlink()
    writes.clear()
    namespace["replies"] = lambda _fd, _seconds: iter([b"GNGGA,ignored"])
    try:
        namespace["prepare_backup"](selected)
    except RuntimeError as error:
        assert "identity not confirmed" in str(error)
    else:
        raise AssertionError("Unknown receiver was put to sleep")
    assert all(packet == frame("PQTMVERNO") for packet in writes)
    assert not marker.exists()

    pin = Mock()
    pin.__enter__ = Mock(return_value=pin)
    pin.__exit__ = Mock(return_value=False)
    sys.modules["gpiozero"] = SimpleNamespace(DigitalOutputDevice=lambda *_, **__: pin)
    namespace.update(LEDS=root, time=SimpleNamespace(sleep=lambda *_: None))
    assert namespace["wake"](selected, force=True).startswith("Wake pulse sent")
    pin.on.assert_called_once()
    pin.off.assert_called_once()
    assert namespace["wake"](selected) == "No GNSS backup pending"
print("gnss_power_test: passed")
