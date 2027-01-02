"""Offline verdict and image tests. No network, toolchain or hardware."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import p4linux as emu


class SmokeTest(unittest.TestCase):
    def test_timer_dtb(self):
        from unittest.mock import patch
        offset = 0xf10000
        blob = b'bootargs = "init=/sbin/init";'.ljust(64)
        raw = b'\0' * offset + b'DTB!' + (64).to_bytes(4, 'big') + blob[8:] + b'\xff' * 96
        def fake_dtc(args, input):
            return blob if input.startswith(b'DTB!') else input
        with patch.object(emu.subprocess, 'check_output', side_effect=fake_dtc):
            result = emu.emulator_dtb(raw, 'dtc', 'periodic')
            self.assertEqual(len(result), len(raw))
            self.assertIn(b'nohz=off highres=off init=', result[offset:])
            self.assertNotIn(b'nohz=off', emu.emulator_dtb(raw, 'dtc', 'lowres')[offset:])
            with self.assertRaises(ValueError):
                emu.emulator_dtb(raw[:-96] + b'X' * 96, 'dtc', 'periodic')
            blob = b'bootargs = "highres=off";'
            with self.assertRaises(ValueError):
                emu.emulator_dtb(raw, 'dtc', 'periodic')

    def test_timeout_or_boot_prompt_alone_is_not_success(self):
        for mode in ("stock", "check", "console", "sdio", "hosted", "c6"):
            self.assertTrue(emu.check_output("stamp", mode, "~ # "))

    def test_c6_needs_the_adapter_transport(self):
        log = "network_adapter NG-1.0.6.0.1\n"
        self.assertTrue(emu.check_output("", "c6", log))
        self.assertFalse(emu.check_output("", "c6", log + emu.C6_READY))

    def test_bus_and_network_are_separate(self):
        log = """P4 Machine model: M5Stack Tab5
P4 Linux version 7.2.11
P4 ES_OVERLAY COMPLETE
P4 ES_BOOT_FAT OK:
P4 C6 rail on, C6 reset GPIO15 released
C6 NG-1.0.6.0.1
C6 FW_SDIO_SLAVE: Using SDIO interface
BRIDGE CMD52 count=1 ack=1
P4 mmc1: new SDIO card at address 0001
C6 FW_MAIN: Start Data Path
BRIDGE CMD53 count=1 cmd52=108 fn=1 dir=read address=0x1f7d8 ack=1 length=40 nonzero=1
C6 FW_MAIN: INIT Interface command
BRIDGE CMD53 count=2 cmd52=113 fn=1 dir=write address=0x1f7ec ack=1 length=20 nonzero=1
P4 ES_SDIO_LOAD_OK
P4 ~ # """ + "\n"
        check = lambda text: emu.check_output("tab5", "sdio", text)
        self.assertFalse(check(log))
        self.assertFalse(check(log.replace("~ # ", emu.READY)))
        self.assertTrue(check(log.replace("P4 ~ # ", "C6 " + emu.READY)))
        self.assertTrue(emu.check_output("stamp", "sdio", log))
        self.assertTrue(emu.check_output("tab5", "hosted", log))
        self.assertFalse(emu.check_output("tab5", "hosted", log + emu.NETWORK))
        self.assertTrue(emu.check_output("tab5", "hosted", log + emu.NETWORK + "\nwlan0 did not appear"))
        def strict(extra):
            return emu.check_output("tab5", "hosted", log + emu.NETWORK + "\n" + extra,
                                    require_dhcp=True)
        ap = "P4 M3-lab: SoftAP started [redacted]\n"
        dhcp = "P4 M3-lab: udhcpd ready on wlan0 (192.168.4.1)\n"
        self.assertFalse(strict(dhcp + ap))
        for failure in ("Command[0x19] timed out", "Command[0xA] timed out",
                        "read_packet: Failed to read data - -22", "RX counter unstable",
                        "CMD53 read/write error", "Failed to read data",
                        "\nBRIDGE ERROR failure: an SDIO CMD53"):
            self.assertTrue(strict(dhcp + ap + "P4 " + failure))
        self.assertFalse(strict(dhcp + ap + "BRIDGE length=256 nonzero=0"))
        self.assertTrue(strict(ap))
        self.assertTrue(strict(ap + dhcp.replace("P4 ", "C6 ")))
        self.assertTrue(strict(dhcp + ap + "P4 [status] status=AP_DHCP_FAILED"))
        self.assertTrue(strict(ap + "P4 M3-lab: udhcpd launch requested but not ready"))
        for token in ("CMD52 count=", "dir=read", "dir=write", "nonzero=1",
                      "ack=1", "new SDIO card", "INIT Interface", "C6 rail on"):
            with self.subTest(token=token):
                self.assertTrue(check(log.replace(token, "-")))
        self.assertTrue(check(log + "Kernel panic"))

    def test_waiting_is_not_an_interactive_session(self):
        boot = ("Linux version 7.2.11\nMachine model: M5Stack Tab5\n"
                "ES_OVERLAY COMPLETE\nES_BOOT_FAT OK:\n")
        self.assertFalse(emu.check_output("tab5", "stock", boot + emu.READY))
        self.assertFalse(emu.check_output("tab5", "stock", boot + emu.PROMPT))
        self.assertTrue(emu.check_output("tab5", "stock", boot + "no console"))
        # A terminal can be ready even when the loader killed a service.
        failed = boot + "binfmt_flat: reloc outside program 0x1234, killing respawn!\n" + emu.READY
        self.assertIn("guest failure", emu.check_output("tab5", "stock", failed))
        active = boot + "TEST_TERMS_OK\n" + emu.READY + "\n~ # \nFIRST_23_/bin/vi\nLinux riscv32\nSECOND_43\n"
        self.assertFalse(emu.check_output("tab5", "console", active))
        for token in ("TEST_TERMS_OK", "~ # ", "FIRST_23_/bin/vi", "Linux riscv32", "SECOND_43"):
            self.assertTrue(emu.check_output("tab5", "console", active.replace(token, "")))
        for tty in ("tty1", "ttyGS1"):
            self.assertIn(f"s/^{tty}::/ttyS0::/", emu.console_boot(tty))
        with self.assertRaises(ValueError):
            emu.console_boot("tty2")

    def test_two_logins_require_a_second_ready_signal(self):
        # Act like an emulator. A second command before the next login
        # or the loss of the first byte must not pass the interactive test.
        script = """
import sys
print('boot\\nTEST_TERMS_OK', flush=True)
print(sys.argv[1], flush=True)
assert sys.stdin.buffer.read(1) == b'e'
if sys.argv[1] != '~ # ': print('~ # ', flush=True)
assert sys.stdin.buffer.read(3) == b'cho'
while sys.stdin.buffer.read(1) != b'\\r': pass
print('FIRST_23_/bin/vi\\nLinux riscv32\\n~ # ', flush=True)
assert sys.stdin.buffer.read(5) == b'exit\\r'
if sys.argv[2] == 'good':
    print(sys.argv[1], flush=True)
    assert sys.stdin.buffer.read(4) == b'echo'
print('SECOND_43', flush=True)
"""
        for ready in (emu.READY, emu.PROMPT):
            for case in ("good", "bad"):
                cmd = [sys.executable, "-c", script, ready, case]
                rc, output, err = emu.drive_console(cmd, Path(__file__).parent, 5, True)
                self.assertEqual(rc == 0, case == "good", (output, err))

    def test_redacts_console_credentials(self):
        self.assertEqual(emu.clean("safe\r\nES_CREDENTIALS NEW: ...\npsk = ..."),
                         "safe\n[credentials redacted]\n[credentials redacted]")

    def test_bad_image_or_cache_rejected(self):
        with self.assertRaises(ValueError):
            emu.uart_image(bytes(1024))
        with self.assertRaises(ValueError):
            emu.verbose_boot(bytes(1024))
        with self.assertRaises(ValueError):
            emu.verify(b"bad", emu.IMAGES["tab5"])


if __name__ == "__main__":
    unittest.main()
