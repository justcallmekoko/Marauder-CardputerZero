#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
import importlib.machinery
import importlib.util
from pathlib import Path
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HELPER = ROOT / "src/platform/helpers/bluetooth-advertise-session"
loader = importlib.machinery.SourceFileLoader("bluetooth_advertise_session", str(HELPER))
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


class Manager:
    def __init__(self, fail=False, unregister_error=None):
        self.events = []
        self.fail = fail
        self.unregister_error = unregister_error

    def RegisterAdvertisement(self, path, options):
        self.events.append(("register", path, options))
        if self.fail:
            raise RuntimeError("busy")

    def UnregisterAdvertisement(self, path):
        self.events.append(("unregister", path))
        if self.unregister_error:
            raise self.unregister_error


class NamedError(RuntimeError):
    def __init__(self, name):
        super().__init__(name)
        self.name = name

    def get_dbus_name(self):
        return self.name


class Scalar(int):
    pass


class Array(list):
    def __init__(self, values, signature=None):
        super().__init__(values)
        self.signature = signature


class Dictionary(dict):
    def __init__(self, values, signature=None):
        super().__init__(values)
        self.signature = signature


class ServiceObject:
    def __init__(self, bus, path):
        self.bus = bus
        self.path = path


def method(interface, in_signature="", out_signature=""):
    def decorate(function):
        function.dbus_contract = (interface, in_signature, out_signature)
        return function
    return decorate


class FakeDbus:
    String = str
    UInt16 = Scalar
    Byte = Scalar
    Array = Array
    Dictionary = Dictionary

    class service:
        Object = ServiceObject
        method = staticmethod(method)

    class exceptions:
        DBusException = NamedError


def test_identity_and_arguments():
    with tempfile.TemporaryDirectory() as raw:
        root = Path(raw)
        sys_class = root / "sys/class"
        physical = root / "devices/platform/uart-bluetooth"
        physical.mkdir(parents=True)
        node = sys_class / "bluetooth/hci7"
        node.mkdir(parents=True)
        (node / "device").symlink_to(physical, target_is_directory=True)
        stable = module.adapter_stable_id("hci7", sys_class)
        assert len(stable) == 64
        assert module.validate_args(["hci7", stable, "AbCd", "10"], sys_class) == ("hci7", stable, "AbCd", 10)
        expect_error(lambda: module.validate_args(["hci7", "0" * 64, "AbCd", "10"], sys_class),
                     "identity changed")
        expect_error(lambda: module.validate_args(["hci7", stable, "bad name", "10"], sys_class),
                     "Invalid Swift Pair name")
        expect_error(lambda: module.validate_args(["hci7", stable, "Valid", "11"], sys_class),
                     "Invalid advertisement duration")

        moved = root / "devices/platform/another-port/uart-bluetooth"
        moved.mkdir(parents=True)
        (node / "device").unlink()
        (node / "device").symlink_to(moved, target_is_directory=True)
        assert module.adapter_stable_id("hci7", sys_class) != stable


def test_controller_limits():
    module.validate_controller(True, False, 5, 0)
    expect_error(lambda: module.validate_controller(False, False, 5, 0), "adapter is off")
    expect_error(lambda: module.validate_controller(True, True, 5, 0), "busy discovering")
    expect_error(lambda: module.validate_controller(True, False, 0, 0), "No Bluetooth advertisement")
    expect_error(lambda: module.validate_controller(True, False, 5, 5), "No Bluetooth advertisement")


def test_lifecycle_cleanup():
    emitted = []
    manager = Manager()
    identities = iter((True, True))
    module.run_registered(manager, "/ad", {}, lambda: None, emitted.append,
                          lambda: next(identities))
    assert manager.events == [("register", "/ad", {}), ("unregister", "/ad")]
    assert emitted == ["status\tReady", "status\tDone"]

    manager = Manager()
    expect_error(lambda: module.run_registered(manager, "/ad", {},
                                               lambda: (_ for _ in ()).throw(RuntimeError("loop failed")),
                                               emitted.append, lambda: True), "loop failed")
    assert manager.events == [("register", "/ad", {}), ("unregister", "/ad")]

    manager = Manager(fail=True)
    expect_error(lambda: module.run_registered(manager, "/ad", {}, lambda: None,
                                               emitted.append, lambda: True), "busy")
    assert manager.events == [("register", "/ad", {})]

    manager = Manager()
    identities = iter((True, False))
    expect_error(lambda: module.run_registered(manager, "/ad", {}, lambda: None,
                                               emitted.append, lambda: next(identities)),
                 "identity changed")
    assert manager.events == [("register", "/ad", {}), ("unregister", "/ad")]

    released = {"value": False}
    manager = Manager()
    module.run_registered(manager, "/ad", {}, lambda: released.update(value=True),
                          emitted.append, lambda: True, lambda: released["value"])
    assert manager.events == [("register", "/ad", {})]

    class ReleaseRaceManager(Manager):
        def UnregisterAdvertisement(self, path):
            released["value"] = True
            super().UnregisterAdvertisement(path)

    released["value"] = False
    manager = ReleaseRaceManager(
        unregister_error=NamedError("org.bluez.Error.DoesNotExist"))
    module.run_registered(manager, "/ad", {}, lambda: None, emitted.append,
                          lambda: True, lambda: released["value"])

    released["value"] = False
    manager = ReleaseRaceManager(unregister_error=NamedError("org.bluez.Error.Failed"))
    expect_error(lambda: module.run_registered(manager, "/ad", {}, lambda: None,
                                               emitted.append, lambda: True,
                                               lambda: released["value"]), "Failed")


def test_advertisement_contract_and_release():
    stopped = []
    cls = module.make_advertisement_class(
        FakeDbus, object(), "/ad", "AbCd", 10, lambda: stopped.append(True))
    advertisement = cls()
    assert advertisement.values["Type"] == "broadcast"
    manufacturer = advertisement.values["ManufacturerData"]
    assert manufacturer.signature == "qv"
    assert list(manufacturer) == [0x0006]
    value = manufacturer[0x0006]
    assert value.signature == "y"
    assert bytes(value) == b"\x03\x00\x80AbCd"
    assert advertisement.values["Timeout"] == 10
    assert cls.Get.dbus_contract == ("org.freedesktop.DBus.Properties", "ss", "v")
    assert cls.GetAll.dbus_contract == ("org.freedesktop.DBus.Properties", "s", "a{sv}")
    assert cls.Release.dbus_contract == ("org.bluez.LEAdvertisement1", "", "")
    advertisement.Release()
    assert advertisement.released and stopped == [True]


def main():
    test_identity_and_arguments()
    test_controller_limits()
    test_lifecycle_cleanup()
    test_advertisement_contract_and_release()
    print("Bluetooth advertise helper contracts passed")


if __name__ == "__main__":
    main()
