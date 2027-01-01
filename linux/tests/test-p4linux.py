"""Offline verdict and image tests. No network, toolchain or hardware."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import p4linux as emu


class SmokeTest(unittest.TestCase):
    def test_timeout_or_boot_prompt_alone_is_not_success(self):
        for mode in ("stock", "check", "sdio", "hosted", "c6"):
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
        self.assertTrue(emu.check_output("stamp", "sdio", log))
        self.assertTrue(emu.check_output("tab5", "hosted", log))
        self.assertFalse(emu.check_output("tab5", "hosted", log + emu.NETWORK))
        self.assertTrue(emu.check_output("tab5", "hosted", log + emu.NETWORK + "\nwlan0 did not appear"))
        for token in ("CMD52 count=", "dir=read", "dir=write", "nonzero=1",
                      "ack=1", "new SDIO card", "INIT Interface", "C6 rail on"):
            with self.subTest(token=token):
                self.assertTrue(check(log.replace(token, "-")))
        self.assertTrue(check(log + "Kernel panic"))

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
