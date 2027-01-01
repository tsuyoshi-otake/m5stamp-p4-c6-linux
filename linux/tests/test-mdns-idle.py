#!/usr/bin/env python3
"""Exercise the native mDNS responder with legacy unicast on loopback."""
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[1] / "buildroot-external/package/mdns-answer/src/mdnsd.c"
LOOPBACK = "127.0.0.1"
A, ANY, IN = 1, 255, 1


def local_name(label):
    return bytes([len(label)]) + label + b"\x05local\x00"


def query(name, txid, kind):
    return struct.pack("!6H", txid, 0, 1, 0, 0, 0) + name + struct.pack("!HH", kind, IN)


class MDNS(unittest.TestCase):
    def check_reply(self, client, target, name, txid, kind):
        client.sendto(query(name, txid, kind), target)
        packet, sender = client.recvfrom(2048)
        self.assertEqual(sender, target)
        self.assertEqual(packet[:12], struct.pack("!6H", txid, 0x8400, 1, 1, 0, 0))
        end = 12 + len(name) + 4
        # Older builds normalize the question to A even for an ANY query.
        self.assertIn(packet[12:end], (name + struct.pack("!HH", kind, IN),
                                       name + struct.pack("!HH", A, IN)))
        expected = name + struct.pack("!HHIH", A, IN, 120, 4) + socket.inet_aton(LOOPBACK)
        self.assertEqual(packet[end:], expected)

    def exercise(self, binary):
        host = socket.gethostname().encode()
        name = local_name(host)
        other = local_name(b"other" if host.lower() != b"other" else b"different")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client, \
                socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            # Hold both source ports while choosing a separate daemon port.
            # A source port equal to the destination would request multicast.
            client.bind((LOOPBACK, 0))
            probe.bind((LOOPBACK, 0))
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as port:
                port.bind((LOOPBACK, 0))
                target = port.getsockname()
            self.assertNotEqual(target[1], 5353)
            with subprocess.Popen([binary, "-i", "lo", "-p", str(target[1])]) as daemon:
                try:
                    # Wait for bind and membership without a fixed startup sleep.
                    # Isolate any late retry responses from the assertions.
                    probe.settimeout(0.05)
                    for _ in range(60):
                        self.assertIsNone(daemon.poll(), "mdnsd exited during startup")
                        probe.sendto(query(name, 1, A), target)
                        try:
                            probe.recvfrom(2048)
                            break
                        except socket.timeout:
                            pass
                    else:
                        self.fail("mdnsd did not answer on loopback")

                    client.settimeout(1)
                    self.check_reply(client, target, name, 0x1234, A)
                    client.sendto(query(other, 0x2345, A), target)
                    client.settimeout(0.2)
                    with self.assertRaises(socket.timeout):
                        client.recvfrom(2048)
                    client.settimeout(1)
                    self.check_reply(client, target, name, 0x3456, ANY)
                finally:
                    daemon.terminate()
                    try:
                        daemon.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        daemon.kill()

    def test_link_events(self):
        with tempfile.TemporaryDirectory() as d:
            binary = Path(d) / "wait"
            flags = ["cc", "-Wall", "-Wextra", "-Werror", "-Os", "-std=gnu11"]
            subprocess.run(flags + ["-I", SOURCE.parent, Path(__file__).with_name("test-mdns-wait.c"),
                                    "-o", binary], check=True)
            subprocess.run([binary], check=True, timeout=5)
            # Check the freestanding C path even on hosts without an RV32 compiler.
            subprocess.run(flags + ["-ffreestanding", "-fno-builtin", "-DMDNS_RV32",
                                    "-fsyntax-only", SOURCE], check=True)

    def test_legacy_loopback(self):
        with tempfile.TemporaryDirectory() as d:
            binary = Path(d) / "mdnsd"
            subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-Os",
                            SOURCE, "-o", binary], check=True)
            self.exercise(binary)


if __name__ == "__main__":
    unittest.main()
