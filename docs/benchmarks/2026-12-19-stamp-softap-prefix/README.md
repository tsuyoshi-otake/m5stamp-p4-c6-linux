# Stamp-P4 SoftAP prefix checks, 2026-12-19

The new Stamp-P4 template selects `wifi_ap_prefix=27`. Existing settings without the key still select `/24`. This follows the [Tab5 subnet change](https://github.com/tsuyoshi-otake/m5stack-tab5-linux/issues/103). The purpose is to reduce the number of addresses that a joining client might probe. A client may ignore the subnet mask.

## Setup

The Stamp-P4 ran v0.6.10 with the candidate network script in RAM. Only the paths for the test settings, generated WPA profile, DHCP configuration and leases were redirected. The test used the actual candidate subnet selection and DHCP supervisor. A Tab5 on v0.8.13 joined first. A Windows PC then joined, obtained a fresh DHCP lease, opened the SSH service and left three times per run. The PC used a separate USB Wi-Fi adapter. The Stamp-P4 was on channel 6 with automatic transmit power (driver reading 20 dBm). The Tab5 used its 11 dBm setting.

For each run, the Tab5 sent a numbered 56-byte ICMP payload every 100 ms to the Stamp-P4 and exchanged numbered messages over one TCP connection. The PC sent 12 pings to the Stamp-P4 on each join, bound to the leased address. Packet records on both boards were matched by ICMP identifier and sequence and checked against Linux counters. The last manual reachability checks are excluded. An initial run stopped when the Windows prefix query timed out. It is excluded from these totals. The completed runs used the Windows IPv4 address table to read the USB adapter mask.

## Results

| Run | Prefix | Tab5 replies / probes | PC replies / probes | TCP replies / messages | PC ARP requests | Distinct targets | Peak / s |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A | /27 | 1,299 / 1,300 | 36 / 36 | 130 / 130 | 26 | 2 | 3 |
| B | /27 | 1,329 / 1,330 | 36 / 36 | 133 / 133 | 26 | 2 | 4 |
| C | /24, key absent | 1,370 / 1,370 | 36 / 36 | 137 / 137 | 1,741 | 254 | 192 |

Each ARP count covers PC requests seen at the AP with the PC's leased source address. The peak is the maximum count in a rolling second. Both clients and the running DHCP service agreed with the AP mask in every completed run. A controlled stop of the DHCP server before each set of joins exercised supervisor recovery with the existing station connected. The status returned to `AP_ACTIVE` after 13.19, 15.94 and 20.69 seconds respectively. The AP process, the existing client connection and its lease were preserved.

In A, reply 708 was absent at the Tab5. In B, reply 873 was absent. The AP observed both requests and the corresponding replies 1 ms later. The Tab5 saw neither reply and received the next response in each case. The PC sent one ARP request within 500 ms either side of the first loss and none around the second. The second loss occurred near a DHCP exchange. The captures do not identify where either response was dropped between the Linux interfaces. Interface errors, drop counters and allocation failure counters did not increase during the measured intervals.

In this setup the smaller subnet substantially reduced join-time ARP traffic. Two isolated replies still went missing at `/27`. The single `/24` control had no losses. This sample does not establish a difference in packet loss rates.

## Configuration and restoration

The build script's FAT template and the first-boot fallback each contained one `wifi_ap_prefix=27` line. On the Stamp-P4, the new CLI read 27 from the generated image and 24 from a copy of the previous factory template. With the editor pointed at an isolated RAM image, it rejected `25`, `28`, `/27` and `abc` without changing the image. Cancelling the SSH warning also left it intact. Valid edits were checked by remounting the private image. Its save request was isolated from the real flash daemon, so there was no flash acknowledgement.

The edited key was then applied with the candidate network script. The AP, its status, the DHCP server and the PC agreed when switching from the absent key to 27, then to 24. Removing the key kept the AP and DHCP on /24. In a separate station-mode test, the Stamp-P4 retained the /27 lease from the Tab5, the interface index, WPA processes and DHCP client across changes to its own AP setting (24 to 27 to 24). Bidirectional pings passed at each step.

When reconnecting the Tab5 to its original network after the station test, it briefly reported `DHCP_FAILED` before recovering automatically with the original address.

All 45 Linux host tests, the static checks and the credential scan passed. The two boards returned to their previous roles and transmit power settings. The live boot images and configuration files were unchanged. These checks covered the candidate scripts and a generated FAT image in RAM. They did not install a firmware release or test persistence across a firmware update.
