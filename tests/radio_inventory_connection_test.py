"""A saved off preference must not disconnect the device's active Wi-Fi link."""
from importlib.machinery import SourceFileLoader
from importlib.util import module_from_spec, spec_from_loader
from pathlib import Path
from types import SimpleNamespace
import sys
import tempfile

source = Path(__file__).resolve().parents[1] / "src/platform/helpers/radio-inventory"
loader = SourceFileLoader("radio_inventory_under_test", str(source))
spec = spec_from_loader(loader.name, loader)
module = module_from_spec(spec)
sys.modules[spec.name] = module
loader.exec_module(module)

adapter = module.Device("WiFi", "wlan1", "External USB", "WiFi adapter", "phy1", "", "On",
                        "stable-identity", "/sys/class/rfkill/rfkill1")
original_run = module.subprocess.run
original_set_soft = module.set_soft
original_sys = module.SYS
changes = []
try:
    with tempfile.TemporaryDirectory() as directory:
        module.SYS = Path(directory)
        for name in ("wlan0", "wlan1"):
            (module.SYS / "net" / name / "phy80211").mkdir(parents=True)
        module.set_soft = lambda device, blocked: changes.append((device.name, blocked))
        def connected(*args, **kwargs):
            name = args[0][2]
            return SimpleNamespace(stdout="Connected to aa:bb:cc:dd:ee:ff\n"
                                   if name == "wlan0" else "Not connected.\n", returncode=0)
        module.subprocess.run = connected
        try:
            module.change(adapter, False)
            raise AssertionError("Idle adapter blocked while another Wi-Fi link was connected")
        except ValueError:
            pass
        assert not changes
        module.subprocess.run = lambda *args, **kwargs: SimpleNamespace(
            stdout="Not connected.\n", returncode=0)
        module.change(adapter, False)
        assert changes == [("wlan1", True)]
finally:
    module.subprocess.run = original_run
    module.set_soft = original_set_soft
    module.SYS = original_sys
