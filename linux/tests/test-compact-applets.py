"""Check the compact BusyBox profile builder without cross-compiling."""
from pathlib import Path
import os
import runpy
import struct
import tempfile
import unittest

PKG = Path(__file__).resolve().parents[1] / "buildroot-external/package/busybox-compact"
bb = runpy.run_path(str(PKG / "compact.py"))


class Compact(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.src, self.out, self.target = root / "src", root / "out", root / "target"
        for d in (self.src, self.out, self.target / "bin", self.target / "usr/bin"):
            d.mkdir(parents=True)

    def prepare(self, profile):
        names = bb["APPLETS"][profile].split()
        desktop = "CONFIG_DESKTOP=y" if profile == "codec" else "# CONFIG_DESKTOP is not set"
        config = [desktop, "CONFIG_NOMMU=y", "CONFIG_FEATURE_SUID=y",
                  "CONFIG_HUSH=y", "CONFIG_SU=y", "CONFIG_FEATURE_CATN=y",
                  "CONFIG_NC_SERVER=y", "# CONFIG_NC_EXTRA is not set",
                  "# CONFIG_FLOAT_DURATION is not set"]
        config.extend("CONFIG_" + name.upper() + "=y" for name in names)
        (self.src / ".config").write_text("\n".join(config) + "\n")
        (self.out / ".config").write_text("# CONFIG_HUSH is not set\n")
        (self.out / "busybox.links").write_text(
            "".join(f"/{'usr/' if i % 2 else ''}bin/{name}\n"
                    for i, name in enumerate(names)))
        bb["configure"](profile, self.out, self.src)
        bb["verify"](profile, self.out, self.src)
        actual = (self.out / ".config").read_text().splitlines()
        self.assertIn(desktop, actual)
        self.assertNotIn("CONFIG_SU=y", actual)
        self.assertNotIn("CONFIG_FEATURE_SUID=y", actual)

    def test_feature_drift(self):
        self.prepare("io")
        cfg = self.out / ".config"
        cfg.write_text(cfg.read_text().replace("CONFIG_FEATURE_CATN=y", ""))
        with self.assertRaises(SystemExit):
            bb["verify"]("io", self.out, self.src)

    def test_net_options(self):
        self.prepare("net")
        cfg = self.out / ".config"
        self.assertIn("CONFIG_NC_SERVER=y", cfg.read_text())
        self.assertIn("# CONFIG_NC_EXTRA is not set", cfg.read_text())
        cfg.write_text(cfg.read_text().replace("CONFIG_NC_SERVER=y", ""))
        with self.assertRaises(SystemExit):
            bb["verify"]("net", self.out, self.src)

    def test_timeout_parent_and_patch(self):
        self.prepare("codec")
        self.assertIn("CONFIG_TIMEOUT=y", (self.out / ".config").read_text())
        self.assertEqual(bb["PARENT"]["codec"], "busybox-tools")
        patch = next((PKG.parent / "busybox-tools").glob("0001-timeout-*.patch"))
        self.assertIn(patch.name, (PKG / "busybox-compact.mk").read_text())

    def test_missing_applet(self):
        self.prepare("codec")
        (self.out / "busybox.links").write_text("/bin/gzip\n")
        with self.assertRaises(SystemExit):
            bb["verify"]("codec", self.out, self.src)

    @unittest.skipUnless(os.name == "posix", "target symlinks require POSIX")
    def test_ownership_and_size(self):
        self.prepare("io")
        binary = self.target / "bin/busybox-io"
        binary.write_bytes(struct.pack(">4s6I", b"bFLT", 4, 0, 0, 0, 140000, 16384))
        binary.chmod(0o755)
        (self.target / "bin/busybox").touch()
        (self.target / "bin/other").touch()
        for rel in bb["applet_paths"]("io", self.out):
            path = self.target / rel
            if path.name == "cp":
                path.write_text("installed by another package")
            else:
                owner = "other" if path.name == "dd" else "busybox"
                path.symlink_to(os.path.relpath(self.target / "bin" / owner, path.parent))
        for _ in range(2):
            bb["link"]("io", self.out, self.target)
            bb["check"]("io", self.out, self.target)
        self.assertEqual((self.target / "bin/cat").resolve(), binary)
        self.assertEqual((self.target / "usr/bin/cp").read_text(), "installed by another package")
        self.assertEqual((self.target / "bin/dd").resolve(), self.target / "bin/other")
        binary.write_bytes(struct.pack(">4s6I", b"bFLT", 4, 0, 0, 0, 260000, 16384))
        with self.assertRaises(SystemExit):
            bb["check"]("io", self.out, self.target)


if __name__ == "__main__":
    unittest.main()
