#!/usr/bin/env python3
import importlib.machinery
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
module = importlib.machinery.SourceFileLoader(
    "monitor_session", str(ROOT / "src/platform/helpers/monitor-session")
).load_module()

assert module.channel_for_frequency(2412) == 1
assert module.channel_for_frequency(2484) == 14
assert module.channel_for_frequency(5180) == 36
assert module.channel_for_frequency(5955) == 1
assert module.channel_for_frequency(1234) == 0

bssid = b"02:13:37:12:34:56"
station = b"02:aa:bb:cc:dd:ee"
frame = module.deauth_frame(bssid, station)
assert len(frame) == 34
assert frame[:8] == b"\x00\x00\x08\x00\x00\x00\x00\x00"
assert frame[8:10] == b"\xc0\x00"
assert frame[12:18] == module.mac_bytes(station)
assert frame[18:24] == module.mac_bytes(bssid)
assert frame[24:30] == module.mac_bytes(bssid)
assert frame[-2:] == b"\x07\x00"

reverse = module.deauth_frame(bssid, station, False)
assert reverse[12:18] == module.mac_bytes(bssid)
assert reverse[18:24] == module.mac_bytes(station)
assert reverse[24:30] == module.mac_bytes(bssid)
sequenced = module.deauth_frame(bssid, station, True, 0x123)
assert sequenced[30:32] == b"\x30\x12"

parsed = module.parse_deauth_request(
    b"DEAUTH 02:13:37:12:34:56 02:AA:BB:CC:DD:EE 3\n", 96
)
assert parsed == (bssid, station, 3, 6)
assert module.parse_deauth_request(
    b"DEAUTH 02:13:37:12:34:56 ff:ff:ff:ff:ff:ff 3\n", 3
)[3] == 3

csa = module.csa_frame(bssid, b"Lab", 6, 11, 2437, 100, 0x0431, 0x321)
assert csa[8:10] == b"\x80\x00"
assert csa[12:18] == b"\xff" * 6
assert csa[18:24] == module.mac_bytes(bssid)
assert csa[24:30] == module.mac_bytes(bssid)
assert csa[30:32] == b"\x10\x32"
assert csa[40:42] == b"\x64\x00"
assert csa[42:44] == b"\x31\x04"
assert csa[44:49] == b"\x00\x03Lab"
assert b"\x03\x01\x06" in csa
assert csa[-5:] == b"\x25\x03\x01\x0b\xff"
five_ghz = module.csa_frame(bssid, b"Five", 36, 40, 5180)
assert b"\x03\x01\x24" not in five_ghz
assert b"\x01\x08\x8c\x12\x98\x24\xb0\x48\x60\x6c" in five_ghz
assert five_ghz[-5:] == b"\x25\x03\x01\x28\xff"

class PartialRadio:
    def __init__(self, *args): self.sends = 0
    def __enter__(self): return self
    def __exit__(self, *args): pass
    def settimeout(self, value): pass
    def bind(self, value): pass
    def send(self, frame):
        self.sends += 1
        return len(frame) if self.sends <= 3 else 0

real_socket = module.socket.socket
module.socket.socket = PartialRadio
try:
    assert module.transmit_csa("wlan1", bssid, b"Lab", 2437, 6, 11, 100, 0x31, 3) == 3
    assert module.transmit_deauth("wlan1", bssid, station, 3) == 3
finally:
    module.socket.socket = real_socket

csa_request = module.parse_csa_request(
    b"CSA 02:13:37:12:34:56 2437 2462 100 1073 4c6162 3\n", 96
)
assert csa_request == (bssid, b"Lab", 2437, 2462, 6, 11, 100, 1073, 3, 6)
assert module.parse_csa_request(
    b"CSA 02:13:37:12:34:56 2437 2462 100 0 - 1\n", 2
)[1] == b""

# Sustained sessions are helper-bounded by canonical protocol fields, wall time,
# and a per-arm budget. A completed END permits a fresh explicit bounded arm.
assert module.parse_attack_begin(b"BEGIN_ATTACK 300 4096\n") == (300, 4096)
for invalid in (b"BEGIN_ATTACK 030 12\n", b"BEGIN_ATTACK 1 00\n",
                b"BEGIN_ATTACK +1 2\n", b"BEGIN_ATTACK 1 2 extra\n"):
    try:
        module.parse_attack_begin(invalid)
        raise AssertionError("non-canonical attack window accepted")
    except ValueError:
        pass

clock = [100.0]
limiter = module.AttackLimiter(lambda: clock[0])
assert limiter.begin(300, 4096) == (300, 4096)
try:
    limiter.begin(300, 4096)
    raise AssertionError("active attack window replaced")
except ValueError as error:
    assert str(error) == "Attack window already active"
limiter.charge(6)
try:
    limiter.charge(6)
    raise AssertionError("sub-500ms sustained burst accepted")
except ValueError as error:
    assert str(error) == "Attack cadence limited"
clock[0] += 0.5
limiter.charge(6)
limiter.end()
assert limiter.begin(300, 6) == (299, 6)
try:
    limiter.charge(6)
    raise AssertionError("END/BEGIN reset the sustained burst cadence")
except ValueError as error:
    assert str(error) == "Attack cadence limited"
clock[0] = 200.0
limiter.end()
assert limiter.begin(300, 6) == (200, 6)
limiter.charge(6)
try:
    limiter.charge(1)
    raise AssertionError("window budget reset accepted")
except ValueError:
    pass
limiter.end()
# Legacy one-shot requests retain their historical 96-frame total and do not
# inherit the sustained-window cadence rule.
limiter.charge(module.LEGACY_TRANSMIT_FRAMES)
try:
    limiter.charge(1)
    raise AssertionError("legacy one-shot budget exceeded")
except ValueError:
    pass

clock[0] = 500.0
expiring = module.AttackLimiter(lambda: clock[0])
expiring.begin(1, 6)
clock[0] += 1.0
try:
    expiring.charge(1)
    raise AssertionError("expired attack window accepted")
except ValueError as error:
    assert str(error) == "Attack window expired"

clock[0] = 1000.0
# Privileged entry rejects missing/invalid immutable identity before touching sysfs.
for args, expected in [
    (("wlan1", "0", "02:00:00:00:00:01", "-", "/sys/devices/phy0", "1"), "Invalid expected ifindex"),
    (("wlan1", "4", "bad", "-", "/sys/devices/phy0", "1"), "Invalid expected MAC"),
    (("wlan1", "4", "-", "-", "/sys/devices/phy0", "1"), "Physical identity required"),
    (("wlan1", "4", "02:00:00:00:00:01", "-", "/sys/devices/phy0", "x"), "Invalid recovery policy"),
]:
    try:
        module.lease(*args)
        raise AssertionError("invalid privileged identity accepted")
    except ValueError as error:
        assert str(error) == expected

# Recovery must preserve helper-lifetime time accounting across END/BEGIN.
time_limited = module.AttackLimiter(lambda: clock[0])
assert time_limited.begin(300, 1) == (300, 1)
clock[0] += 125.0
time_limited.end()
assert time_limited.begin(300, 1) == (175, 1)
clock[0] += 175.0
try:
    time_limited.begin(1, 1)
    raise AssertionError("helper-lifetime time allowance reset by restart")
except ValueError as error:
    assert str(error) == "Attack time exhausted"

# A legacy one-shot between bounded grants also consumes the same lifetime frame budget.
clock[0] = 2000.0
frame_limited = module.AttackLimiter(lambda: clock[0])
assert frame_limited.begin(1, 4096) == (1, 4096)
frame_limited.charge(4090)
frame_limited.end()
frame_limited.charge(module.LEGACY_TRANSMIT_FRAMES)
assert frame_limited.begin(1, 4096) == (1, 4006)

# Ordinary bounded grants remain renewable only until their full lifetime budget is spent.
clock[0] = 3000.0
ordinary = module.AttackLimiter(lambda: clock[0])
assert ordinary.begin(300, 4096) == (300, 4096)
ordinary.charge(4096)
ordinary.end()
clock[0] += module.MIN_ATTACK_BURST_INTERVAL
assert ordinary.begin(300, 4096) == (300, 4096)
ordinary.charge(4096)
ordinary.end()
try:
    ordinary.begin(1, 1)
    raise AssertionError("ordinary lifetime frame budget renewed")
except ValueError as error:
    assert str(error) == "Transmit budget exhausted"

clock[0] = 2000.0
handshake = module.AttackLimiter(lambda: clock[0])
for wrong in ((119, 1440), (120, 1439), (121, 1440)):
    try:
        handshake.begin_handshake(*wrong)
        raise AssertionError("wrong handshake limits accepted")
    except ValueError as error:
        assert str(error) == "Invalid handshake window"
try:
    handshake.begin_handshake(120, 1440, renew=True)
    raise AssertionError("renew accepted before initial handshake grant")
except ValueError as error:
    assert str(error) == "Handshake END required"
assert handshake.begin_handshake(120, 1440) == (120, 1440)
try:
    handshake.begin(1, 1)
    raise AssertionError("ordinary grant entered active handshake session")
except ValueError as error:
    assert str(error) == "Handshake session active"
for command in ("deauth", "csa"):
    try:
        handshake.charge(1, command)
        raise AssertionError("generic transmit exploited active handshake grant")
    except ValueError as error:
        assert str(error) == "Handshake command required"
try:
    handshake.begin_handshake(120, 1440, renew=True)
    raise AssertionError("overlapping handshake renewal accepted")
except ValueError as error:
    assert str(error) == "Attack window already active"
clock[0] += 120.0
try:
    handshake.charge(1, "handshake_deauth")
    raise AssertionError("expired handshake burst accepted")
except ValueError as error:
    assert str(error) == "Attack window expired"
try:
    handshake.begin_handshake(120, 1440, renew=True)
    raise AssertionError("passive expiry renewed without END")
except ValueError as error:
    assert str(error) == "Attack window already active"
handshake.end()
try:
    handshake.begin(1, 1)
    raise AssertionError("ordinary grant entered paused handshake session")
except ValueError as error:
    assert str(error) == "Handshake session active"
for command in ("deauth", "csa"):
    try:
        handshake.charge(1, command)
        raise AssertionError("generic transmit exploited paused handshake session")
    except ValueError as error:
        assert str(error) == "Handshake command required"
try:
    handshake.charge(1, "handshake_deauth")
    raise AssertionError("dedicated transmit used while handshake paused")
except ValueError as error:
    assert str(error) == "Handshake arm inactive"
for _ in range(8):
    assert handshake.begin_handshake(120, 1440, renew=True) == (120, 1440)
    handshake.charge(1440, "handshake_deauth")
    handshake.end()
    clock[0] += module.MIN_ATTACK_BURST_INTERVAL
try:
    handshake.begin_handshake(120, 1440)
    raise AssertionError("initial handshake command reused as renewal")
except ValueError as error:
    assert str(error) == "Handshake already initialized"
handshake.finish_handshake()
assert handshake.begin_handshake(120, 1440) == (120, 1440)
handshake.finish_handshake()

for seconds, frames in ((301, 1), (1, 4097), (0, 1), (1, 0)):
    bounded = module.AttackLimiter(lambda: 0.0)
    try:
        bounded.begin(seconds, frames)
        raise AssertionError("out-of-range attack window accepted")
    except ValueError:
        pass

for invalid, budget in (
    (b"CSA 02:13:37:12:34:56 2437 2437 100 49 4c6162 3\n", 96),
    (b"CSA 02:13:37:12:34:56 2437 5180 100 49 4c6162 3\n", 96),
    (b"CSA 02:13:37:12:34:56 5955 5975 100 49 4c6162 3\n", 96),
    (b"CSA ff:ff:ff:ff:ff:ff 2437 2462 100 49 4c6162 3\n", 96),
    (b"CSA 02:13:37:12:34:56 2437 2462 100 49 4c6162 3\n", 5),
    (b"CSA 02:13:37:12:34:56 2437 2462 100 049 4c6162 3\n", 96),
    (b"CSA malformed\n", 96),
    (b"DEAUTH 02:13:37:12:34:56 00:00:00:00:00:00 3\n", 96),
    (b"DEAUTH 02:13:37:12:34:56 02:13:37:12:34:56 3\n", 96),
    (b"DEAUTH 02:13:37:12:34:56 02:aa:bb:cc:dd:ee 3\n", 5),
    (b"DEAUTH malformed\n", 96),
):
    try:
        parser = module.parse_csa_request if invalid.startswith(b"CSA") else module.parse_deauth_request
        parser(invalid, budget)
        raise AssertionError("invalid request accepted")
    except ValueError:
        pass
