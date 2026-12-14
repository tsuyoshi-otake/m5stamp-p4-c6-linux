#!/usr/bin/env python3
"""Host regression tests for ``boot-commit --check-fat``.

The checker is deliberately fail-closed: it may clear only the FAT dirty bit
in a complete, internally-owned FAT12 image.  Every rejection below also
checks that the input file is byte-for-byte unchanged.
"""
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "linux/buildroot-external/package/boot-commit/src/boot-commit.c"

BPS = 512
TOTAL_SECTORS = 512
RESERVED_SECTORS = 1
FATS = 2
FAT_SECTORS = 1
ROOT_ENTRIES = 64
ROOT_SECTORS = 4
SECTORS_PER_CLUSTER = 4
DATA_START = RESERVED_SECTORS + FATS * FAT_SECTORS + ROOT_SECTORS
DATA_OFFSET = DATA_START * BPS
CLUSTER_BYTES = SECTORS_PER_CLUSTER * BPS
CLUSTER_COUNT = (TOTAL_SECTORS * BPS - DATA_OFFSET) // CLUSTER_BYTES
CLUSTER_END = 2 + CLUSTER_COUNT
EOC = 0xFFF


def fat12_set(fat: bytearray, cluster: int, value: int) -> None:
    """Set one FAT12 entry without disturbing its packed neighbour."""
    off = cluster + cluster // 2
    if cluster & 1:
        fat[off] = (fat[off] & 0x0F) | ((value & 0x0F) << 4)
        fat[off + 1] = value >> 4
    else:
        fat[off] = value & 0xFF
        fat[off + 1] = (fat[off + 1] & 0xF0) | (value >> 8)


def entry(name: bytes, attr: int, first_cluster: int, size: int) -> bytes:
    assert len(name) == 11
    out = bytearray(32)
    out[:11] = name
    out[11] = attr
    out[26:28] = first_cluster.to_bytes(2, "little")
    out[28:32] = size.to_bytes(4, "little")
    return bytes(out)


def image(entries=(), directory_entries=(), links=(), orphan=()) -> bytes:
    """A small valid FAT12 image, with optional root and one subdirectory."""
    boot = bytearray(BPS)
    boot[:38] = bytes.fromhex(
        "eb3c906d6b66732e66617400020401000240000002f8010010000200000000000000000080"
    )
    boot[37] = 1                 # dirty, private RAM working copy
    boot[16] = FATS
    boot[17:19] = ROOT_ENTRIES.to_bytes(2, "little")
    boot[19:21] = TOTAL_SECTORS.to_bytes(2, "little")
    boot[22:24] = FAT_SECTORS.to_bytes(2, "little")
    boot[510:512] = b"\x55\xaa"

    fat = bytearray(BPS)
    fat12_set(fat, 0, 0xFF8)
    fat12_set(fat, 1, EOC)
    for cluster, target in links:
        fat12_set(fat, cluster, target)
    for cluster in orphan:
        fat12_set(fat, cluster, EOC)

    root = bytearray(ROOT_ENTRIES * 32)
    for n, item in enumerate(entries):
        root[n * 32:(n + 1) * 32] = item

    data = bytearray(CLUSTER_COUNT * CLUSTER_BYTES)
    if directory_entries:
        # The caller's directory entry points to cluster 3.
        for n, item in enumerate(directory_entries):
            data[CLUSTER_BYTES + n * 32:CLUSTER_BYTES + (n + 1) * 32] = item

    return bytes(boot + fat + fat + root + data).ljust(TOTAL_SECTORS * BPS, b"\0")


def normal_image() -> bytes:
    # ROOT.TXT owns 2; SUBDIR owns 3; SUBDIR/INNER.TXT owns 4.  The
    # directory has normal dot entries so recursive directory traversal is
    # required, rather than merely walking the root directory.
    root = (
        entry(b"ROOT    TXT", 0x20, 2, 1),
        entry(b"SUBDIR     ", 0x10, 3, 0),
    )
    subdir = (
        entry(b".          ", 0x10, 3, 0),
        entry(b"..         ", 0x10, 0, 0),
        entry(b"INNER   TXT", 0x20, 4, 1),
    )
    return image(root, subdir, ((2, EOC), (3, EOC), (4, EOC)))


def mutate(data: bytes, fn) -> bytes:
    changed = bytearray(data)
    fn(changed)
    return bytes(changed)


def fat_offset(copy: int = 0) -> int:
    return (RESERVED_SECTORS + copy * FAT_SECTORS) * BPS


def set_image_fat(data: bytearray, cluster: int, value: int, copy: int = 0) -> None:
    view = data[fat_offset(copy):fat_offset(copy) + BPS]
    fat12_set(view, cluster, value)
    data[fat_offset(copy):fat_offset(copy) + BPS] = view


def cases():
    good = normal_image()
    root = RESERVED_SECTORS * BPS + FATS * FAT_SECTORS * BPS
    subdir = DATA_OFFSET + CLUSTER_BYTES
    return [
        ("valid dirty FAT with a subdirectory", good, True),
        ("FAT mirrors differ", mutate(good, lambda b: set_image_fat(b, 4, 2, 1)), False),
        ("cyclic file chain", mutate(good, lambda b: [set_image_fat(b, 2, 2, n) for n in range(FATS)]), False),
        ("shared cluster", mutate(good, lambda b: b.__setitem__(root + 32 + 26, 2)), False),
        ("out of bounds cluster", mutate(good, lambda b: b.__setitem__(root + 26, CLUSTER_END)), False),
        ("orphan allocated cluster", image(
            (entry(b"ROOT    TXT", 0x20, 2, 1),), (), ((2, EOC),), (5,)), False),
        ("short chain for file size", mutate(
            good, lambda b: b.__setitem__(slice(subdir + 2 * 32 + 28,
                                                  subdir + 2 * 32 + 32),
                                          (3000).to_bytes(4, "little"))), False),
        ("long chain for file size", mutate(good, lambda b: [
            set_image_fat(b, 5, EOC, n) for n in range(FATS)] + [
            set_image_fat(b, 2, 5, n) for n in range(FATS)]), False),
        ("bad boot signature", mutate(good, lambda b: b.__setitem__(510, 0)), False),
        ("truncated image", good[:-1], False),
    ]


def compile_binary(work: Path) -> Path:
    exe = work / "boot-commit"
    subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    str(SOURCE), "-o", str(exe)], check=True)
    return exe


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        exe = compile_binary(work)
        for number, (label, data, accepted) in enumerate(cases()):
            path = work / f"case-{number}.img"
            path.write_bytes(data)
            before = path.read_bytes()
            result = subprocess.run([str(exe), "--check-fat", str(path)],
                                    text=True, capture_output=True, timeout=10)
            after = path.read_bytes()
            if accepted:
                want = bytearray(before)
                want[37] &= ~1
                assert result.returncode == 0, (label, result.stderr)
                assert after == bytes(want), f"{label}: changed more than BPB byte 37 bit 0"
            else:
                assert result.returncode != 0, f"{label}: accepted"
                assert after == before, f"{label}: invalid image was modified"
            print(f"PASS: {label}")


if __name__ == "__main__":
    main()
