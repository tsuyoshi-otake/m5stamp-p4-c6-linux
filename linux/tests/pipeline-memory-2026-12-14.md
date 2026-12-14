# Pipeline stalls under memory pressure

[Tab5 issue 81](https://github.com/tsuyoshi-otake/m5stack-tab5-linux/issues/81) tracks the serial transfer stalls observed during the settings tests.

## What stalled

On a running Tab5 v0.8.3 after heavy use of the RAM disk, two external BusyBox applets could spend tens of seconds starting. The original command was `xxd -r -p input.hex | gunzip > out`. A sequential decode to a temporary file followed by `gunzip -c` worked. The failure occurred before launching m5-config.

With about 328 KiB of MemAvailable, one six-second timeout coincided with 2,808,331 direct page scans and 16,512 allocation stalls in /proc/vmstat. These counters count repeated work on the same pages. The NOMMU pool still had a contiguous 4,071,424-byte extent and reported zero allocation failures, fallbacks or user denials. Interrupting the command produced `binfmt_flat` errno -4 (EINTR) during the executable read. The interruption explains this message.

Concurrent executable reads from SquashFS were contending for kernel memory. The default 128 KiB read-ahead and 1,024 KiB kernel free-memory watermark left little room on Tab5. With read-ahead unchanged, lowering the watermark to 768 KiB let six consecutive attempts finish. Restoring 1,024 KiB brought the stall back on the first attempt. With the original watermark and read-ahead disabled, 24 two-stage transfers finished but a four-stage run triggered an OOM kill. Direct reclaim still occurs with the combined fix.

## Boot settings and hardware checks

S05tmpfs uses the existing Tab5 overlay marker. Tab5 sets vm.min_free_kbytes to 768 and disables block read-ahead only for the SquashFS root on mtdblock0 (31:0). This leaves the SD card and RAM disk settings alone. Stamp-P4 retained its original 1,024 KiB watermark and 128 KiB root read-ahead. It had about 4,300 KiB of MemAvailable and passed the same 48 checks before the change with no direct scans. The test did not force it into an artificial OOM condition.

We ran the new boot function in RAM on Tab5 v0.8.3 and Stamp-P4 v0.6.2, verified both settings, and repeated the following commands over serial. Both used the same gzip input made from m5-config-text.sh.

| Check | Tab5 passes | Stamp-P4 passes |
| --- | ---: | ---: |
| `xxd -r -p in \| gunzip > out`, verify MD5 | 24/24 | 24/24 |
| `cat in \| xxd -r -p \| gunzip \| md5sum`, verify MD5 | 12/12 | 12/12 |
| `cat in \| wc -c`, verify 4,903 bytes | 12/12 | 12/12 |

The slowest two-stage restore including the digest took 2.97 s on Tab5 and 0.094 s on Stamp-P4. Over all 48 checks the direct scan counter grew by 9,922 on Tab5 and zero on Stamp-P4. Neither OOM kill counter increased. The wireless interfaces were up before and after the checks. Sustained Wi-Fi traffic, all possible low-memory workloads and a cold boot into the new images remain untested.

## Regression checks

Run `sh linux/tests/test-pipeline-memory.sh` from the repository root on Linux for the board selection, mount and missing-interface cases. For the on-device smoke test, copy [check-pipeline.sh](../tools/check-pipeline.sh) to /tmp and run `sh /tmp/check-pipeline.sh 3`. This creates its own gzip input and checks both the output bytes and the four-stage digest. All three rounds passed on each board. When diagnosing a stall, record pgscan_direct, allocstall_normal and oom_kill in /proc/vmstat and the counters in /sys/kernel/board/nommu_pool before and after the test.
