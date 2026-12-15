# Stamp-P4 network recovery checks

Measured on one Stamp-P4 on 2026-12-15 JST. Each row pools 360 validated pipeline rounds including the first in every set. P95 uses nearest rank. Timings use /proc/uptime with 10 ms resolution.

| Workload | Median / P95 / max (ms) |
| --- | --- |
| v0.6.7 baseline | 210 / 220 / 230 |
| v0.6.8 baseline | 200 / 210 / 220 |
| v0.6.8 peer transfers | 310 / 370 / 500 |

- [Rounds](rounds.csv) and [sets](sets.csv) use `before0..2` for v0.6.7, `after0..2` for v0.6.8 and `release0..2` for the peer runs on v0.6.8. Run [profile-pipeline.sh](../../../linux/tools/profile-pipeline.sh) with [check-pipeline.sh](../../../linux/tools/check-pipeline.sh) and `120 load io`. One CPU was busy with 1,408 KiB under /tmp and 288 KiB under /run. The baseline used Tab5 on its usual network and Stamp-P4 without an active test client.
- The peer runs used Tab5 in station mode, Stamp-P4 as the access point and 5 MHz SDIO. Each association carried 10 MiB of zeros over TCP in each direction with full receive digest checks. We started a 120-round pipeline loop on each board during the streams. In the last set Tab5 requested a background Wi-Fi power reapply before rounds 1, 7, 13, 19 and 25.
- [Transfer counters](transfer.csv) count both directions once per pair. The window includes test overhead. Retransmissions are system-wide. [Link checks](link.csv) cover ten ping replies and four SSH identification banners per direction after each set. The SSH checks do not include authentication.
- Sector counts are system-wide in 512-byte units. Read times come from the block device. The setup and peer traffic vary between sets. These checks cannot establish that [the earlier transfer interruption](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/102) or [long-tail latency](https://github.com/tsuyoshi-otake/m5stack-tab5-linux/issues/88) is resolved.
