#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
import importlib.machinery
import importlib.util
import multiprocessing
import ctypes
import errno
import os
from pathlib import Path
import contextlib
import io
import signal
import socket
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HELPER = ROOT / "src/platform/helpers/raw-hci-advertise-session"
loader = importlib.machinery.SourceFileLoader("raw_hci_advertise_session", str(HELPER))
spec = importlib.util.spec_from_loader(loader.name, loader)
module = importlib.util.module_from_spec(spec)
loader.exec_module(module)


def expect_error(call, phase, text):
    try:
        call()
    except module.SessionError as error:
        assert error.phase == phase, error.phase
        assert text in str(error), error
    else:
        raise AssertionError("expected error: " + text)


def fake_adapter(root):
    sys_class = root / "sys/class"
    physical = root / "devices/platform/uart-bluetooth"
    physical.mkdir(parents=True)
    node = sys_class / "bluetooth/hci7"
    node.mkdir(parents=True)
    (node / "device").symlink_to(physical, target_is_directory=True)
    return sys_class, node


def test_identity_and_arguments():
    with tempfile.TemporaryDirectory() as raw:
        root = Path(raw)
        sys_class, node = fake_adapter(root)
        stable = module.adapter_stable_id("hci7", sys_class)
        request = module.validate_args(
            ["apple-juice", "hci7", stable, "17", "60", "120", "250"], sys_class)
        assert request == {"profile": "apple-juice", "adapter": "hci7", "stable_id": stable,
                           "controller": 7, "seed": 17, "seconds": 60,
                           "rotations": 120, "interval_ms": 250}
        expect_error(lambda: module.validate_args(
            ["generic", "hci7", stable, "17", "1", "1", "250"], sys_class),
            "arguments", "Unsupported")
        expect_error(lambda: module.validate_args(
            ["apple-juice", "hci7", stable, "017", "1", "1", "250"], sys_class),
            "arguments", "seed")
        for field, value in ((4, "0"), (4, "61"), (5, "0"), (5, "121"),
                             (6, "249"), (6, "30001")):
            args = ["apple-juice", "hci7", stable, "17", "1", "1", "250"]
            args[field] = value
            expect_error(lambda args=args: module.validate_args(args, sys_class),
                         "arguments", "Invalid")
        expect_error(lambda: module.validate_args(
            ["apple-juice", "hci7", "0" * 64, "17", "1", "1", "250"], sys_class),
            "identity", "identity changed")
        assert module.resolve_adapter(stable, sys_class) == ("hci7", 7)
        renamed = node.with_name("hci9")
        node.rename(renamed)
        node = renamed
        assert module.resolve_adapter(stable, sys_class) == ("hci9", 9)
        moved = root / "devices/platform/moved/uart-bluetooth"
        moved.mkdir(parents=True)
        (node / "device").unlink()
        (node / "device").symlink_to(moved, target_is_directory=True)
        assert module.adapter_stable_id("hci9", sys_class) != stable


def _contend(root, stable, ready, release):
    with module.ExclusiveLease(stable, Path(root), os.getuid()):
        ready.set()
        release.wait(5)


def test_cross_process_ownership():
    with tempfile.TemporaryDirectory() as raw:
        context = multiprocessing.get_context("fork")
        ready, release = context.Event(), context.Event()
        stable = "a" * 64
        process = context.Process(target=_contend, args=(raw, stable, ready, release))
        process.start()
        assert ready.wait(3)
        expect_error(lambda: module.ExclusiveLease(stable, Path(raw), os.getuid()),
                     "ownership", "already in use")
        release.set()
        process.join(3)
        assert process.exitcode == 0
        with module.ExclusiveLease(stable, Path(raw), os.getuid()):
            pass


def test_lock_path_safety():
    stable = "b" * 64
    with tempfile.TemporaryDirectory() as raw:
        root = Path(raw) / "lease"
        root.mkdir(mode=0o777)
        os.chmod(root, 0o777)
        expect_error(lambda: module.ExclusiveLease(stable, root, os.getuid()),
                     "ownership", "Unsafe")
    with tempfile.TemporaryDirectory() as raw:
        target = Path(raw) / "target"
        target.mkdir()
        link = Path(raw) / "lease"
        link.symlink_to(target, target_is_directory=True)
        expect_error(lambda: module.ExclusiveLease(stable, link, os.getuid()),
                     "ownership", "Unable")
    with tempfile.TemporaryDirectory() as raw:
        root = Path(raw)
        other = root / "other"
        other.write_text("x")
        os.link(other, root / (stable + ".lock"))
        expect_error(lambda: module.ExclusiveLease(stable, root, os.getuid()),
                     "ownership", "Unsafe")


def test_seed_17_vectors_and_command_order():
    generator = module.Generator(17)
    expected = (
        ("02:44:CF:84:79:5A", "14FF4C00070F000A20AC90857594651AC0A0A86200"),
        ("02:BC:38:9E:0C:B5", "0AFF4C000F05C002AE3B69"),
        ("02:A8:C8:C4:C5:F3", "0AFF4C000F05C0094264DA"),
    )
    for address_text, payload_hex in expected:
        address, payload = generator.next()
        assert module.address_text(address) == address_text
        assert payload.hex().upper() == payload_hex
        commands = module.rotation_commands(address, payload)
        assert [opcode for opcode, _ in commands] == [
            module.LE_SET_ADVERTISE_ENABLE,
            module.LE_SET_RANDOM_ADDRESS,
            module.LE_SET_ADVERTISING_PARAMETERS,
            module.LE_SET_ADVERTISING_DATA,
            module.LE_SET_ADVERTISE_ENABLE,
        ]
        assert commands[0][1] == b"\x00" and commands[-1][1] == b"\x01"
        assert commands[1][1] == bytes(reversed(address))
        assert commands[3][1][0] == len(payload)
        assert len(commands[3][1]) == 32


class FakeCancel:
    def __init__(self, stop_after=None):
        self.requested = False
        self.calls = 0
        self.stop_after = stop_after

    def wait(self, _seconds):
        self.calls += 1
        if self.stop_after is not None and self.calls >= self.stop_after:
            self.requested = True
        return self.requested


class FakeTransport:
    def __init__(self, fail=False):
        self.commands = []
        self.fail = fail

    def command(self, opcode, parameters):
        self.commands.append((opcode, parameters))
        if self.fail:
            raise module.SessionError("hci", "disable failed")


def request(**updates):
    value = {"seed": 17, "seconds": 20, "rotations": 3, "interval_ms": 250}
    value.update(updates)
    return value


def test_rotation_cancellation_and_identity_change():
    transport = FakeTransport()
    progress = []
    times = iter((0.0, 0.0, 0.0, 0.1, 0.1, 0.2, 0.2, 0.3, 0.3, 0.4))
    dwells = []
    completed = module.run_rotations(
        request(rotations=1), transport, FakeCancel(), lambda: True,
        monotonic=lambda: next(times), sleeper=lambda seconds: dwells.append(seconds),
        progress=lambda *fields: progress.append(fields))
    assert completed == 1 and len(transport.commands) == 5
    assert progress[0][:3] == ("progress", 1, 1)
    assert len(dwells) == 1 and dwells[0] > 0, dwells

    # The fixed UI contract has enough safety budget for HCI overhead and every
    # rotation receives its complete dwell, including the final rotation.
    class Clock:
        def __init__(self):
            self.now = 0.0

        def monotonic(self):
            return self.now

        def sleep(self, seconds):
            full_dwells.append(seconds)
            self.now += seconds

    class TimedTransport(FakeTransport):
        def command(self, opcode, parameters):
            super().command(opcode, parameters)
            clock.now += 0.05

    clock = Clock()
    full_dwells = []
    completed = module.run_rotations(
        request(seconds=60, rotations=30, interval_ms=1000), TimedTransport(),
        FakeCancel(), lambda: True, monotonic=clock.monotonic, sleeper=clock.sleep,
        progress=lambda *_: None)
    assert completed == 30
    assert full_dwells == [1.0] * 30
    assert abs(clock.now - 37.5) < 1e-9

    transport = FakeTransport()
    completed = module.run_rotations(
        request(), transport, FakeCancel(stop_after=4), lambda: True,
        monotonic=lambda: 0.0, sleeper=lambda _seconds: None, progress=lambda *_: None)
    assert completed == 0
    assert transport.commands[0][0] == module.LE_SET_ADVERTISE_ENABLE
    assert all(opcode != module.LE_SET_ADVERTISE_ENABLE or data != b"\x01"
               for opcode, data in transport.commands)

    expect_error(lambda: module.run_rotations(
        request(rotations=1), FakeTransport(), FakeCancel(), lambda: False,
        monotonic=lambda: 0.0, progress=lambda *_: None),
        "identity", "identity changed")


def test_stdin_eof_and_restoration_failures():
    read_fd, write_fd = os.pipe()
    read_stream = os.fdopen(read_fd, "rb", buffering=0)
    cancellation = module.Cancellation(read_stream)
    os.close(write_fd)
    assert cancellation.wait(0.1)
    read_stream.close()

    expect_error(lambda: module.cleanup(FakeTransport(fail=True)),
                 "restore", "disable failed")
    transport = FakeTransport()
    module.cleanup(transport)
    assert transport.commands == [(module.LE_SET_ADVERTISE_ENABLE, b"\x00"),
                                  (module.HCI_RESET, b"")]


def test_controller_state_gate():
    module.ensure_dedicated_off(0)
    expect_error(lambda: module.ensure_dedicated_off(module.MGMT_SETTING_POWERED),
                 "state", "powered off")


def test_native_sockaddr_hci_bind_and_errors():
    assert ctypes.sizeof(module.SockaddrHci) == 6
    assert [getattr(module.SockaddrHci, field).offset for field in
            ("hci_family", "hci_dev", "hci_channel")] == [0, 2, 4]

    class BindSocket:
        def __init__(self, descriptor=47):
            self.descriptor = descriptor

        def fileno(self):
            return self.descriptor

    calls = []

    def capture_bind(descriptor, address, length):
        calls.append((descriptor, ctypes.string_at(address, length), length))
        return 0

    module.bind_hci_socket(BindSocket(), module.HCI_CHANNEL_USER, 7, capture_bind)
    module.bind_hci_socket(
        BindSocket(48), module.HCI_CHANNEL_CONTROL, module.HCI_DEV_NONE, capture_bind)
    assert calls == [
        (47, struct.pack("@HHH", module.AF_BLUETOOTH, 7, module.HCI_CHANNEL_USER), 6),
        (48, struct.pack("@HHH", module.AF_BLUETOOTH, module.HCI_DEV_NONE,
                         module.HCI_CHANNEL_CONTROL), 6),
    ]
    user = module.SockaddrHci.from_buffer_copy(calls[0][1])
    control = module.SockaddrHci.from_buffer_copy(calls[1][1])
    assert (user.hci_family, user.hci_dev, user.hci_channel) == (
        module.AF_BLUETOOTH, 7, module.HCI_CHANNEL_USER)
    assert (control.hci_family, control.hci_dev, control.hci_channel) == (
        module.AF_BLUETOOTH, module.HCI_DEV_NONE, module.HCI_CHANNEL_CONTROL)

    for channel, controller in ((0, 7), (2, 7), (4, 7),
                                (module.HCI_CHANNEL_USER, -1),
                                (module.HCI_CHANNEL_USER, 256),
                                (module.HCI_CHANNEL_USER, True),
                                (module.HCI_CHANNEL_CONTROL, 7)):
        try:
            module.bind_hci_socket(BindSocket(), channel, controller, capture_bind)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid HCI bind accepted")
    assert len(calls) == 2

    def failed_bind(_descriptor, _address, _length):
        ctypes.set_errno(errno.EBUSY)
        return -1

    try:
        module.bind_hci_socket(BindSocket(), module.HCI_CHANNEL_USER, 7, failed_bind)
    except OSError as error:
        assert error.errno == errno.EBUSY
    else:
        raise AssertionError("native bind failure was not propagated")


def test_open_hci_socket_cloexec_and_cleanup():
    created = []
    observed = []

    class CreatedSocket:
        def __init__(self, family, socket_type, protocol):
            self.descriptor = os.open(os.devnull, os.O_RDONLY)
            self.closed = False
            self.arguments = (family, socket_type, protocol)
            created.append(self)

        def fileno(self):
            return self.descriptor

        def close(self):
            if not self.closed:
                os.close(self.descriptor)
                self.closed = True

    def successful_bind(descriptor, address, length):
        observed.append((descriptor, ctypes.string_at(address, length)))
        return 0

    sock = module.open_hci_socket(
        module.HCI_CHANNEL_USER, 7, CreatedSocket, successful_bind)
    try:
        assert created[0].arguments[0] == module.AF_BLUETOOTH
        assert created[0].arguments[1] & socket.SOCK_RAW
        if getattr(socket, "SOCK_CLOEXEC", 0):
            assert created[0].arguments[1] & socket.SOCK_CLOEXEC
        assert created[0].arguments[2] == module.BTPROTO_HCI
        assert not os.get_inheritable(sock.fileno())
        assert observed[0][1] == struct.pack(
            "@HHH", module.AF_BLUETOOTH, 7, module.HCI_CHANNEL_USER)
    finally:
        sock.close()

    def failed_bind(_descriptor, _address, _length):
        ctypes.set_errno(errno.EACCES)
        return -1

    try:
        module.open_hci_socket(
            module.HCI_CHANNEL_USER, 7, CreatedSocket, failed_bind)
    except module.SessionError as error:
        assert error.phase == "ownership"
        assert "Unable to take" in str(error)
        assert isinstance(error.__cause__, OSError)
        assert error.__cause__.errno == errno.EACCES
    else:
        raise AssertionError("open HCI bind failure was not wrapped")
    assert created[-1].closed


class FakeSocket:
    def __init__(self, packets=()):
        self.packets = list(packets)
        self.sent = []

    def sendall(self, packet):
        self.sent.append(packet)

    def recv(self, _size):
        return self.packets.pop(0)


def info_packet(settings=0, opcode=module.MGMT_OP_READ_INFO, status=0,
                declared_length=None, response_size=module.MGMT_READ_INFO_RESPONSE_SIZE,
                controller=7):
    response = bytearray(response_size)
    if response_size >= 17:
        struct.pack_into("<I", response, 13, settings)
    body = struct.pack("<HB", opcode, status) + response
    length = len(body) if declared_length is None else declared_length
    return struct.pack("<HHH", module.MGMT_EV_CMD_COMPLETE, controller, length) + body


def powered_packet(settings=0, status=0, event=module.MGMT_EV_CMD_COMPLETE, controller=7):
    response = struct.pack("<I", settings)
    body = struct.pack("<HB", module.MGMT_OP_SET_POWERED, status)
    if event == module.MGMT_EV_CMD_COMPLETE:
        body += response
    return struct.pack("<HHH", event, controller, len(body)) + body


def with_readable_socket(call):
    original = module.select.select
    module.select.select = lambda readers, _writers, _errors, _timeout: (readers, (), ())
    try:
        return call()
    finally:
        module.select.select = original


def test_mgmt_and_hci_packet_framing():
    wrong = info_packet(opcode=0x1234)
    good = info_packet(settings=0x12345678)
    sock = FakeSocket((wrong, good))
    assert with_readable_socket(lambda: module.mgmt_read_info(sock, 7)) == 0x12345678
    assert sock.sent == [struct.pack("<HHH", module.MGMT_OP_READ_INFO, 7, 0)]

    expect_error(lambda: with_readable_socket(lambda: module.mgmt_read_info(
        FakeSocket((info_packet(declared_length=1),)), 7)), "state", "Malformed")
    expect_error(lambda: with_readable_socket(lambda: module.mgmt_read_info(
        FakeSocket((info_packet(response_size=17),)), 7)), "state", "Malformed")
    status_body = struct.pack("<HB", module.MGMT_OP_READ_INFO, 0x0c)
    status_packet = struct.pack("<HHH", module.MGMT_EV_CMD_STATUS, 7, len(status_body)) + status_body
    expect_error(lambda: with_readable_socket(lambda: module.mgmt_read_info(
        FakeSocket((status_packet,)), 7)), "state", "rejected")

    powered = FakeSocket((powered_packet(0x12),))
    assert with_readable_socket(lambda: module.mgmt_set_powered(powered, 7, False)) == 0x12
    assert powered.sent == [struct.pack("<HHH", module.MGMT_OP_SET_POWERED, 7, 1) + b"\x00"]
    rejected = FakeSocket((powered_packet(status=0x0c, event=module.MGMT_EV_CMD_STATUS),))
    expect_error(lambda: with_readable_socket(lambda: module.mgmt_set_powered(
        rejected, 7, False)), "restore", "rejected")

    opcode = module.LE_SET_ADVERTISE_ENABLE
    complete = bytes((module.HCI_EVENT_PKT, module.EVT_CMD_COMPLETE, 4, 1,
                      opcode & 0xff, opcode >> 8, 0))
    transport_socket = FakeSocket((complete,))
    with_readable_socket(lambda: module.HciTransport(transport_socket).command(opcode, b"\x01"))
    assert transport_socket.sent == [bytes((module.HCI_COMMAND_PKT,)) +
                                     struct.pack("<HB", opcode, 1) + b"\x01"]
    malformed = bytes((module.HCI_EVENT_PKT, module.EVT_CMD_COMPLETE, 3, 1, 0, 0))
    expect_error(lambda: with_readable_socket(lambda: module.HciTransport(
        FakeSocket((malformed,))).command(opcode, b"\x01")), "hci", "Malformed")


def test_privilege_drop_order():
    calls = []
    identity = {"uid": 0, "gid": 0}
    originals = {name: getattr(module.os, name) for name in
                 ("setgroups", "setgid", "setuid", "getuid", "geteuid", "getgid", "getegid")}
    module.os.setgroups = lambda groups: calls.append(("setgroups", groups))
    def setgid(gid):
        calls.append(("setgid", gid))
        identity["gid"] = gid

    def setuid(uid):
        calls.append(("setuid", uid))
        identity["uid"] = uid

    module.os.setgid = setgid
    module.os.setuid = setuid
    module.os.getuid = module.os.geteuid = lambda: identity["uid"]
    module.os.getgid = module.os.getegid = lambda: identity["gid"]
    try:
        module.drop_privileges()
    finally:
        for name, value in originals.items():
            setattr(module.os, name, value)
    assert calls == [("setgroups", []), ("setgid", 65534), ("setuid", 65534)]


def test_main_privilege_and_restoration_order():
    stable = "d" * 64
    order = []

    class OrderedLease:
        def __init__(self, _stable, adapter=None):
            assert adapter == "hci7"
            order.append("lease-acquire")

        def close(self):
            order.append("lease-close")

    class OrderedSocket:
        def __init__(self, name):
            self.name = name

        def close(self):
            order.append("close-" + self.name)

    originals = {name: getattr(module, name) for name in (
        "validate_args", "ExclusiveLease", "adapter_stable_id", "open_hci_socket",
        "mgmt_read_info", "ensure_dedicated_off", "HciTransport", "drop_privileges",
        "run_rotations", "cleanup", "restore_controller")}
    original_signal = module.signal.signal
    module.validate_args = lambda _args: {"stable_id": stable, "adapter": "hci7",
        "controller": 7, "seed": 17, "seconds": 1, "rotations": 1, "interval_ms": 250}
    module.ExclusiveLease = OrderedLease
    module.adapter_stable_id = lambda _adapter: order.append("identity") or stable
    module.open_hci_socket = lambda channel, _controller: (
        order.append("open-user" if channel == module.HCI_CHANNEL_USER else "open-control") or
        OrderedSocket("user" if channel == module.HCI_CHANNEL_USER else "control"))
    module.mgmt_read_info = lambda _socket, _controller: order.append("mgmt-initial") or 0
    module.ensure_dedicated_off = lambda _settings: order.append("state-gate")
    module.HciTransport = lambda _socket: object()
    module.drop_privileges = lambda: order.append("drop-privileges")
    def cancelled_rotations(_request, _transport, cancellation, _identity_ok):
        order.append("rotations")
        cancellation.stop()
        order.append("cancelled")
        return 1

    module.run_rotations = cancelled_rotations
    module.cleanup = lambda _transport: order.append("cleanup")
    restoration_fails = [False]

    def restore(*_args):
        order.append("restore-controller")
        if restoration_fails[0]:
            raise module.SessionError("restore", "bounded restoration proof failed")

    module.restore_controller = restore
    module.signal.signal = lambda *_args: None
    output = io.StringIO()
    try:
        with contextlib.redirect_stdout(output):
            assert module.main([]) == 0
        assert output.getvalue().strip().splitlines()[-1] == "done\t1\trestored"
        assert order.index("open-user") < order.index("drop-privileges") < order.index("rotations")
        assert order.index("cancelled") < order.index("cleanup")
        assert order.index("cleanup") < order.index("close-user") < order.index("restore-controller")
        assert order.index("restore-controller") < order.index("close-control") < order.index("lease-close")

        # A cleanup path must never claim restored when the bounded proof fails.
        restoration_fails[0] = True
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            assert module.main([]) == 1
        terminal = output.getvalue().strip().splitlines()[-1].split("\t")
        assert terminal[:3] == ["error", "restore", "failed"]
        assert "bounded restoration proof failed" in terminal[3]
    finally:
        for name, value in originals.items():
            setattr(module, name, value)
        module.signal.signal = original_signal


class RestorationClock:
    def __init__(self):
        self.now = 0.0

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


def test_delayed_bluez_repower_and_delayed_drift():
    clock = RestorationClock()
    initial = 0x12
    restored = [False]
    sets = []

    def read_info(_control, controller):
        assert controller == 7
        # The first verification reads match. BlueZ then powers the adapter at
        # two seconds, proving a single immediate read would have lied.
        return initial | module.MGMT_SETTING_POWERED if clock.now >= 2.0 and not restored[0] else initial

    def set_powered(_control, controller, powered):
        sets.append((clock.now, controller, powered))
        restored[0] = True
        return initial

    controller = module.restore_controller(
        object(), "a" * 64, initial, resolver=lambda _stable: ("hci7", 7),
        read_info=read_info, set_powered=set_powered, monotonic=clock.monotonic,
        sleeper=clock.sleep, settle_seconds=1.0, stable_seconds=2.0,
        timeout_seconds=8.0, poll_seconds=0.5)
    assert controller == 7
    assert sets == [(2.0, 7, False)]
    assert clock.now >= 4.5


def test_restoration_index_churn_uses_stable_identity():
    clock = RestorationClock()

    def resolver(_stable):
        if clock.now < 0.5:
            return ("hci7", 7)
        if clock.now < 1.0:
            return None
        return ("hci9", 9)

    seen = []
    controller = module.restore_controller(
        object(), "b" * 64, 0x12, resolver=resolver,
        read_info=lambda _control, index: seen.append(index) or 0x12,
        set_powered=lambda *_args: (_ for _ in ()).throw(AssertionError("unexpected power change")),
        monotonic=clock.monotonic, sleeper=clock.sleep, settle_seconds=1.0,
        stable_seconds=1.0, timeout_seconds=5.0, poll_seconds=0.25)
    assert controller == 9 and seen[-1] == 9 and 7 in seen


def test_set_powered_failure_and_honest_timeout():
    clock = RestorationClock()
    expect_error(lambda: module.restore_controller(
        object(), "c" * 64, 0x12, resolver=lambda _stable: ("hci7", 7),
        read_info=lambda *_args: 0x13,
        set_powered=lambda *_args: (_ for _ in ()).throw(
            module.SessionError("restore", "set powered failed")),
        monotonic=clock.monotonic, sleeper=clock.sleep, settle_seconds=0.0,
        stable_seconds=1.0, timeout_seconds=2.0, poll_seconds=0.25),
        "restore", "set powered failed")

    clock = RestorationClock()
    expect_error(lambda: module.restore_controller(
        object(), "c" * 64, 0x12, resolver=lambda _stable: ("hci7", 7),
        read_info=lambda *_args: 0x16,
        set_powered=lambda *_args: (_ for _ in ()).throw(AssertionError("must not mutate")),
        monotonic=clock.monotonic, sleeper=clock.sleep, settle_seconds=0.0,
        stable_seconds=1.0, timeout_seconds=2.0, poll_seconds=0.25),
        "restore", "unrelated settings")

    clock = RestorationClock()
    expect_error(lambda: module.restore_controller(
        object(), "d" * 64, 0x12, resolver=lambda _stable: None,
        monotonic=clock.monotonic, sleeper=clock.sleep, settle_seconds=0.0,
        stable_seconds=1.0, timeout_seconds=1.0, poll_seconds=0.25),
        "restore", "bounded verification window")


def test_four_field_terminal_errors_and_signals():
    validation = subprocess.run(
        [str(HELPER), "generic"], text=True, capture_output=True, timeout=3, check=False)
    assert validation.returncode == 1
    assert validation.stdout.strip().split("\t")[:3] == ["error", "arguments", "restored"]
    assert len(validation.stdout.strip().split("\t")) == 4

    identity = subprocess.run(
        [str(HELPER), "apple-juice", "hci255", "0" * 64, "17", "1", "1", "250"],
        text=True, capture_output=True, timeout=3, check=False)
    assert identity.returncode == 1
    assert identity.stdout.strip().split("\t")[:3] == ["error", "identity", "restored"]

    with tempfile.TemporaryDirectory() as raw:
        stable = "c" * 64
        original_validate, original_root = module.validate_args, module.LOCK_ROOT
        original_signal = module.signal.signal
        caught = []
        module.validate_args = lambda _args: {"stable_id": stable, "adapter": "hci7",
            "controller": 7, "seed": 17, "seconds": 1, "rotations": 1, "interval_ms": 250}
        module.LOCK_ROOT = Path(raw)
        module.signal.signal = lambda number, handler: caught.append((number, handler))
        try:
            with module.ExclusiveLease(stable, Path(raw), os.getuid()):
                output = io.StringIO()
                with contextlib.redirect_stdout(output):
                    assert module.main([]) == 1
        finally:
            module.validate_args, module.LOCK_ROOT = original_validate, original_root
            module.signal.signal = original_signal
        terminal = output.getvalue().strip().splitlines()[-1].split("\t")
        assert terminal[:3] == ["error", "ownership", "restored"] and len(terminal) == 4
        assert {item[0] for item in caught} == {
            signal.SIGINT, signal.SIGTERM, signal.SIGHUP, signal.SIGQUIT}


def main():
    test_identity_and_arguments()
    test_cross_process_ownership()
    test_lock_path_safety()
    test_seed_17_vectors_and_command_order()
    test_rotation_cancellation_and_identity_change()
    test_stdin_eof_and_restoration_failures()
    test_controller_state_gate()
    test_native_sockaddr_hci_bind_and_errors()
    test_open_hci_socket_cloexec_and_cleanup()
    test_mgmt_and_hci_packet_framing()
    test_privilege_drop_order()
    test_main_privilege_and_restoration_order()
    test_delayed_bluez_repower_and_delayed_drift()
    test_restoration_index_churn_uses_stable_identity()
    test_set_powered_failure_and_honest_timeout()
    test_four_field_terminal_errors_and_signals()
    print("Raw HCI advertising helper contracts passed")


if __name__ == "__main__":
    main()
