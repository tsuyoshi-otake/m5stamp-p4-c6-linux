// SPDX-License-Identifier: GPL-2.0-only
/* Tab5 only. Staging is reversible. Once Wi-Fi is stopped keep the
 * reservation and verified image until reboot, even on a driver error. */
#ifdef TAB5
#include "net.h"
#include <dirent.h>
#define PARAM ROOT "/sys/module/esp32_sdio/parameters/"
#define DRIVER ROOT "/sys/bus/platform/drivers/dw_mmc/"
#define IMAGE STOCK "/image.bin"
static char stock_image[512], digest[65];
static int stock_bytes, slot_bytes;
static volatile sig_atomic_t caught;

static int refuse(const char *msg)
{
	fprintf(stderr, "C6 recovery: %s\n", msg);
	return 1;
}

static int size_field(const char *line, const char *key)
{
	if (strncmp(line,key,strlen(key))) return 0;
	const char *n = line + strlen(key);
	if (!*n || *n == '0' || n[strspn(n, "0123456789")] || strlen(n) > 7) return 0;
	int size = atoi(n);
	return size <= 4194304 ? size : 0;
}

static int verify_image(const char *path)
{
	unsigned char header[36];
	struct stat st;
	if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_size != stock_bytes) return 1;
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return 1;
	ssize_t n = read(fd, header, sizeof(header));
	close(fd);
	if (n != sizeof(header) || header[0] != 0xe9 || header[12] != 0x0d ||
	    header[13] || memcmp(header+32, "\x32\x54\xcd\xab", 4)) return 1;
	char sum[128];
	return CAPTURE(sum, sizeof(sum), ROOT "/usr/bin/sha256sum", path) ||
	       strncmp(sum, digest, 64) || sum[64] != ' ';
}

static int stock_bundle(const char *dir)
{
	char file[512], lines[4][100];
	if (snprintf(file,sizeof(file),"%s/restore.conf",dir) >= (int)sizeof(file) ||
	    snprintf(stock_image,sizeof(stock_image),"%s/network_adapter.bin",dir) >= (int)sizeof(stock_image))
		return refuse("bundle path too long");
	FILE *f = fopen(file,"r");
	if (!f) return refuse("missing restore.conf");
	int bad = 0;
	for (int i = 0; i < 4; i++) {
		char *s = lines[i];
		if (!fgets(s,sizeof(lines[i]),f) || strchr(s,'\r') || !strchr(s,'\n')) {
			bad = 1;
			break;
		}
		s[strcspn(s,"\n")] = 0;
	}
	if (fgetc(f) != EOF || ferror(f)) bad = 1;
	fclose(f);
	if (bad || strcmp(lines[0],"format=tab5-c6-stock-v1") ||
	    strncmp(lines[1],"sha256=",7) || strlen(lines[1]+7) != 64 ||
	    strspn(lines[1]+7,"0123456789abcdef") != 64)
		return refuse("invalid manifest; use four LF-terminated lines");
	memcpy(digest, lines[1]+7, 65);
	stock_bytes = size_field(lines[2],"bytes=");
	slot_bytes = size_field(lines[3],"slot_bytes=");
	if (stock_bytes < 288 || stock_bytes > slot_bytes)
		return refuse("invalid length or slot size");
	if (verify_image(stock_image)) return refuse("app header, size or SHA-256 mismatch");
	return 0;
}

static void interrupted(int sig) { caught = sig; }

static int stage_copy(void)
{
	int in = open(stock_image, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (in < 0) return 1;
	int out = open(IMAGE,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
	if (out < 0) { close(in); return 1; }
	char buf[4096];
	int remaining = stock_bytes;
	while (remaining && !caught) {
		size_t want = remaining < (int)sizeof(buf) ? (size_t)remaining : sizeof(buf);
		ssize_t n = read(in,buf,want);
		if (n <= 0 || write(out,buf,n) != n) break;
		remaining -= (int)n;
	}
	close(in);
	return close(out) || remaining || verify_image(IMAGE);
}

static int stock_stage(void)
{
	caught = 0;
	signal(SIGHUP, interrupted);
	signal(SIGINT, interrupted);
	signal(SIGTERM, interrupted);
	if (net_acquire()) return refuse("network busy");
	umask(077);
	int created = !mkdir(STOCK,0700);
	int failed = !created || stage_copy();
	signal(SIGHUP, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	signal(SIGTERM, SIG_IGN);
	if (failed || caught) {
		if (created) { unlink(IMAGE); rmdir(STOCK); }
		net_unlock();
		if (caught) return 130;
		return refuse("could not stage verified app; no OTA started");
	}
	return 0;
}

static int stock_status(char *out, size_t cap)
{
	return read_line(PARAM "stock_ota_result",out,cap);
}

static int stock_cancel(void)
{
	return write_node(PARAM "stock_ota_request","cancel\n");
}

static int stock_poll(int arm_timeout, int total_timeout)
{
	char state[32], done[32], prev[80] = "", expected[32];
	snprintf(expected,sizeof(expected),"%d",stock_bytes);
	for (int elapsed = 0; elapsed <= total_timeout; ++elapsed) {
		if (stock_status(state,sizeof(state))) return refuse("lost OTA status; do NOT reset");
		if (read_line(PARAM "stock_ota_bytes",done,sizeof(done))) strcpy(done,"unknown");
		char progress[80];
		snprintf(progress,sizeof(progress),"%s:%s",state,done);
		if (strcmp(prev,progress)) {
			printf("OTA state=%s bytes=%s/%d\n",state,done,stock_bytes);
			FILE *fp = fopen(STOCK "/progress.log","a");
			if (fp) { fprintf(fp,"%s\n",progress); fclose(fp); }
			strcpy(prev,progress);
		}
		if (!strcmp(state,"3")) {
			if (strcmp(done,expected)) return refuse("unexpected byte count; verification required");
			puts("OTA END acknowledged; stock boot NOT yet verified.");
			puts("Wait for C6 restart, then restore P4 via USB-C and test Wi-Fi.");
			return 0;
		}
		if (!strcmp(state,"1")) {
			if (elapsed >= arm_timeout && !stock_cancel()) return refuse("no boot event; OTA cancelled");
		} else if (!strcmp(state,"2")) {
			/* Never cancel a write already in progress. */
		} else if (*state == '-') return refuse("OTA failed; inspect dmesg");
		else return refuse("unknown OTA state; inspect before any reset");
		if (elapsed < total_timeout) wait_seconds(1);
	}
	return refuse("OTA still unconfirmed; do NOT reset while state=2");
}

static int local_console(void)
{
	char device[96];
	if (!isatty(0) || !isatty(1) || getenv("SSH_CONNECTION") || getenv("SSH_TTY") || getenv("SSH_CLIENT"))
		return 0;
	ssize_t n = readlink(ROOT "/proc/self/fd/0",device,sizeof(device)-1);
	if (n <= 0) return 0;
	device[n] = 0;
	if (!strcmp(device,"/dev/console")) return 1;
	if (strncmp(device,"/dev/tty",8)) return 0;
	const char *p = device+8;
	if (!strncmp(p,"GS",2)) p+=2;
	return *p && !p[strspn(p,"0123456789")];
}

static int unique_host(void)
{
	DIR *dir = opendir(DRIVER);
	if (!dir) return 0;
	int n = 0;
	struct dirent *d;
	while ((d = readdir(dir))) {
		size_t len = strlen(d->d_name);
		if (len > 4 && !strcmp(d->d_name+len-4,".mmc")) n++;
	}
	closedir(dir);
	return n == 1 && !access(DRIVER "50083000.mmc",F_OK) &&
	       !access(DRIVER "bind",W_OK) && !access(DRIVER "unbind",W_OK);
}

int stock_recovery(const char *action, const char *dir)
{
	char model[128], status[32], answer[32];
	if (getuid() || !local_console()) return refuse("use root on the local panel or USB-C console");
	if (read_line(ROOT "/sys/firmware/devicetree/base/model",model,sizeof(model)) ||
	    !strstr(model,"Tab5")) return refuse("Tab5 only");
	if (access(PARAM "stock_ota_request",W_OK) || stock_status(status,sizeof(status)) ||
	    strcmp(status,"0") || c6_link_ok() || access(ROOT "/sys/class/net/wlan0",F_OK))
		return refuse("compatible NG SDIO link / idle OTA driver required");
	if (stock_bundle(dir)) return 1;
	printf("Bundle verified: %d bytes, SHA-256 %s\nOperator-attested minimum OTA slot: %d bytes\n",
	       stock_bytes,digest,slot_bytes);
	puts("This is NOT proof of stock firmware provenance or board compatibility.");
	if (!strcmp(action,"c6-stock-check")) return 0;
	if (!unique_host()) return refuse("no unique C6 MMC host");
	puts("EXPERIMENTAL: confirm the official C6 SDIO app and original OTA layout.");
	puts("Keep the P4 stock backup and USB-UART emergency recovery available.");
	puts("Stable USB power required. Wi-Fi/BLE (including BLE keyboard) will stop.");
	puts("After OTA END, restore P4 from PC over USB-C and verify stock Wi-Fi.");
	printf("Type RESTORE on the local keyboard to proceed: ");
	fflush(stdout);
	if (!fgets(answer,sizeof(answer),stdin) || strcmp(answer,"RESTORE\n")) return refuse("cancelled");
	int rc = stock_stage();
	if (rc) return rc;
	puts("Quiescing Wi-Fi and BLE...");
	if (!access(ROOT "/etc/init.d/S95blekbd",X_OK)) CMD(ROOT "/etc/init.d/S95blekbd","stop");
	stop_udhcpd();
	stop_wpa();
	process("udhcpc",SIGTERM);
	if (set_iface("wlan0",NULL,NULL,0)) return refuse("cannot stop wlan0; reboot Linux");
	wait_seconds(6);
	if (process("wpa_supplicant",0) || process("udhcpd",0) || process("udhcpc",0) || process("ble-kbd",0))
		return refuse("radio service still running; no OTA started; reboot Linux");
	puts("Rebinding C6 SDIO for one-shot OTA...");
	if (!net_owns() || write_node(DRIVER "unbind","50083000.mmc\n")) return refuse("unbind failed");
	stock_owner = 1;
	if (reset_pulse()) return refuse("reset failed; no OTA started");
	wait_seconds(3);
	if (write_node(PARAM "stock_ota_request",IMAGE "\n")) return refuse("driver did not arm OTA");
	if (write_node(DRIVER "bind","50083000.mmc\n")) {
		stock_cancel();
		return refuse("bind failed; inspect OTA status before any reset");
	}
	return stock_poll(60,900);
}
#endif
