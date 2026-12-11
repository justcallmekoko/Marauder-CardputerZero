#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
import importlib.machinery
import importlib.util
from pathlib import Path
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HELPER = ROOT / "src/platform/helpers/bluetooth-findmy-sound"
loader = importlib.machinery.SourceFileLoader("bluetooth_findmy_sound", str(HELPER))
spec = importlib.util.spec_from_loader(loader.name, loader)
module = importlib.util.module_from_spec(spec)
loader.exec_module(module)


def expect_error(call, text):
    try:
        call()
    except Exception as error:
        assert text in str(error), error
    else:
        raise AssertionError("expected error: " + text)


def device_objects(service_uuid, characteristic_uuid, command_flags=("write",),
                   address_type="random", adapter="hci7"):
    device = "/org/bluez/" + adapter + "/dev_AA_BB_CC_DD_EE_FF"
    service = device + "/service0001"
    characteristic = service + "/char0002"
    return {
        device: {"org.bluez.Device1": {
            "Address": "AA:BB:CC:DD:EE:FF", "AddressType": address_type}},
        service: {"org.bluez.GattService1": {
            "Device": device, "UUID": service_uuid}},
        characteristic: {"org.bluez.GattCharacteristic1": {
            "Service": service, "UUID": characteristic_uuid, "Flags": command_flags}},
    }, device, characteristic


def test_identity_and_arguments():
    with tempfile.TemporaryDirectory() as raw:
        root = Path(raw)
        sys_class = root / "sys/class"
        physical = root / "devices/platform/usb-bluetooth"
        physical.mkdir(parents=True)
        node = sys_class / "bluetooth/hci7"
        node.mkdir(parents=True)
        (node / "device").symlink_to(physical, target_is_directory=True)
        stable = module.adapter_stable_id("hci7", sys_class)
        assert module.validate_args(
            ["hci7", stable, "aa:bb:cc:dd:ee:ff", "RANDOM", "airtag"], sys_class) == (
                "hci7", stable, "AA:BB:CC:DD:EE:FF", "random", "airtag")
        expect_error(lambda: module.validate_args(
            ["hci7", "0" * 64, "AA:BB:CC:DD:EE:FF", "random", "bluez"], sys_class),
            "identity changed")
        expect_error(lambda: module.validate_args(
            ["hci7", stable, "not-an-address", "random", "bluez"], sys_class), "device address")
        expect_error(lambda: module.validate_args(
            ["hci7", stable, "AA:BB:CC:DD:EE:FF", "identity", "bluez"], sys_class), "device address")
        expect_error(lambda: module.validate_args(
            ["hci7", stable, "AA:BB:CC:DD:EE:FF", "random", "other"], sys_class), "route")
        expect_error(lambda: module.validate_args(["hci7", stable], sys_class), "route required")


def test_target_selection_is_exact_and_allowlisted():
    profiles = (
        (module.FMNA_SERVICE, module.FMNA_CHARACTERISTIC, "FMNA", bytes((1, 0, 3))),
        (module.DULT_SERVICE, module.DULT_CHARACTERISTIC, "DULT", bytes((0, 3))),
    )
    for service_uuid, characteristic_uuid, name, command in profiles:
        objects, device, characteristic = device_objects(
            service_uuid.upper(), characteristic_uuid.upper(), ("write", "notify"))
        assert module.find_device(objects, "/org/bluez/hci7", "AA:BB:CC:DD:EE:FF", "random") == device
        assert module.select_sound_target(objects, device) == (
            name, characteristic, command, True)
    objects, device, _ = device_objects(module.FMNA_SERVICE, module.FMNA_CHARACTERISTIC, ("read",))
    expect_error(lambda: module.select_sound_target(objects, device), "not writable")
    expect_error(lambda: module.find_device(
        objects, "/org/bluez/hci7", "AA:BB:CC:DD:EE:FF", "public"), "rescan")
    other, _, _ = device_objects(module.FMNA_SERVICE, module.FMNA_CHARACTERISTIC,
                                 adapter="hci70")
    expect_error(lambda: module.find_device(
        other, "/org/bluez/hci7", "AA:BB:CC:DD:EE:FF", "random"), "rescan")
    expect_error(lambda: module.select_sound_target({}, device), "not found")


class Properties:
    def __init__(self, values):
        self.values = values

    def Get(self, interface, name):
        return self.values[(interface, name)]


class Manager:
    def __init__(self, objects):
        self.objects = objects

    def GetManagedObjects(self):
        return self.objects


class EventQueue:
    def __init__(self):
        self.items = []

    def pump(self):
        if self.items:
            self.items.pop(0)()


class Device:
    def __init__(self, properties, queue, delayed_connect=False, fail_disconnect=False,
                 connect_without_reply=False, delayed_disconnect=False):
        self.properties = properties
        self.queue = queue
        self.delayed_connect = delayed_connect
        self.fail_disconnect = fail_disconnect
        self.connect_without_reply = connect_without_reply
        self.delayed_disconnect = delayed_disconnect
        self.events = []

    def Connect(self, reply_handler, error_handler, timeout=None):
        del error_handler
        self.events.append(("connect", timeout))
        if self.connect_without_reply:
            self.properties.values[("org.bluez.Device1", "Connected")] = True
            return
        def done():
            self.properties.values[("org.bluez.Device1", "Connected")] = True
            reply_handler()
        if self.delayed_connect:
            self.queue.items.extend((lambda: None, done))
        else:
            done()

    def Disconnect(self, reply_handler, error_handler, timeout=None):
        self.events.append(("disconnect", timeout))
        if self.fail_disconnect:
            error_handler(RuntimeError("disconnect refused"))
            return
        def done():
            self.properties.values[("org.bluez.Device1", "Connected")] = False
            reply_handler()
        if self.delayed_disconnect:
            self.queue.items.extend((lambda: None, done))
        else:
            done()


class Characteristic:
    def __init__(self, queue, delayed_write=False, fail_stop_notify=False,
                 write_error=None, on_write_error=None, on_write_success=None):
        self.queue = queue
        self.delayed_write = delayed_write
        self.fail_stop_notify = fail_stop_notify
        self.write_error = write_error
        self.on_write_error = on_write_error
        self.on_write_success = on_write_success
        self.events = []

    def StartNotify(self, reply_handler, error_handler, timeout=None):
        del error_handler
        self.events.append(("start-notify", timeout))
        reply_handler()

    def StopNotify(self, reply_handler, error_handler, timeout=None):
        self.events.append(("stop-notify", timeout))
        if self.fail_stop_notify:
            error_handler(RuntimeError("notify cleanup refused"))
            return
        reply_handler()

    def WriteValue(self, value, options, reply_handler, error_handler, timeout=None):
        self.events.append(("write", bytes(value), dict(options), timeout))
        if self.write_error is not None:
            if self.on_write_error is not None:
                self.on_write_error()
            error_handler(self.write_error)
        elif self.delayed_write:
            self.queue.items.extend((lambda: None, reply_handler))
        else:
            if self.on_write_success is not None:
                self.on_write_success()
            reply_handler()


class FakeDbusError(RuntimeError):
    def __init__(self, name, message="remote disconnected"):
        super().__init__(name + ": " + message)
        self.name = name

    def get_dbus_name(self):
        return self.name


class Bus:
    def __init__(self, paths):
        self.paths = paths

    def get_object(self, service, path):
        assert service == "org.bluez"
        return self.paths[path]


class FakeDbus:
    @staticmethod
    def Interface(value, interface):
        return value[interface]

    @staticmethod
    def Array(value, signature=None):
        assert signature == "y"
        return bytes(value)

    String = str


def environment(profile="FMNA", connected=False, discovering=False, powered=True,
                delayed_connect=False, delayed_write=False, fail_disconnect=False,
                fail_stop_notify=False, connect_without_reply=False, write_error=None,
                disconnect_on_write_error=False, disconnect_on_write_success=False,
                delayed_disconnect=False):
    choices = {
        "FMNA": (module.FMNA_SERVICE, module.FMNA_CHARACTERISTIC, ("write", "indicate")),
        "DULT": (module.DULT_SERVICE, module.DULT_CHARACTERISTIC, ("write", "notify")),
    }
    objects, device_path, characteristic_path = device_objects(*choices[profile])
    queue = EventQueue()
    device_properties = Properties({
        ("org.bluez.Device1", "Connected"): connected,
        ("org.bluez.Device1", "ServicesResolved"): True,
    })
    device = Device(device_properties, queue, delayed_connect, fail_disconnect,
                    connect_without_reply, delayed_disconnect)
    def mark_disconnected():
        if disconnect_on_write_error:
            device_properties.values[("org.bluez.Device1", "Connected")] = False
    def mark_disconnected_on_success():
        if disconnect_on_write_success:
            device_properties.values[("org.bluez.Device1", "Connected")] = False
    characteristic = Characteristic(queue, delayed_write, fail_stop_notify, write_error,
                                    mark_disconnected, mark_disconnected_on_success)
    adapter = Properties({
        ("org.bluez.Adapter1", "Powered"): powered,
        ("org.bluez.Adapter1", "Discovering"): discovering,
    })
    manager = Manager(objects)
    bus = Bus({
        "/org/bluez/hci7": {"org.freedesktop.DBus.Properties": adapter},
        "/": {"org.freedesktop.DBus.ObjectManager": manager},
        device_path: {
            "org.freedesktop.DBus.Properties": device_properties,
            "org.bluez.Device1": device,
        },
        characteristic_path: {"org.bluez.GattCharacteristic1": characteristic},
    })
    return bus, manager, device, characteristic, queue, device_path, characteristic_path


def invoke(bus, queue, cancelled=lambda: False):
    return module.run_sound(FakeDbus, bus, "hci7", "a" * 64,
                            "AA:BB:CC:DD:EE:FF", "random", cancelled=cancelled,
                            sleep=lambda _seconds: None, pump=queue.pump)


def test_run_sound_cleanup_commands_and_preconditions():
    original = module.adapter_stable_id
    module.adapter_stable_id = lambda _adapter: "a" * 64
    try:
        bus, _, device, characteristic, queue, _, _ = environment()
        assert invoke(bus, queue) == ("FMNA", False)
        assert device.events == [("connect", 15), ("disconnect", 5)]
        assert characteristic.events == [
            ("start-notify", 5),
            ("write", bytes((1, 0, 3)), {"type": "request"}, 10),
            ("stop-notify", 5),
        ]
        bus, _, device, _, queue, _, _ = environment(connected=True)
        expect_error(lambda: invoke(bus, queue), "already connected")
        assert device.events == []
        bus, _, _, _, queue, _, _ = environment(discovering=True)
        expect_error(lambda: invoke(bus, queue), "Stop Bluetooth discovery")
        bus, _, _, _, queue, _, _ = environment(powered=False)
        expect_error(lambda: invoke(bus, queue), "adapter is off")

        bus, _, device, _, queue, _, _ = environment(fail_disconnect=True)
        expect_error(lambda: invoke(bus, queue), "Command accepted; cleanup failed")
        assert device.events[-1] == ("disconnect", 5)
        bus, _, device, _, queue, _, _ = environment(delayed_disconnect=True)
        assert invoke(bus, queue) == ("FMNA", False)
        assert device.events[-1] == ("disconnect", 5)
        assert not device.properties.values[("org.bluez.Device1", "Connected")]
        bus, _, _, characteristic, queue, _, _ = environment(fail_stop_notify=True)
        expect_error(lambda: invoke(bus, queue), "notification cleanup")
        assert characteristic.events[-1] == ("stop-notify", 5)
    finally:
        module.adapter_stable_id = original


def test_cancel_and_object_removal_cleanup():
    original = module.adapter_stable_id
    module.adapter_stable_id = lambda _adapter: "a" * 64
    try:
        bus, _, device, characteristic, queue, _, _ = environment(delayed_connect=True)
        calls = {"n": 0}
        def cancel_during_connect():
            calls["n"] += 1
            return calls["n"] >= 2
        expect_error(lambda: invoke(bus, queue, cancel_during_connect), "cancelled")
        assert not any(event[0] == "write" for event in characteristic.events)
        assert device.events[-1] == ("disconnect", 5)

        bus, _, device, characteristic, queue, _, _ = environment(delayed_write=True)
        def cancel_after_submit():
            return any(event[0] == "write" for event in characteristic.events)
        expect_error(lambda: invoke(bus, queue, cancel_after_submit),
                     "Cancellation requested after command submission")
        assert any(event[0] == "write" for event in characteristic.events)
        assert device.events[-1] == ("disconnect", 5)

        bus, manager, device, characteristic, queue, device_path, _ = environment(
            delayed_connect=True)
        queue.items.append(lambda: manager.objects.pop(device_path, None))
        expect_error(lambda: invoke(bus, queue), "target unavailable")
        assert not characteristic.events
        assert device.events[-1] == ("disconnect", 5)

        bus, _, device, _, queue, _, _ = environment(connect_without_reply=True)
        ticks = iter((0.0, 16.0, 17.0, 18.0))
        expect_error(lambda: module.run_sound(
            FakeDbus, bus, "hci7", "a" * 64, "AA:BB:CC:DD:EE:FF", "random",
            sleep=lambda _seconds: None, monotonic=lambda: next(ticks), pump=queue.pump),
            "timed out")
        assert device.events[-1] == ("disconnect", 5)
    finally:
        module.adapter_stable_id = original


class FakePexpect:
    EOF = object()
    TIMEOUT = object()


class FakeTerminal:
    def __init__(self, events, terminate_error=None, close_error=None, stay_alive=False):
        self.events = list(events)
        self.commands = []
        self.after = ""
        self.before = ""
        self.seen_before = []
        self.terminated = False
        self.closed = False
        self.terminate_error = terminate_error
        self.close_error = close_error
        self.stay_alive = stay_alive

    def sendline(self, command):
        self.commands.append(command)

    def expect(self, _patterns, timeout=None):
        assert 0 < timeout <= 0.1
        if not self.events:
            return 3
        event = self.events.pop(0)
        index, self.after = event[:2]
        self.before = event[2] if len(event) > 2 else ""
        self.seen_before.append(self.before)
        return index

    def isalive(self):
        return not self.terminated

    def terminate(self, force=False):
        assert force
        if self.terminate_error:
            raise RuntimeError(self.terminate_error)
        if not self.stay_alive:
            self.terminated = True

    def close(self, force=False):
        assert force
        if self.close_error:
            raise RuntimeError(self.close_error)
        self.closed = True
        if not self.stay_alive:
            self.terminated = True


def service_line(uuid=module.AIRTAG_SERVICE, start="0001", end="0030"):
    return ("attr handle: 0x" + start + ", end grp handle: 0x" + end +
            " uuid: " + uuid + "\r\n")


def characteristic_line(uuid=module.AIRTAG_CHARACTERISTIC, properties="08", handle="0025",
                        declaration="0024"):
    return ("handle: 0x" + declaration + ", char properties: 0x" + properties +
            ", char value handle: 0x" + handle + ", uuid: " + uuid + "\r\n")


def test_bluez_582_gatttool_output_contract():
    patterns = module._terminal_patterns(FakePexpect)
    assert isinstance(patterns, list), "pexpect rejects tuple pattern collections"
    assert patterns[-2:] == [FakePexpect.EOF, FakePexpect.TIMEOUT]
    # Literal formats emitted by BlueZ 5.82 attrib/interactive.c callbacks.
    service = module.PRIMARY_ROW.fullmatch(service_line().strip())
    assert service and service.groups() == ("0x0001", "0x0030", module.AIRTAG_SERVICE)
    characteristic = module.CHARACTERISTIC_ROW.fullmatch(characteristic_line().strip())
    assert characteristic and characteristic.groups() == (
        "0x0024", "08", "0x0025", module.AIRTAG_CHARACTERISTIC)
    assert not module.PRIMARY_ROW.fullmatch("attr handle: 0x0001 uuid: " + module.AIRTAG_SERVICE)
    assert not module.CHARACTERISTIC_ROW.fullmatch(
        "char properties: 0x08, char value handle: 0x0025, uuid: " +
        module.AIRTAG_CHARACTERISTIC)


def direct_events(services=None, characteristics=None,
                  final=(0, "Characteristic value was written successfully"),
                  early_prompts=True):
    services = [service_line()] if services is None else services
    characteristics = [characteristic_line()] if characteristics is None else characteristics
    ansi_prompt = "\x1b[0;94m[AA:BB:CC:DD:EE:FF][LE]>\x1b[0m " if early_prompts else ""
    events = [(0, "Connection successful")]
    events += [(0, line, ansi_prompt if index == 0 else "")
               for index, line in enumerate(services)]
    events.append((1, "sec-level: low"))
    events += [(0, line, ansi_prompt if index == 0 else "")
               for index, line in enumerate(characteristics)]
    events += [(1, "sec-level: low"), final]
    return events


def direct_invoke(terminal, cancelled=lambda: False, monotonic=lambda: 0.0,
                  stable_id=lambda _adapter: "a" * 64, powered=True,
                  discovering=False):
    original = module.adapter_stable_id
    module.adapter_stable_id = stable_id
    try:
        factory_calls = []
        def factory(program, args):
            factory_calls.append((program, args))
            return terminal
        bus, _, _, _, _, _, _ = environment(powered=powered, discovering=discovering)
        result = module.run_airtag_direct(
            FakeDbus, bus, "hci7", "a" * 64, "AA:BB:CC:DD:EE:FF", "random",
            cancelled=cancelled, monotonic=monotonic, terminal_factory=factory,
            pexpect_module=FakePexpect)
        assert factory_calls == [(module.GATTTOOL,
                                  ["-i", "hci7", "-b", "AA:BB:CC:DD:EE:FF",
                                   "-t", "random", "-I"])]
        return result
    finally:
        module.adapter_stable_id = original


def test_airtag_direct_success_and_exact_characteristic():
    terminal = FakeTerminal(direct_events())
    assert direct_invoke(terminal) == "AirTag"
    assert terminal.commands == [
        "connect", "primary", "sec-level", "characteristics 0001 0030", "sec-level",
        "char-write-req 0x0025 AF"]
    assert terminal.commands.count("char-write-req 0x0025 AF") == 1
    assert terminal.terminated and terminal.closed

    for characteristics, expected in (
        ([characteristic_line(uuid=module.FMNA_CHARACTERISTIC)], "uniquely"),
        ([characteristic_line(), characteristic_line(handle="0027", declaration="0026")],
         "uniquely"),
        ([characteristic_line(properties="04")], "write-with-response"),
        ([characteristic_line(handle="0042", declaration="0041")], "uniquely"),
    ):
        terminal = FakeTerminal(direct_events(characteristics=characteristics)[:-1])
        expect_error(lambda: direct_invoke(terminal), expected)
        assert not any(command.startswith("char-write-req") for command in terminal.commands)
        assert terminal.terminated and terminal.closed


def test_airtag_direct_requires_ready_exact_adapter():
    terminal = FakeTerminal(direct_events())
    expect_error(lambda: direct_invoke(terminal, powered=False), "adapter is off")
    assert terminal.commands == []

    terminal = FakeTerminal(direct_events())
    expect_error(lambda: direct_invoke(terminal, discovering=True),
                 "Stop Bluetooth discovery")
    assert terminal.commands == []


def test_airtag_direct_requires_unique_exact_service():
    other = "00001800-0000-1000-8000-00805f9b34fb"
    for services in (
        [service_line(uuid=other)],
        [service_line(), service_line(start="0040", end="0060")],
    ):
        terminal = FakeTerminal(direct_events(services=services)[:-1])
        expect_error(lambda: direct_invoke(terminal), "service must be uniquely")
        assert "characteristics 0001 0030" not in terminal.commands
        assert not any(command.startswith("char-write-req") for command in terminal.commands)
        assert terminal.closed

    terminal = FakeTerminal([(0, "Connection successful"),
                             (2, "Discover all primary services failed: I/O",
                              "\x1b[0;94m[AA:BB:CC:DD:EE:FF][LE]>\x1b[0m ")])
    expect_error(lambda: direct_invoke(terminal), "service discovery failed")
    assert terminal.commands == ["connect", "primary"]
    assert terminal.closed


def test_airtag_direct_ignores_early_prompts_and_uses_completion_barriers():
    terminal = FakeTerminal(direct_events(early_prompts=True))
    assert direct_invoke(terminal) == "AirTag"
    assert any("\x1b[0;94m" in value for value in terminal.seen_before)
    assert terminal.commands.count("sec-level") == 2
    assert terminal.commands.index("sec-level") < terminal.commands.index("characteristics 0001 0030")
    assert terminal.commands[-1] == "char-write-req 0x0025 AF"

    # A prompt with no result rows is not completion and must time out closed.
    terminal = FakeTerminal([(0, "Connection successful"),
                             (4, "", "\x1b[0;94m[AA:BB:CC:DD:EE:FF][LE]>\x1b[0m ")])
    def clock():
        if terminal.commands and terminal.commands[-1] == "primary":
            return 11.0 if not terminal.events else 0.0
        return 0.0
    expect_error(lambda: direct_invoke(terminal, monotonic=clock), "timed out")
    assert terminal.commands == ["connect", "primary"]


def test_airtag_direct_failures_cancellation_and_uncertainty():
    terminal = FakeTerminal([(1, "Connection refused")])
    expect_error(lambda: direct_invoke(terminal), "connection failed")
    assert terminal.commands == ["connect"] and terminal.closed

    terminal = FakeTerminal(direct_events())
    identities = iter(("a" * 64, "b" * 64))
    expect_error(lambda: direct_invoke(terminal, stable_id=lambda _adapter: next(identities)),
                 "identity changed")
    assert terminal.commands == ["connect"] and terminal.closed

    terminal = FakeTerminal(direct_events())
    def cancel_before_submit():
        return (terminal.commands and terminal.commands[-1] == "sec-level" and
                len(terminal.events) == 1)
    expect_error(lambda: direct_invoke(terminal, cancel_before_submit), "cancelled")
    assert not any(command.startswith("char-write-req") for command in terminal.commands)
    assert terminal.closed

    terminal = FakeTerminal(direct_events(final=(2, "")))
    expect_error(lambda: direct_invoke(terminal), "submission uncertain: terminal ended")
    assert terminal.commands.count("char-write-req 0x0025 AF") == 1
    assert terminal.closed

    terminal = FakeTerminal(direct_events(final=(1, "Error: write failed")))
    expect_error(lambda: direct_invoke(terminal), "command failed")
    assert terminal.commands.count("char-write-req 0x0025 AF") == 1
    assert terminal.closed

    terminal = FakeTerminal(direct_events())
    def cancel_after_submit():
        return bool(terminal.commands and terminal.commands[-1].startswith("char-write-req"))
    expect_error(lambda: direct_invoke(terminal, cancel_after_submit), "submission uncertain")
    assert terminal.commands.count("char-write-req 0x0025 AF") == 1
    assert terminal.closed


def test_airtag_direct_post_submit_timeout_is_uncertain_and_not_retried():
    terminal = FakeTerminal(direct_events(final=(3, "")))
    post_submit_ticks = {"count": 0}
    def clock():
        if terminal.commands and terminal.commands[-1].startswith("char-write-req"):
            post_submit_ticks["count"] += 1
            return 0.0 if post_submit_ticks["count"] == 1 else 11.0
        return 0.0
    expect_error(lambda: direct_invoke(terminal, monotonic=clock),
                 "submission uncertain")
    assert terminal.commands.count("char-write-req 0x0025 AF") == 1
    assert terminal.closed


def test_airtag_direct_cleanup_failures_are_not_accepted():
    for terminal, detail in (
        (FakeTerminal(direct_events(), terminate_error="terminate refused"), "terminate refused"),
        (FakeTerminal(direct_events(), close_error="wait failed"), "wait failed"),
        (FakeTerminal(direct_events(), stay_alive=True), "still running"),
    ):
        try:
            direct_invoke(terminal)
        except ValueError as error:
            assert "cleanup failed" in str(error) and detail in str(error)
        else:
            raise AssertionError("expected cleanup failure")
        assert terminal.commands.count("char-write-req 0x0025 AF") == 1

    terminal = FakeTerminal([(1, "Connection refused")], close_error="wait failed")
    try:
        direct_invoke(terminal)
    except ValueError as error:
        assert "connection failed" in str(error) and "cleanup failed" in str(error)
        assert "wait failed" in str(error)
    else:
        raise AssertionError("expected combined primary and cleanup failure")


def test_bluez_failure_still_uses_disconnect_cleanup():
    original = module.adapter_stable_id
    module.adapter_stable_id = lambda _adapter: "a" * 64
    try:
        failed = FakeDbusError("org.bluez.Error.Failed")
        bus, _, device, characteristic, queue, _, _ = environment("FMNA", write_error=failed)
        expect_error(lambda: invoke(bus, queue), "org.bluez.Error.Failed")
        assert sum(event[0] == "write" for event in characteristic.events) == 1
        assert device.events[-1] == ("disconnect", 5)
    finally:
        module.adapter_stable_id = original


def test_identity_rechecked_before_write():
    original = module.adapter_stable_id
    values = iter(("a" * 64, "a" * 64, "a" * 64, "b" * 64))
    module.adapter_stable_id = lambda _adapter: next(values)
    try:
        bus, _, device, characteristic, queue, _, _ = environment("FMNA")
        expect_error(lambda: invoke(bus, queue), "identity changed")
        assert not any(event[0] == "write" for event in characteristic.events)
        assert device.events[-1] == ("disconnect", 5)
    finally:
        module.adapter_stable_id = original


def test_disconnect_before_write_is_not_accepted():
    original = module.adapter_stable_id
    bus, _, device, characteristic, queue, _, _ = environment("FMNA")
    checks = {"count": 0}

    def stable(_adapter):
        checks["count"] += 1
        if checks["count"] == 4:
            device.properties.values[("org.bluez.Device1", "Connected")] = False
        return "a" * 64

    module.adapter_stable_id = stable
    try:
        expect_error(lambda: invoke(bus, queue), "disconnected before command")
        assert not any(event[0] == "write" for event in characteristic.events)
        assert device.events == [("connect", 15)]
    finally:
        module.adapter_stable_id = original


def test_runtime_contracts():
    helper_text = HELPER.read_text()
    ui_text = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text()
    wrapper_text = (ROOT / "src/platform/radio_power.cpp").read_text()
    assert "DBusGMainLoop(set_as_default=True)" in helper_text
    assert 'GATTTOOL = "/usr/bin/gatttool"' in helper_text
    assert 'child.sendline("char-write-req " + handle + " AF")' in helper_text
    assert 'child.sendline("sec-level")' in helper_text
    assert 'child, "primary", PRIMARY_ROW' in helper_text
    assert '"characteristics %04x %04x" % (service_start, service_end)' in helper_text
    assert "pexpect_module.spawn(" in helper_text
    assert "shell=True" not in helper_text
    assert 'print("status\\tAccepted " + name' in helper_text
    assert "std::chrono::seconds(55)" in ui_text
    assert "attempt < 300" in wrapper_text and "attempt < 120" in wrapper_text


def main():
    test_identity_and_arguments()
    test_target_selection_is_exact_and_allowlisted()
    test_run_sound_cleanup_commands_and_preconditions()
    test_cancel_and_object_removal_cleanup()
    test_bluez_582_gatttool_output_contract()
    test_airtag_direct_success_and_exact_characteristic()
    test_airtag_direct_requires_ready_exact_adapter()
    test_airtag_direct_requires_unique_exact_service()
    test_airtag_direct_ignores_early_prompts_and_uses_completion_barriers()
    test_airtag_direct_failures_cancellation_and_uncertainty()
    test_airtag_direct_post_submit_timeout_is_uncertain_and_not_retried()
    test_airtag_direct_cleanup_failures_are_not_accepted()
    test_bluez_failure_still_uses_disconnect_cleanup()
    test_identity_rechecked_before_write()
    test_disconnect_before_write_is_not_accepted()
    test_runtime_contracts()
    print("Find My Sound helper contracts passed")


if __name__ == "__main__":
    main()
