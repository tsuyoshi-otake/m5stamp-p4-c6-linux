"""Restrict small BusyBox builds to applets from the matching parent."""
import os
from pathlib import Path, PurePosixPath
import re
import struct
import sys


APPLETS = {
    "io": "cat cp dd echo head ln md5sum mktemp mv printf rm sha256sum sleep "
          "tail tee tr uniq wc xxd yes",
    "codec": "cmp gzip gunzip timeout",
    "net": "nc",
}
PARENT = {"io": "busybox", "codec": "busybox-tools", "net": "busybox"}
COMMON = """
    DESKTOP INCLUDE_SUSv2 LONG_OPTS LFS TIME64 STATIC NOMMU STATIC_LIBGCC
    NO_DEBUG_LIB FEATURE_BUFFERS_USE_MALLOC MONOTONIC_SYSCALL
    FEATURE_COPYBUF_KB FEATURE_USE_SENDFILE
"""
FEATURES = {
    "io": """
        FEATURE_CATN FEATURE_CATV FEATURE_NON_POSIX_CP FEATURE_VERBOSE_CP_MESSAGE
        FEATURE_PRESERVE_HARDLINKS FEATURE_VERBOSE FEATURE_CP_LONG_OPTIONS
        FEATURE_CP_REFLINK FEATURE_DD_SIGNAL_HANDLING FEATURE_DD_THIRD_STATUS_LINE
        FEATURE_DD_IBS_OBS FEATURE_DD_STATUS FEATURE_FANCY_ECHO FEATURE_FANCY_HEAD
        MD5_SMALL FEATURE_MD5_SHA1_SUM_CHECK FLOAT_DURATION FEATURE_FANCY_SLEEP
        FEATURE_FANCY_TAIL FEATURE_TEE_USE_BLOCK_IO FEATURE_TR_CLASSES
        FEATURE_TR_EQUIV FEATURE_WC_LARGE
    """,
    "net": "NC_SERVER NC_EXTRA NC_110_COMPAT FEATURE_IPV6 FEATURE_PREFER_IPV4_ADDRESS",
    "codec": """
        FEATURE_GZIP_DECOMPRESS FEATURE_GZIP_LEVELS FEATURE_GZIP_LONG_OPTIONS
        FEATURE_GUNZIP_LONG_OPTIONS GZIP_FAST FLOAT_DURATION
    """,
}


def options(directory):
    result = {}
    for line in (directory / ".config").read_text().splitlines():
        match = re.match(r"(?:# )?CONFIG_(\w+)(?:=| is not set)", line)
        if match:
            result[match[1]] = line
    return result


def selection(profile, parent):
    source = options(parent)
    keys = (COMMON + FEATURES[profile]).split()
    chosen = {k: source[k] for k in keys if k in source}
    for name in APPLETS[profile].split():
        key = name.upper()
        if source.get(key) != f"CONFIG_{key}=y":
            sys.exit(f"{parent} lacks {name}")
        chosen[key] = source[key]
    chosen.update(SH_IS_NONE="CONFIG_SH_IS_NONE=y",
                  SH_IS_ASH="# CONFIG_SH_IS_ASH is not set",
                  SH_IS_HUSH="# CONFIG_SH_IS_HUSH is not set")
    return chosen


def applet_paths(profile, build):
    paths = {}
    for line in (build / "busybox.links").read_text().splitlines():
        entry = PurePosixPath(line)
        if entry.name in APPLETS[profile].split():
            if str(entry.parent) not in ("/bin", "/usr/bin"):
                sys.exit(f"unexpected applet path {line}")
            paths[entry.name] = entry.relative_to("/")
    missing = set(APPLETS[profile].split()) - paths.keys()
    if missing:
        sys.exit(f"missing {profile} applets: {sorted(missing)}")
    return paths.values()


def configure(profile, build, parent):
    # Start with allnoconfig, then copy just the selected applets and
    # their option settings from the actual per-board configuration.
    base = options(build)
    base.update(selection(profile, parent))
    (build / ".config").write_text("\n".join(base.values()) + "\n")


def verify(profile, build, parent):
    actual = options(build)
    for key, expected in selection(profile, parent).items():
        if actual.get(key, f"# CONFIG_{key} is not set") != expected:
            sys.exit(f"busybox-{profile}: oldconfig changed {expected}")
    for key in ("FEATURE_SUID", "HUSH", "ASH"):
        if actual.get(key) == f"CONFIG_{key}=y":
            sys.exit(f"busybox-{profile}: unexpected {key}")
    applet_paths(profile, build)


def link(profile, build, target):
    binary = target / "bin" / ("busybox-" + profile)
    if not binary.is_file() or binary.is_symlink() or binary.stat().st_mode & 0o6000:
        sys.exit(f"expected an unprivileged binary at {binary}")
    for relative in applet_paths(profile, build):
        dest = target / relative
        if not dest.is_symlink():
            continue  # Never replace a real command from another package.
        old = os.path.relpath(target / "bin" / PARENT[profile], dest.parent)
        if os.readlink(dest) == old:
            dest.unlink()
            dest.symlink_to(os.path.relpath(binary, dest.parent))


def check(profile, build, target):
    binary = target / "bin" / ("busybox-" + profile)
    magic, version, _, _, _, bss_end, stack = struct.unpack_from(
        ">4s6I", binary.read_bytes())
    if magic != b"bFLT" or version != 4 or stack < 16000 or bss_end + stack > 256 * 1024:
        sys.exit(f"{binary}: invalid bFLT or outside memory budget")
    for relative in applet_paths(profile, build):
        dest = target / relative
        if dest.is_symlink() and os.readlink(dest) == os.path.relpath(
                target / "bin" / PARENT[profile], dest.parent):
            sys.exit(f"{dest} still runs from {PARENT[profile]}")
        if not dest.exists():
            sys.exit(f"missing command {dest}")
    print(f"{binary.name}: {bss_end + stack} bytes including stack")


if __name__ == "__main__":
    action, profile, build, other = sys.argv[1:]
    {"configure": configure, "verify": verify, "link": link, "check": check}[action](
        profile, Path(build), Path(other))
