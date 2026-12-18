"""Representative broadcast frames and malformed input for the LAN listener."""
import importlib.machinery
import importlib.util
from pathlib import Path
import struct
import unittest

path = Path(__file__).resolve().parents[1] / "src/platform/helpers/lan-activity-session"
loader = importlib.machinery.SourceFileLoader("lan_activity_session", str(path))
spec = importlib.util.spec_from_loader(loader.name, loader)
module = importlib.util.module_from_spec(spec)
loader.exec_module(module)


def ethernet(kind, payload):
    return bytes.fromhex("ffffffffffff001122334455") + kind.to_bytes(2, "big") + payload


def ipv4_udp(source_port, dest_port, payload):
    header = bytearray(20)
    header[0], header[9] = 0x45, 17
    header[12:16], header[16:20] = bytes([192, 168, 1, 50]), bytes([224, 0, 0, 251])
    udp = struct.pack("!HHHH", source_port, dest_port, len(payload) + 8, 0) + payload
    return ethernet(0x0800, bytes(header) + udp)


class ParserTest(unittest.TestCase):
    def test_arp_and_truncated_frame(self):
        arp = bytes.fromhex("0001080006040001001122334455c0a80132") + bytes(6) + bytes([192, 168, 1, 1])
        self.assertEqual(module.parse_frame(ethernet(0x0806, arp)),
                         ("ARP", "192.168.1.50", "00:11:22:33:44:55", "Who has 192.168.1.1"))
        self.assertIsNone(module.parse_frame(ethernet(0x0806, arp[:15])))

    def test_mdns_dhcp_and_ssdp(self):
        mdns = bytes(12) + b"\x04test\x05local\x00" + bytes([0, 1, 0, 1])
        self.assertEqual(module.parse_frame(ipv4_udp(5353, 5353, mdns))[3], "Query  test.local")
        dhcp = bytearray(240)
        dhcp[236:240] = b"\x63\x82\x53\x63"
        dhcp += bytes([53, 1, 1, 12, 6]) + b"sensor" + bytes([255])
        self.assertEqual(module.parse_frame(ipv4_udp(68, 67, dhcp))[3], "Discover  sensor")
        ssdp = b"NOTIFY * HTTP/1.1\r\nHOST: 239.255.255.250\r\n"
        self.assertEqual(module.parse_frame(ipv4_udp(1900, 1900, ssdp))[0], "SSDP")

    def test_lldp_and_ipv6_nd(self):
        lldp = bytes([0x0a, 4]) + b"sw01" + bytes([0, 0])
        self.assertEqual(module.parse_frame(ethernet(0x88cc, lldp))[3], "sw01")
        ip6 = bytearray(44)
        ip6[0], ip6[6], ip6[40] = 0x60, 58, 134
        ip6[8:24] = bytes.fromhex("fe800000000000000000000000000001")
        self.assertEqual(module.parse_frame(ethernet(0x86dd, ip6))[0], "IPv6 ND")
        self.assertIsNone(module.parse_frame(b"\x00" * 8))


if __name__ == "__main__":
    unittest.main()
