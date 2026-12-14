# External command startup on Stamp-P4

Measured on 2026-12-14 for [issue #98](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/98) with Stamp-P4 v0.6.3 running on the device. The [development build](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/actions/runs/49239000762) came from [ae5a520](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/commit/ae5a520f0b0d64e59e9118efb78eb7f19c8272d4). We ran its candidate programs in RAM. The firmware, saved settings, CPU count and network mode stayed unchanged.

## Why command startup matters

On NOMMU an external BusyBox applet loads a private copy of the bFLT executable. Even with empty input, `cat /dev/null` took 21 ms and `cat /dev/null | cat` took 40.5 ms per iteration on the installed system. The shell's in-process `mkdir -p /tmp` path took about 0.2 ms. The earlier [memory pressure test](pipeline-memory-2026-12-14.md) covers a separate source of delays in page reclaim.

The [compact package](../buildroot-external/package/busybox-compact/compact.py) builds 20 common file and stream commands from the main BusyBox settings and three compression and comparison commands from the tools settings. The shell can still use builtins and in-process applets. Each new executable has mode 0755. The two original multicall programs remain available.

| Executable | File bytes | bFLT BSS end plus stack, bytes |
| --- | ---: | ---: |
| `busybox` | 448,564 | 482,368 |
| `busybox-tools` | 435,748 | 470,560 |
| `busybox-io` | 137,600 | 171,808 |
| `busybox-codec` | 105,656 | 138,896 |

The bFLT header figures exclude arguments, environment and allocation rounding. Starting a single external `sleep` increased the NOMMU pool by a median of 472 KiB with the original and 172 KiB with the candidate over three trials each. The trade-off is 156 KiB more space in the SquashFS image compared with v0.6.3. All 23 intended links changed and the other symlinks retained their targets.

The binaries came from the following verified development artifacts. The complete image has not been booted in this test.

| Artifact | SHA-256 |
| --- | --- |
| Development ZIP | `ecbb99e567019f04d28e61d47cfc8a2c97a7a3852c296e2802b22c390b49ee52` |
| `rootfs.squashfs` | `de5122b97d30afa457470b0ef82c1837b65d5ba677ab97b4d66879004cc9869d` |

## Paired tests on the device

We copied the installed BusyBox programs and the two candidates to the same private directory on the /tmp RAM disk. Two sets of links selected the program for each command. Each pipeline ran in the installed shell with one link directory prepended to PATH. We verified the copies, executed [all 23 commands](../tools/check-compact-applets.sh) and ran three rounds of [check-pipeline.sh](../tools/check-pipeline.sh) with each set before timing. To repeat the functional tests on an installed build, copy the two scripts to /tmp and run

```sh
sh /tmp/check-compact-applets.sh
sh /tmp/check-pipeline.sh 3
```

For RAM testing, pass the absolute path of the applet link directory as the first argument to check-compact-applets.sh. The script uses temporary files and checks normal output, comparison failures, a producer stopped by a closed pipe, a 96 KiB compression round trip and invalid compressed input.

With no extra CPU load, we timed four batches per variant, reversing the order between batches. The table reports the median of the four per-call means.

| Test | Calls per batch | Original | Compact |
| --- | ---: | ---: | ---: |
| External `cat /dev/null` | 40 | 21.1 ms | 10 ms |
| Two external `cat` stages with empty input | 20 | 41 ms | 18.8 ms |
| MD5 of `/bin/busybox-tools` | 15 | 49.3 ms | 38 ms |
| One complete pipeline check | 5 | 334 ms | 186 ms |

The load test kept one CPU busy with `yes > /dev/null`. The applet files and temporary data increased `/tmp` usage by 1,407 KiB. A separate 288 KiB file occupied `/run`. Each timed invocation of `sh check-pipeline.sh 1` included fixture creation, two- and four-stage pipelines, byte and digest checks and cleanup. We read `/proc/uptime` on the board around the invocation with 10 ms resolution. Each cycle ran four blocks of ten invocations. The original ran first and last, with the two candidate blocks in between. Six cycles gave 120 measurements per variant.

| Under load | Passed | Median | 95th percentile | Maximum |
| --- | ---: | ---: | ---: | ---: |
| Original | 120/120 | 360 ms | 360 ms | 360 ms |
| Compact | 120/120 | 200 ms | 210 ms | 210 ms |

Across both variants, `/proc/vmstat` recorded 0 direct page scans and 0 direct allocation stalls. OOM kills, pool allocation failures and user denials did not increase. Wi-Fi was up before and after each block.

In a separate check without the background CPU load, we started the compact pipeline script once per batch. The NOMMU pool showed 4,255,744 bytes in use after warmup and after each of three consecutive batches of 40 rounds. The load test issued each call separately from the serial shell. Its pool readings also include the live shell and other processes.

## Settings and boot scripts

`m5-config list` now scans each settings file once and discards the results at the end of the invocation. The first matching value wins, even when blank. The list tracks only whether each secret has a value. The original and candidate settings scripts ran from RAM under the same CPU load with about 1,696 KiB of extra files. We used two cycles in the same order as above with three calls per block. Every call produced the same output as the installed script on the device's current configuration. The check compared the output after stopping the timer. Tests with synthetic data also covered missing passwords, duplicate keys, whitespace, BOM, CRLF, shell metacharacters and an unterminated last line.

| Operation | Statistic | v0.6.3 | Development |
| --- | --- | ---: | ---: |
| `m5-config list` under load | Median of 12 | 920 ms | 155 ms |
| `m5-config list` under load | Maximum of 12 | 930 ms | 160 ms |
| S05tmpfs, three LP settings | Mean of 5 | 400 ms | 182 ms |
| S40network, three Wi-Fi settings | Mean of 5 | 296 ms | 186 ms |
| S05tmpfs, parse build timestamp | Mean of 12 | 126 ms | 26 ms |

The boot measurements ran isolated shell snippets with the same input and checked the result. The LP and Wi-Fi samples used a short synthetic file and the timestamp test read `/etc/build-info`. These results cover parsing only. They exclude hardware initialization and network association.

The SDIO module load test for [issue #99](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/issues/99) replaced `insmod` with a stub and ran the load block from both S40network overlays in the board shell. For simulated statuses 0, 1, 17 and 127, the original returned 0 in every case. The revised code returned the supplied status and logged the same number on failure. We left the active driver loaded.

## Limits

Each comparison used one Stamp-P4 in SoftAP mode. Ambient Wi-Fi traffic differed between boards. During the loaded comparison, the whole system averaged 99.1% CPU utilization and wlan0 received 0 packets per second. Use the within-board comparisons when evaluating these changes. The RAM tests isolate command startup and avoid differences in SquashFS cache state. Cold flash reads, end-to-end boot time and sustained network throughput still need separate measurements.
