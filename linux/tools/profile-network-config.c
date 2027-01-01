// SPDX-License-Identifier: GPL-2.0-only
/* Guest test image only. Build with the network package's net/ include
 * directory, config.c and io.c. Supply this executable to profile-runtime.sh
 * with PROFILE_NETWORK_CONFIG. Never start S40network or write a live file. */
#include "net.h"

int main(int argc, char **argv)
{
	struct settings cfg;
	if (argc != 2 || wifi_config(argv[1], &cfg))
		return 2;
	return strcmp(cfg.ssid, "example = AP ") || strcmp(cfg.mode, "ap") ||
		strcmp(cfg.pmf, "1") || strcmp(cfg.hostname, "board") ||
		strcmp(cfg.psk, "12345678");
}
