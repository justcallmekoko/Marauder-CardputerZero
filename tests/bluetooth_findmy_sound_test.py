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
            ["hci7", stable, "aa:bb:cc:dd:ee:ff", "RANDOM"], sys_class) == (
                "hci7", stable, "AA:BB:CC:DD:EE:FF", "random")
        expect_error(lambda: module.validate_args(
            ["hci7", "0" * 64, "AA:BB:CC:DD:EE:FF", "random"], sys_class),
            "identity changed")
        expect_error(lambda: module.validate_args(
            ["hci7", stable, "not-an-address", "random"], sys_class), "device address")
        expect_error(lambda: module.validate_args(
            ["hci7", stable, "AA:BB:CC:DD:EE:FF", "identity"], sys_class), "device address")
        expect_error(lambda: module.validate_args(["hci7", stable], sys_class), "address type required")


def test_target_selection_is_exact_and_allowlisted():
    profiles = (
        (module.AIRTAG_SERVICE, module.AIRTAG_CHARACTERISTIC, "AirTag", bytes((0xaf,))),
        (module.FMNA_SERVICE, module.FMNA_CHARACTERISTIC, "FMNA", bytes((1, 0, 3))),
        (module.DULT_SERVICE, module.DULT_CHARACTERISTIC, "DULT", bytes((0, 3))),
    )
    for service_uuid, characteristic_uuid, name, command in profiles:
        objects, device, characteristic = device_objects(
            service_uuid.upper(), characteristic_uuid.upper(), ("write", "notify"))
        assert module.find_device(objects, "/org/bluez/hci7", "AA:BB:CC:DD:EE:FF", "random") == device
        assert module.select_sound_target(objects, device) == (
            name, characteristic, command, True)
    objects, device, _ = device_objects(module.AIRTAG_SERVICE, module.AIRTAG_CHARACTERISTIC, ("read",))
    expect_error(lambda: module.select_sound_target(objects, device), "not writable")
    expect_error(lambda: module.find_device(
        objects, "/org/bluez/hci7", "AA:BB:CC:DD:EE:FF", "public"), "rescan")
    other, _, _ = device_objects(module.AIRTAG_SERVICE, module.AIRTAG_CHARACTERISTIC,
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
                 connect_without_reply=False):
        self.properties = properties
        self.queue = queue
        self.delayed_connect = delayed_connect
        self.fail_disconnect = fail_disconnect
        self.connect_without_reply = connect_without_reply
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
        self.properties.values[("org.bluez.Device1", "Connected")] = False
        reply_handler()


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
                disconnect_on_write_error=False, disconnect_on_write_success=False):
    choices = {
        "AirTag": (module.AIRTAG_SERVICE, module.AIRTAG_CHARACTERISTIC, ("write",)),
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
                    connect_without_reply)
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


def test_airtag_remote_disconnect_after_submission_is_accepted():
    original = module.adapter_stable_id
    module.adapter_stable_id = lambda _adapter: "a" * 64
    try:
        failed = FakeDbusError("org.bluez.Error.Failed")
        bus, _, device, characteristic, queue, _, _ = environment(
            "AirTag", write_error=failed, disconnect_on_write_error=True)
        assert invoke(bus, queue) == ("AirTag", True)
        assert any(event[0] == "write" for event in characteristic.events)
        assert device.events == [("connect", 15)]

        bus, _, device, _, queue, _, _ = environment("AirTag", write_error=failed)
        expect_error(lambda: invoke(bus, queue), "org.bluez.Error.Failed")
        assert device.events[-1] == ("disconnect", 5)

        no_reply = FakeDbusError("org.freedesktop.DBus.Error.NoReply")
        bus, _, device, _, queue, _, _ = environment(
            "AirTag", write_error=no_reply, disconnect_on_write_error=True)
        expect_error(lambda: invoke(bus, queue), "org.freedesktop.DBus.Error.NoReply")
        assert device.events == [("connect", 15)]

        bus, _, device, _, queue, _, _ = environment(
            "AirTag", disconnect_on_write_success=True)
        assert invoke(bus, queue) == ("AirTag", False)
        assert device.events == [("connect", 15)]

        not_connected = FakeDbusError("org.bluez.Error.NotConnected")
        bus, _, device, _, queue, _, _ = environment(
            "AirTag", write_error=not_connected, disconnect_on_write_error=True)
        assert invoke(bus, queue) == ("AirTag", True)
        assert device.events == [("connect", 15)]
        bus, _, device, _, queue, _, _ = environment("AirTag", write_error=not_connected)
        expect_error(lambda: invoke(bus, queue), "org.bluez.Error.NotConnected")
        assert device.events[-1] == ("disconnect", 5)

        bus, _, device, characteristic, queue, _, _ = environment("AirTag")
        characteristic.on_write_success = lambda: queue.items.append(
            lambda: device.properties.values.__setitem__(
                ("org.bluez.Device1", "Connected"), False))
        assert invoke(bus, queue) == ("AirTag", False)
        assert device.events == [("connect", 15)]

        bus, _, device, _, queue, _, _ = environment("AirTag")
        assert invoke(bus, queue) == ("AirTag", False)
        assert device.events[-1] == ("disconnect", 5)

        bus, _, device, _, queue, _, _ = environment(
            "FMNA", write_error=failed, disconnect_on_write_error=True)
        expect_error(lambda: invoke(bus, queue), "org.bluez.Error.Failed")
        assert device.events == [("connect", 15)]
    finally:
        module.adapter_stable_id = original


def test_identity_rechecked_before_write():
    original = module.adapter_stable_id
    values = iter(("a" * 64, "a" * 64, "a" * 64, "b" * 64))
    module.adapter_stable_id = lambda _adapter: next(values)
    try:
        bus, _, device, characteristic, queue, _, _ = environment("AirTag")
        expect_error(lambda: invoke(bus, queue), "identity changed")
        assert not characteristic.events
        assert device.events[-1] == ("disconnect", 5)
    finally:
        module.adapter_stable_id = original


def test_disconnect_before_write_is_not_accepted():
    original = module.adapter_stable_id
    bus, _, device, characteristic, queue, _, _ = environment("AirTag")
    checks = {"count": 0}

    def stable(_adapter):
        checks["count"] += 1
        if checks["count"] == 4:
            device.properties.values[("org.bluez.Device1", "Connected")] = False
        return "a" * 64

    module.adapter_stable_id = stable
    try:
        expect_error(lambda: invoke(bus, queue), "disconnected before command")
        assert not characteristic.events
        assert device.events == [("connect", 15)]
    finally:
        module.adapter_stable_id = original


def test_runtime_contracts():
    helper_text = HELPER.read_text()
    ui_text = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text()
    wrapper_text = (ROOT / "src/platform/radio_power.cpp").read_text()
    assert "DBusGMainLoop(set_as_default=True)" in helper_text
    assert 'outcome = "Submitted " if submitted_disconnect else "Accepted "' in helper_text
    assert 'print("status\t" + outcome + name' in helper_text
    assert "std::chrono::seconds(55)" in ui_text
    assert "attempt < 300" in wrapper_text and "attempt < 120" in wrapper_text


def main():
    test_identity_and_arguments()
    test_target_selection_is_exact_and_allowlisted()
    test_run_sound_cleanup_commands_and_preconditions()
    test_cancel_and_object_removal_cleanup()
    test_airtag_remote_disconnect_after_submission_is_accepted()
    test_identity_rechecked_before_write()
    test_disconnect_before_write_is_not_accepted()
    test_runtime_contracts()
    print("Find My Sound helper contracts passed")


if __name__ == "__main__":
    main()
