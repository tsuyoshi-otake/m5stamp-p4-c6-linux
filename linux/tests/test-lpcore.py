#!/usr/bin/env python3
"""Host boundary tests for the MicroPython LP RAM helper."""
import builtins
import importlib.util
import io
import pathlib
import unittest

MODULE = pathlib.Path(__file__).parents[1] / "m3-lab/rootfs-overlay/usr/lib/micropython/lpcore.py"


def load_module():
    spec = importlib.util.spec_from_file_location("lpcore_under_test", MODULE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    module._base = None
    module.state = lambda: {"ram_base": "0x1000", "ram_bytes": "16"}
    return module


class LPReadTests(unittest.TestCase):
    def setUp(self):
        self.module = load_module()
        self.open_calls = []
        self.original_open = builtins.open

        def memory_open(path, mode="r", *args, **kwargs):
            self.open_calls.append((path, mode))
            self.assertEqual(path, self.module._DIR + "memory")
            return io.BytesIO(bytes(range(16)))

        builtins.open = memory_open

    def tearDown(self):
        builtins.open = self.original_open

    def test_explicit_zero_is_empty_bytes_without_opening_memory(self):
        self.assertEqual(self.module.read(0x1000, 0), b"")
        self.assertEqual(self.open_calls, [])

    def test_implicit_and_none_are_words_while_explicit_lengths_are_bytes(self):
        self.assertEqual(self.module.read(0x1000), 0x03020100)
        self.assertEqual(self.module.read(0x1000, None), 0x03020100)
        self.assertEqual(self.module.read(0x1000, 1), b"\x00")
        self.assertEqual(self.module.read(0x1000, 4), b"\x00\x01\x02\x03")

    def test_end_of_reserve_and_invalid_lengths(self):
        self.assertEqual(self.module.read(15, 1), b"\x0f")
        self.assertEqual(self.module.read(16, 0), b"")
        for address, count in ((15, 2), (16, 1), (17, 0), (-1, 0)):
            with self.assertRaises(ValueError):
                self.module.read(address, count)
        with self.assertRaises(ValueError):
            self.module.read(0, -1)
        with self.assertRaises(TypeError):
            self.module.read(0, "1")

    def test_short_read_is_an_error(self):
        def short_open(path, mode="r", *args, **kwargs):
            return io.BytesIO(b"\x00")

        builtins.open = short_open
        with self.assertRaises(OSError):
            self.module.read(0, 4)


if __name__ == "__main__":
    unittest.main()
