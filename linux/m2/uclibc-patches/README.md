# uClibc-ng fixes for network images

Buildroot global patches for uClibc-ng **1.0.57** (the version Buildroot
2025.02.15 builds), staged into `BR2_GLOBAL_PATCH_DIR/uclibc/` for every
network profile (`m2`, `m3` and `m3-lab`), like the BusyBox series in
`../busybox-patches/`. uClibc-ng is the C library of the Buildroot
toolchain, so a change here rebuilds the toolchain and everything on it.

| Patch | Fixes |
| --- | --- |
| `0001-time64-rusage-wait4-getrusage.patch` | `wait4()`, `wait3()` and `getrusage()` returned every `struct rusage` field shifted on riscv32; BusyBox `time` printed `user 2429042615h 10m 56s` (GitHub issue #51). |

## 0001: struct rusage with a 64-bit time_t

riscv32 is a time64-only ABI: uClibc-ng builds it with
`__UCLIBC_USE_TIME64__`, where `struct timeval` holds a 64-bit `tv_sec` and
`tv_usec`. The kernel has no `wait4`, `waitid` or `getrusage` with 64-bit
times; it writes its `struct rusage` with 32-bit timevals, 16 bytes shorter.
1.0.57 converted only on the `wait4` syscall path, which riscv32 does not
have (and there it filled `ru_stime.tv_usec` from the seconds word). The
`waitid()` emulation of `wait4()` and `getrusage()` handed the kernel the
caller's struct as it was.

On the Tab5 `time` printed `user 2429042615h 10m 56s` for a command that
ran 0.43 s. That is exactly `2036 << 32` seconds: the kernel's
`{ tv_sec = 0, tv_usec = 2036 }` read as one 64-bit `tv_sec`.

The patch is the uClibc-ng 1.0.60 `wait4.c` and `getrusage.c`, plus
`#include <string.h>` in `wait4.c` for its `memcpy`. The kernel gets a
pointer four 32-bit words before `ru_maxrss`, so its long fields land where
uClibc-ng keeps them, and `ru_utime` and `ru_stime` are rebuilt from those
four words. The `wait4` path also falls back to `waitid()` on `ENOSYS`
(from 1.0.59).

`linux/tests/test-uclibc-rusage-time64.sh` runs the two helpers from the
patch on the host against the riscv32 layouts: the old hand-over gives the
board's `2429042615h 10m 56s`, the patched one the right times and long
fields.
