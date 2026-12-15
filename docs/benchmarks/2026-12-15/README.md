# Stamp-P4 timing and transfer data

These are paired measurements on one physical board per model, taken on 2026-12-15 JST. The [hardware record](../../../linux/tests/v0.6.6-hardware-validation-2026-12-15.md) identifies the tested images. The old runs used v0.6.5. The new runs used v0.6.6. The suffix B marks an independent repetition with a fresh association. Each transfer test used a Tab5 station and a Stamp-P4 access point. Saved settings stayed unchanged.

## How to read the data

- [Round times](rounds.csv) are in milliseconds with 10 ms clock resolution. Network and controller counts are differences between snapshots taken around successive rounds. They include some bookkeeping outside the timed call. Empty fields mark runs without per-round observation.
- [Run summaries](summary.csv) give median, nearest-rank P95, maximum and number over 350 ms. The rx, irq, tx and drop columns are per second. The CPU column is the aggregate non-idle percentage. Memory event columns are differences over the entire run including setup.
- [Phase records](phases.csv) give elapsed milliseconds from the first sample. The VM event and process-pool counters are cumulative. Subtract the start row from ready to isolate setup. MemAvailable, Cached and Slab are KiB. The pool fields used and largest_free are bytes.
- [Transfer records](transfers.csv) cover the whole test window. Rates include starting both ends and checking completion. A stress run waits for both boards to finish the pipeline loop, so its rate includes any time after the transfer ended. Bidirectional rates sum both directions. TCP retransmissions are system-wide counter deltas.
- [Link checks](link.csv) cover ten pings and four SSH identification lines before and after each reassociation. Times include serial launch overhead. No credentials or peer addresses are in these files.

The regular tests used each board's usual connection. Quiet tests used the temporary two-board link without a bulk transfer. The plain tests skip the extra per-round reads. The fresh test followed installation, reboot and the compact-command checks. Use the case name to join the tables. Each measurement block ran sequentially, so ambient traffic and cache contents can differ.

The access point remained up for all measurements. Reconnection means the Tab5 station left the access point, joined it again and obtained a lease. Idle SoftAP results are sensitive to whether a station has joined.

## Repeat the pipeline test

Place [the profile script](../../../linux/tools/profile-pipeline.sh) and [the content check](../../../linux/tools/check-pipeline.sh) in a private directory under /tmp. Run from the serial console on a board with enough free space in /tmp and /run.

```sh
sh profile-pipeline.sh ./check-pipeline.sh 120 load
```

The script places 1,408 KiB on ext2 and 288 KiB in /run, syncs, then occupies one CPU with yes. Each round creates a gzip fixture, checks two-stage and four-stage pipelines, verifies the bytes and digest and removes the files. A failure stops the run. P95 is sorted value 114 of 120. The first phase samples include the time spent reading the preceding counters.

To reproduce the per-round columns, add this function to the profile script and call it after `sample ready` and immediately after printing each round, before taking the first-round sample.

```sh
observe() {
    while read irq m n rest; do
        case "$rest" in *dw-mci*) break ;; esac
    done </proc/interrupts
    while read key rxb rxp rxe drop a1 a2 a3 a4 txb txp rest; do
        case "$key" in wlan0:) break ;; esac
    done </proc/net/dev
    echo "detail $m $n $rxp $txp $rxb $txb $drop"
}
```

The controller at 50083000.mmc backs wlan0. It appeared as mmc1 on Tab5 and mmc0 on Stamp-P4. Add both CPU columns of IRQ 22 (dw-mci). The total includes command completions, data and SDIO signals. The tests did not separately time MMC workqueue execution or measure the C6 interrupt line.

## Transfer setup

In the two-board network, both hosts reported a 5 MHz SDIO setting. The ap direction sends from Stamp-P4 and sta sends from Tab5. For each direction, start a separate single-connection nc listener and pipe its output into md5sum. Keep the listener's standard input open with an idle FIFO. Use a time limit on both ends. The sender streams zeros from dd with 1 KiB blocks. Verify the receiver digest against the exact byte count. For simultaneous transfers use distinct ports.

Bulk tests use 2 MiB in each selected direction without a CPU worker. Stress tests start the streams first, then run the pipeline load on both boards. Each one-way stress test transfers 5 MiB. Bidirectional stress tests use 3 MiB per direction. The fraction of rounds overlapping a finite transfer can change the median. The [long transfers](continuous.csv) give a second comparison with more data on the installed build.

Both boards have a reversible `/sys/module/esp32_sdio/parameters/es_trim_cmd52` control. In automatic mode (Y), outside bulk duplex transfers the driver reads three packet-length bytes and two credit bytes. Only a pure bit-23 interrupt acknowledgment omits the other three zero writes. Writing N selects the previous register sequence until changed or rebooted. The original status reads, mixed acknowledgment masks, payload transfers and C6 firmware are unchanged.

## One-way follow-up

The [one-way checks](one-way.csv) used 2 MiB in each direction separately on a single association. Full selects the original register sequence. Auto selects the default on both hosts. Both settings produced clean digest comparisons. The receiver and sender completion markers were both awaited. We excluded a preliminary measurement that tried to read a sender completion marker before it was written, then repeated its test block.

| Selection | Total IRQs | KiB/s | TCP retransmissions |
| --- | ---: | ---: | ---: |
| full | 146123 | 271.9 | 7 |
| auto | 122393 | 276.9 | 0 |

## Sustained network traffic

The [round data](continuous-rounds.csv) include all 120 iterations per case. Both boards ran the updated images with the smaller command images and the final memory settings. An active round had at least one received or transmitted packet in its observation interval. Link throughput counts both directions. The transfer window includes TCP startup and the final digest check.

In a preliminary build, enabling short reads on the access point alone exposed a disconnect and an incomplete 10 MiB transfer in separate attempts. The cause of those two failures could not be isolated. On the release build, each direction records its most recent successful transfer of at least 512 bytes. For 250 ms after both directions qualify, the driver uses all four counter bytes and the original acknowledgment sequence. It assembles bytes without allocating a new buffer for each read. The next register access checks for expiry. This needs no periodic wakeup.

The read-only `es_duplex_reads` counter measures use of the full sequence in automatic mode. See also [shorter transfers](duplex.csv). The counters cover this host only.

Each continuous test transfers 10 MiB in each direction. The trim label means the automatic setting on both hosts, full means the previous register sequence on both, activeap means automatic only on Stamp-P4 and activetab means automatic only on Tab5. The order was trim, full, activeap, activetab and then the reverse. The separate receive test sends 16 MiB from Stamp-P4 to Tab5. The final digit identifies the repetition.

| Setting | Active rounds | Median (ms) | P95 (ms) | Max (ms) | KiB/s | TCP retransmissions | Full counter reads |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| full-continuous0 | 120 | 280.0 | 340 | 400 | 237.8 | 6 | 0 |
| trim-continuous0 | 119 | 300.0 | 390 | 460 | 238.1 | 16 | 13397 |
| activeap-continuous0 | 120 | 290.0 | 340 | 390 | 240.9 | 4 | 13230 |
| activetab-continuous0 | 120 | 280.0 | 330 | 390 | 238.1 | 7 | 0 |
| full-continuous1 | 120 | 280.0 | 340 | 370 | 240.8 | 10 | 0 |
| trim-continuous1 | 120 | 280.0 | 340 | 390 | 238.2 | 3 | 13068 |
| activeap-continuous1 | 120 | 290.0 | 350 | 360 | 240.9 | 2 | 13285 |
| activetab-continuous1 | 120 | 290.0 | 350 | 400 | 241.0 | 7 | 0 |
| trim-receive0 | 120 | 260.0 | 300 | 330 | 224.5 | 5 | 0 |
| full-receive0 | 119 | 260.0 | 310 | 340 | 218.1 | 8 | 0 |
| trim-receive1 | 120 | 260.0 | 300 | 330 | 227.6 | 0 | 0 |
| full-receive1 | 119 | 260.0 | 300 | 330 | 218.5 | 1 | 0 |

TCP retransmissions and the interface drop counter measure different events. The data do not identify the cause of each retransmission. Packet arrival rates on Wi-Fi varied between runs.
