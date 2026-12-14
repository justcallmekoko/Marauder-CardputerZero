"""A saved off preference must not disconnect the device's active Wi-Fi link."""
from importlib.machinery import SourceFileLoader
from importlib.util import module_from_spec, spec_from_loader
from pathlib import Path
from types import SimpleNamespace
import sys

source = Path(__file__).resolve().parents[1] / "src/platform/helpers/radio-inventory"
loader = SourceFileLoader("radio_inventory_under_test", str(source))
spec = spec_from_loader(loader.name, loader)
module = module_from_spec(spec)
sys.modules[spec.name] = module
loader.exec_module(module)

adapter = module.Device("WiFi", "wlan0", "Internal", "WiFi adapter", "phy0", "", "On",
                        "stable-identity", "/sys/class/rfkill/rfkill0")
original_run = module.subprocess.run
original_set_soft = module.set_soft
changes = []
try:
    module.set_soft = lambda device, blocked: changes.append((device.name, blocked))
    for output, status in (("Connected to aa:bb:cc:dd:ee:ff\n", 0),
                           ("", 1)):
        module.subprocess.run = lambda *args, **kwargs: SimpleNamespace(
            stdout=output, returncode=status)
        try:
            module.change(adapter, False)
            raise AssertionError("Connected or unverified Wi-Fi was disabled")
        except ValueError:
            pass
        assert not changes
    module.subprocess.run = lambda *args, **kwargs: SimpleNamespace(
        stdout="Not connected.\n", returncode=0)
    module.change(adapter, False)
    assert changes == [("wlan0", True)]
finally:
    module.subprocess.run = original_run
    module.set_soft = original_set_soft
