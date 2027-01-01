// SPDX-License-Identifier: GPL-2.0-only
/* Exercises the same parser and WPA file generation as the target.
 * No secrets or generated credentials come from outside the test root. */
#include "net.h"
#include <assert.h>

static void check(const char *text, const char *ssid, const char *psk,
                  const char *mode, const char *pmf, const char *host)
{
	struct settings cfg;
	assert(!put_file(ROOT "/tmp/config.txt", text));
	memset(&cfg, 0xa5, sizeof(cfg));
	assert(!wifi_config(ROOT "/tmp/config.txt", &cfg));
	assert(!strcmp(cfg.ssid, ssid) && !strcmp(cfg.psk, psk));
	assert(!strcmp(cfg.mode, mode) && !strcmp(cfg.pmf, pmf));
	assert(!strcmp(cfg.hostname, host));
}

static void generated(const char *path, const char *want)
{
	char text[1024] = {0};
	struct stat st;
	int fd = open(path, O_RDONLY);
	assert(fd >= 0);
	assert(!fstat(fd, &st) && (st.st_mode & 0777) == 0600);
	assert(read(fd, text, sizeof(text)-1) == st.st_size);
	close(fd);
	assert(strstr(text, want));
}

int main(void)
{
	char ssid[128], value[16];
	check("\xef\xbb\xbf\twifi_ssid = \" room = one \"\t\r\nwifi_mode=a p\r\n"
	      " wifi_psk\t=\t\"12345678\" \r\n wifi_pmf= 1 \r\nhostname= board- 1",
	      " room = one ", "12345678", "ap", "1", "board-1");
	assert(select_conf() == 1);
	assert(!strcmp(conf, RUN "wpa_cfg.conf"));
	generated(conf, "ssid=\" room = one \"");
	generated(conf, "mode=2");
	generated(conf, "ieee80211w=1");
	generated(conf, "psk=\"12345678\"");
	conf_ssid(ssid, sizeof(ssid));
	assert(!strcmp(ssid, " room = one "));

	check("wifi_ssid=\nwifi_ssid=ignored\nwifi_psk=\nwifi_psk=ignored\nwifi_mode=\nap=1\n"
	      "#hostname=b\n\xef\xbb\xbfhostname=c\n", "", "", "", "", "");
	select_conf();
	assert(!strcmp(conf, WPA_DEFAULT));
	check(" wifi_ssid=one  \nwifi_psk=abc=defgh\r\nwifi_mode=s\tta\nwifi_pmf=1\t\nhostname=a b\t c\n",
	      "one  ", "abc=defgh", "s\tta", "1\t", "ab\tc");
	check("xwifi_ssid=ignore\nwifi_ssid=$(false)*[a]\nwifi_psk=a\"bcdefg\nwifi_pmf=0\n",
	      "$(false)*[a]", "a\"bcdefg", "", "0", "");
	select_conf();
	assert(!strcmp(conf, WPA_DEFAULT));

	check("\xef\xbb\xbf  wifi_ssid = \"alpha beta\"  \r\nwifi_ssid=ignored\nwifi_pmf= 1 \r\n"
	      "country= j p\r\n", "alpha beta", "", "", "1", "");
	assert(!setting(select_cfg(), "country", value, sizeof(value)));
	assert(!strcmp(value, "jp"));
	assert(!select_conf());
	generated(conf, "key_mgmt=NONE");

	check("wifi_ssid=sample\nwifi_mode=ap\nwifi_psk=short\n",
	      "sample", "short", "ap", "", "");
	select_conf();
	assert(!strcmp(conf, WPA_DEFAULT));
	/* The generated file must be selected only for usable settings. */
	const char *invalid[] = {
		"wifi_ssid=ap\\name\n",
		"wifi_ssid=012345678901234567890123456789012\n",
		"wifi_ssid=sample\nwifi_mode=ap\n",
		"wifi_ssid=sample\nwifi_psk=00000000000000000000000000000000"
		"00000000000000000000000000000000\n",
	};
	for (size_t j = 0; j < sizeof(invalid) / sizeof(*invalid); j++) {
		assert(!put_file(ROOT "/tmp/config.txt", invalid[j]));
		select_conf();
		assert(!strcmp(conf, WPA_DEFAULT));
	}
	/* A long line cannot inject another key at the next buffer boundary. */
	char longline[1200];
	memset(longline, 'a', 1023);
	strcpy(longline + 1023, "wifi_ssid=ignored\nwifi_ssid=next\n");
	check(longline, "next", "", "", "", "");
	check("wifi_ssid=sample\nwifi_mode=ap\nwifi_psk=abcdefgh\nchannel=13\n",
	      "sample", "abcdefgh", "ap", "", "");
	assert(select_conf());
	apply_channel();
	generated(conf, "frequency=2472");
	assert(!unlink(ROOT "/tmp/config.txt"));
	assert(!put_file(ROOT "/boot/wpa_supplicant.conf",
			 "network={\n  ssid=\"ap\"\n  mode=2\n}\n"));
	assert(!put_file(ROOT "/boot/config.txt", "channel=1\n"));
	assert(select_conf());
	apply_channel();
	assert(strcmp(conf, ROOT "/boot/wpa_supplicant.conf"));
	generated(conf, "frequency=2412");
	char original[128] = {0};
	int fd = open(ROOT "/boot/wpa_supplicant.conf", O_RDONLY);
	assert(fd >= 0 && read(fd, original, sizeof(original) - 1) > 0);
	close(fd);
	assert(!strcmp(original, "network={\n  ssid=\"ap\"\n  mode=2\n}\n"));
	assert(!unlink(ROOT "/boot/config.txt"));
	assert(!unlink(ROOT "/boot/wpa_supplicant.conf"));
	select_conf();
	assert(!strcmp(conf, WPA_DEFAULT));
	/* A mounted sysfs always takes precedence over the fallback ioctl. */
	assert(!wlan_present());
	assert(!put_file(RUN "test-ifindex", "2") && wlan_present());
	assert(!mkdir(ROOT "/sys", 0700) && !mkdir(ROOT "/sys/class", 0700));
	assert(!mkdir(ROOT "/sys/class/net", 0700) && !wlan_present());
	assert(!mkdir(WLAN, 0700) && !put_file(WLAN "ifindex", "2") && wlan_present());
	puts("PASS: C settings parser, AP and STA configuration, private files and channel overrides");
	return 0;
}
