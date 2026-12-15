# Stamp-P4 pipeline startup under load

Measured on 2026-12-15 JST. One Tab5 as a station and one Stamp-P4 as a SoftAP. See the [other board](https://github.com/tsuyoshi-otake/m5stack-tab5-linux/tree/v0.8.8/docs/benchmarks/2026-12-15-issue-88), [hardware log](../../../linux/tests/v0.6.7-hardware-validation-2026-12-15.md) and [Tab5 issue 88](https://github.com/tsuyoshi-otake/m5stack-tab5-linux/issues/88).

## What changed

The 1,590 ms Tab5 round on the earlier release overlapped an automatic Wi-Fi power request. NOMMU pool use rose by 2,375,680 bytes. The old run did not record flash counters, so its exact split between the two costs is unknown.

The delay also reproduced after power configuration had finished. In a 1,990 ms Tab5 trace, 1,350 ms elapsed before the first marker in the child shell. The root device read 6,578 sectors during that interval. A single pass over the compressed data blocks of that BusyBox binary takes about 656 sectors. In the slowest long transfer the first check read 7,098 sectors and the next 119 read none. The command count stayed the same. The trace measures system-wide reads, so it cannot attribute every sector to one process.

With direct SquashFS decompression a missing adjacent page can force another read and decode of the same large block on a subsequent page read. Both images now use 32 KiB LZ4 blocks and keep the last decoded file block. This also reduces the buffer space required by the single decompressor and fragment cache. The estimated block storage falls from 5 × 128 KiB to 6 × 32 KiB, saving 448 KiB before overhead. The Stamp-P4 root image grew from 4,516 to 4,744 KiB. Available RAM after hardware / software reset was 6220 / 6324 KiB before and 6828 / 6912 KiB after. These are snapshots.

Wi-Fi reconnects now use a small nl80211 helper for a configured cap. It sets the limit and checks the driver response. The startup script checks interface identity and link state again before acknowledging success. The readback reflects driver state. We did not measure radio output. The network lock, queued updates and retry handling remain in place. Stamp-P4 normally uses automatic power. We also exercised the new helper with its current 20 dBm setting, checked the driver response and restored automatic operation. The [Tab5 data](https://github.com/tsuyoshi-otake/m5stack-tab5-linux/tree/v0.8.8/docs/benchmarks/2026-12-15-issue-88) include the standalone power measurements.

## Matched comparisons

| Workload | Version | Rounds | Median (ms) | P95 (ms) | Max (ms) | First rounds (ms) |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| Usual network | v0.6.6 | 360 | 200 | 210 | 220 | 200, 200, 190 |
| Usual network | v0.6.7 | 360 | 190 | 200 | 220 | 200, 200, 200 |
| 10 MiB each way | v0.6.6 | 360 | 270 | 330 | 390 | 320, 310, 250 |
| 10 MiB each way | v0.6.7 | 360 | 300 | 360 | 470 | 360, 330, 310 |
| 2.5 MiB each way, traced | v0.6.6 | 120 | 300 | 380 | 440 | 360, 310, 320, 300, 320, 380, 390, 320, 330, 350 |
| 2.5 MiB each way, traced | v0.6.7 | 120 | 300 | 400 | 520 | 400, 360, 430, 410, 380, 400, 420, 380, 400, 350 |

Stamp-P4 had no root flash reads in the first rounds of the three long or ten traced transfers on either image. It did not reproduce the Tab5 first-round stall. During long transfers its median and P95 each rose by 30 ms. With no client, its median and P95 each fell by 10 ms. The shared change cannot be counted as a general speedup on this board.

The Tab5 station on its usual network counted 37 RX drops with 14,034 packets before and 38 with 12,827 packets after. Background traffic varied. The 19 completed peer-to-peer transfer tests on the new images had zero additional interface drops on both boards.

P95 is the nearest rank over all rounds in a row. No warm-up round was dropped. The trace rows include instrumented commands and should only be compared with each other. Individual sets of 12 have a nearest-rank P95 equal to their maximum. Within a series the cache may persist from one set to the next. A first round is the first command after preparing a fresh load. Previous commands since boot can leave data cached.

## CPU time under continuous traffic

The three 10 MiB sets on the previous release had a median of 1,882 dw-mci interrupts/s and 3,402 context switches/s during profiling. The three additional 10 MiB sets on the new release had 2,095 interrupts/s and 3,733 context switches/s. Both CPUs were almost fully busy. Across the pair the median transfer window fell from 87 to 85 seconds. More network work coincided with the remaining latency. These observations alone cannot establish the cause. A comparison at a controlled packet rate would separate traffic intensity from changes to the firmware.

## Additional stress and one interrupted transfer

- Three more 120-round sets with fresh associations and 10 MiB in each direction had median / P95 / maximum of 290 / 350 / 400 ms. First rounds took 290, 310, 290 ms. These sets use the original transfer observer schedule.
- For each of three 30-round sets we transferred 4 MiB each way and requested the configured Tab5 power limit in the background with `/etc/init.d/S40network apply wifi_txpower` before rounds 1, 7, 13, 19 and 25. The requested lead times were 0, 140 and 250 ms by set. Actual overlap depends on scheduling. This board recorded 285 / 360 / 370 ms for median / P95 / maximum and 270, 280, 370 ms for the three first rounds.
- All 15 requests logged driver confirmation. On Tab5 the simultaneous first request took the pipeline to 1,030 ms. Two earlier attempts on the old image failed to launch commands during forced contention, once at work directory creation and once during hashing and cleanup. These failures do not give a reliable failure rate.
- One additional 10 MiB trial on the new images ended with two incomplete TCP streams. Both boards finished all 120 pipeline checks, which are preserved in [interrupted.csv](interrupted.csv) outside the completed-transfer distributions. On reassociation DHCP did not complete. Restarting Stamp-P4 restored service. The subsequent six full-size transfers passed. The cause is still open in [Stamp-P4 issue 102](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/102).

## How to reproduce

1. Copy [check-pipeline.sh](../../../linux/tools/check-pipeline.sh) and [profile-pipeline.sh](../../../linux/tools/profile-pipeline.sh) to a private working directory on each board. Use the same scripts on both versions. Run from the serial console, for example `sh profile-pipeline.sh ./check-pipeline.sh 120 load io`. The optional `io` argument adds sector and read-time deltas without starting a separate program inside the timed command.
2. The harness creates 1,408 KiB under /tmp and 288 KiB under /run, syncs and runs one busy worker on a two-core system. The timed command includes starting the shell, creating input, two pipelines, content and digest comparisons, and cleanup. Timestamps come from /proc/uptime at 10 ms resolution. Use the usual access point for Tab5 and leave Stamp-P4 without a client for three baseline sets.
3. For transfers, associate Tab5 with Stamp-P4 at the normal 5 MHz SDIO setting. Start one TCP receiver on each device. Send the specified amount of zero data from each peer with dd and nc, checking the full receive digest with md5sum. Start the pipeline loops on both boards while the streams run. Allow 150 seconds to send and 155 seconds to receive. Reassociate for each 10 MiB set. Keep the association for the ten 2.5 MiB sets after confirming the power request finished.
4. For the ten short sets use 12 rounds and instrument only rounds 1 and 2. The lab harness added shell builtins to read uptime and fields 3 and 4 of /sys/class/block/mtdblock0/stat before shell launch, on child entry, after each step and on return. Markers went to stderr. Input always came from the original script. The first two rounds include the cost of these probes. Per-round interface counters and the last PID from /proc/loadavg were sampled outside the timed command. The stock profiler provides the basic time and flash measurements.

## Files

- [summary.csv](summary.csv) and [rounds.csv](rounds.csv) contain per-set statistics and individual timings. `original` and `fixed` refer to v0.6.6 and v0.6.7. `repeat` and `fixed-overlap` are extra tests of v0.6.7. Empty cells mean the counter was not sampled. The reapply flag marks an explicit Tab5 request.
- [stages.csv](stages.csv) records the first two traced rounds of each set, including the time from launch to the first child marker (`enter`). Sector units are 512 bytes. Read-time counters are device accounting and can differ from elapsed time.
- [first.csv](first.csv) records memory and reclaim counters from load preparation to completion of the first command. On the old Tab5 one traced set recorded 48 pages scanned directly across the full test interval. No direct scans or normal-zone allocation stalls were added in the completed new-image profiles.
- [activity.csv](activity.csv) gives CPU usage and counter rates for the profiling window, including load setup and cleanup. The dw-mci count includes SDIO transfer completions. It is not a radio packet count.
- [transfer.csv](transfer.csv) counts both payloads once per pair. Each completed transfer matched both digests. TCP retransmits are system counters. The first three successful `fixed-dual` windows include extra end-of-run observation, about 4–5 seconds. Compare `original-dual` with `repeat-dual` for similar sampling. Window rates include harness overhead.
- [link.csv](link.csv) records pings, SSH protocol banners and log checks after transfer groups. SSH timings include client startup. These checks do not test authentication.
