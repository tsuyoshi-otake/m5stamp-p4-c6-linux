// SPDX-License-Identifier: GPL-2.0-only
/* Shared read-only snapshot for get, list and the native menu. */
#include "read.h"
#include "console.h"

enum source { CONFIG, CREDENTIALS, PUBLIC_KEY };
struct key { const char *name; unsigned char source, secret; };
#define FIELD(k) { #k, CONFIG, 0 }
static const struct key keys[] = {
	FIELD(hostname), FIELD(wifi_mode), FIELD(wifi_ssid), {"wifi_psk", CONFIG, 1},
	FIELD(wifi_pmf), FIELD(wifi_ap_prefix), FIELD(channel), FIELD(country),
	FIELD(wifi_txpower), FIELD(ntp_server), FIELD(debug), FIELD(sdio_mhz),
	FIELD(ssh_password_auth), FIELD(watchdog), FIELD(deepsleep), FIELD(auto_reboot),
	FIELD(autorun), FIELD(autorun_restart), FIELD(lp_core), FIELD(lp_program),
	FIELD(lp_period), FIELD(ext5v_en), FIELD(ext_ant_en), FIELD(charger),
	FIELD(brightness), FIELD(text_color), FIELD(camera),
	{"password", CREDENTIALS, 1}, {"root_password", CREDENTIALS, 1},
	{"authorized_keys", PUBLIC_KEY, 0}, {"root_authorized_keys", PUBLIC_KEY, 0}
};
#define COUNT (sizeof(keys) / sizeof(keys[0]))
_Static_assert(COUNT <= 32, "update wanted mask");
#define BIT(i) (1u << (i))
/* All shifts have an in-range index. Only opt into Zbs on a compatible HP core. */
static int selected(unsigned mask, unsigned index)
{
#if defined(CFG_ZBS) && CFG_ZBS && defined(__riscv) && __riscv_xlen == 32
	unsigned result;
	__asm__(".option push\n\t.option arch, +zbs\n\tbext %0,%1,%2\n\t.option pop"
		: "=r"(result) : "r"(mask), "r"(index));
	return result;
#else
	return (mask >> index) & 1;
#endif
}

int cfg_index(const char *key)
{
	for (unsigned i = 0; i < COUNT; i++)
		if (*key == *keys[i].name && !strcmp(key, keys[i].name)) return i;
	return -1;
}

const char *cfg_name(unsigned i) { return i < COUNT ? keys[i].name : NULL; }
int cfg_known(const char *key) { return cfg_index(key) >= 0; }

int cfg_secret(const char *key)
{
	int i = cfg_index(key);
	return i >= 0 && keys[i].secret;
}

const char *cfg_file(const char *key)
{
	int i = cfg_index(key);
	if (i < 0) return NULL;
	if (keys[i].source == PUBLIC_KEY) return keys[i].name;
	return keys[i].source == CREDENTIALS ? "credentials.txt" : "config.txt";
}

const char *cfg_explain(const char *key)
{
	if (!strcmp(key, "device_id")) return "device_id is written at first boot; it is not edited";
	if (!strcmp(key, "ssid") || !strcmp(key, "psk"))
		return "credentials.txt ssid=/psk= are the generated values for reference; "
		       "the live Wi-Fi settings are wifi_ssid/wifi_psk in config.txt or wpa_supplicant.conf";
	if (!strcmp(key, "maxcpus")) return "maxcpus has no effect; the CPU count is built into the image";
	return NULL;
}

const char *cfg_env(const char *name, const char *fallback)
{
#ifdef CFG_RAW
	size_t n = strlen(name);
	for (char **p = cfg_environment; *p; ++p)
		if (!strncmp(*p, name, n) && (*p)[n] == '=' && (*p)[n+1])
			return *p + n + 1;
	return fallback;
#else
	const char *s = getenv(name);
	return s && *s ? s : fallback;
#endif
}

int cfg_is_ssh(void)
{
	return cfg_env("SSH_CONNECTION", NULL) || cfg_env("SSH_TTY", NULL) ||
	       cfg_env("SSH_CLIENT", NULL);
}

int cfg_recovery_console(void)
{
	char path[96];
	if (cfg_is_ssh()) return 0;
#ifdef CFG_RAW
	struct termios term;
	if (ioctl(0, TCGETS, &term) || ioctl(1, TCGETS, &term)) return 0;
	long n = raw_call(__NR_readlinkat, AT_FDCWD, "/proc/self/fd/0", path, sizeof(path));
#else
	if (!isatty(0) || !isatty(1)) return 0;
	ssize_t n = readlink("/proc/self/fd/0", path, sizeof(path));
#endif
	if (n <= 0 || (size_t)n >= sizeof(path)) return 0;
	path[n] = 0;
	return cfg_console_device(path);
}

int cfg_path(char *out, const char *dir, const char *name)
{
	size_t len = strlen(dir), n = strlen(name);
	if (len + n + 2 > CFG_PATH) return -1;
	memcpy(out, dir, len);
	out[len] = '/';
	memcpy(out + len + 1, name, n + 1);
	return 0;
}

int cfg_keypath(char *out, const char *key)
{
	const char *dir = !strcmp(key, "authorized_keys") ?
		cfg_env("M5CFG_HOME_M5", "/home/m5") : cfg_env("M5CFG_HOME_ROOT", "/root");
	return cfg_path(out, dir, ".ssh/authorized_keys");
}

int cfg_access(const char *path, int mode)
{
	return cfg_syscall(R_ACCESS, AT_FDCWD, path, mode) == 0;
}

static int filetype(const char *name)
{
#ifdef CFG_RAW
	struct statx s;
	return raw_call(__NR_statx, AT_FDCWD, name, 0, STATX_TYPE, &s) ? 0 : s.stx_mode;
#else
	struct stat s;
	return stat(name, &s) ? 0 : (int)s.st_mode;
#endif
}

static int backlight(void)
{
	const char *base = cfg_env("M5CFG_BLDIR", "/sys/class/backlight");
	int fd = open(base, O_RDONLY | O_CLOEXEC | O_DIRECTORY, 0);
	if (fd < 0) return 0;
	int found = 0;
	char dir[CFG_PATH], path[CFG_PATH], block[1024];
	while (!found) {
		int n = cfg_syscall(R_DIRENTS, fd, block, sizeof(block));
		if (n <= 0) break;
		for (int i = 0; i <= n - 20;) {
			unsigned short size;
			memcpy(&size, block + i + 16, 2);
			if (size < 20 || size > n - i) break;
			const char *name = block + i + 19;
			if (*name != '.' && !cfg_path(dir, base, name) &&
			    !cfg_path(path, dir, "brightness") && S_ISREG(filetype(path))) {
				found = 1;
				break;
			}
			i += size;
		}
	}
	close(fd);
	return found;
}

int cfg_present(const char *key)
{
	if (!strcmp(key, "charger") || !strcmp(key, "ext5v_en") || !strcmp(key, "ext_ant_en"))
		return cfg_access(cfg_env("M5CFG_RAILS", "/usr/sbin/tab5-rails"), 1);
	if (!strcmp(key, "camera"))
		return S_ISDIR(filetype(cfg_env("M5CFG_CAM_DRV", "/sys/bus/platform/drivers/esp32p4-csi-cam")));
	if (!strncmp(key, "lp_", 3)) {
		char p[CFG_PATH];
		return !cfg_path(p, cfg_env("M5CFG_SYS_BOARD", "/sys/kernel/board"), "lp_core")
		       && S_ISDIR(filetype(p));
	}
	if (!strcmp(key, "brightness")) return backlight();
	if (!strcmp(key, "text_color"))
		return cfg_access(cfg_env("M5CFG_TEXTCOLOR_LIB", "/usr/lib/board/textcolor.sh"), 4);
	return cfg_known(key);
}

static const char *etc_board(void) { return cfg_env("M5CFG_ETC_BOARD", "/etc/board"); }

static int effective(const char *name)
{
	const char *dirs[] = {cfg_env("M5CFG_TMP", "/tmp"), cfg_env("M5CFG_BOOT_MNT", "/boot"), etc_board()};
	char path[CFG_PATH];
	for (unsigned i = 0; i < 3; ++i)
		if (!cfg_path(path, dirs[i], name) && S_ISREG(filetype(path)))
			return open(path, O_RDONLY | O_CLOEXEC, 0);
	return -1;
}

/* 16 KiB stack in the freestanding CLI. Keep the selected values separate
 * from line scratch space. A secret is reduced to a presence flag here. */
static char storage[12288], line[4097], power[128];
static const char *values[COUNT], *ssid, *mode;
static unsigned used;
static int invalid;

static const char *keep(const char *s)
{
	size_t n = strlen(s) + 1;
	if (n > sizeof(storage) - used) {
		invalid = 1;
		return "";
	}
	char *p = storage + used;
	memcpy(p, s, n);
	used += n;
	return p;
}

static char *skip(char *s)
{
	while (*s == ' ' || *s == '\t') s++;
	return s;
}

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n && (s[n-1] == ' ' || s[n-1] == '\t')) --n;
	s[n] = 0;
}

static unsigned parse_line(unsigned pending, int wpa, int first, size_t len, int overflow)
{
	if (len && line[len-1] == '\r' && !wpa) --len;
	line[len] = 0;
	char *key = line;
	if ((first || wpa) && !strncmp(key, "\xef\xbb\xbf", 3)) key += 3;
	key = skip(key);
	if (!*key || *key == '#') return pending;
	char *s = strchr(key, '=');
	if (!s) return pending;
	*s++ = 0;
	trim(key);
	if (wpa) {
		if (!strcmp(key, "mode") && *s == '2' && (!s[1] || s[1] == ' ')) mode = "ap";
		if (!ssid && !strcmp(key, "ssid")) {
			if (overflow) invalid = 1;
			s = skip(s);
			if (*s == '"') ++s;
			char *end = strchr(s, '"');
			if (end) *end = 0;
			else if (*s && s[strlen(s)-1] == '\r') s[strlen(s)-1] = 0;
			ssid = keep(s);
		}
		return pending;
	}
	int i = cfg_index(key);
	if (i < 0 || !selected(pending, i)) return pending;
	if (overflow) invalid = 1;
	s = skip(s);
	trim(s);
	values[i] = keys[i].secret ? (*s ? "set" : "") : keep(s);
	return pending & ~BIT(i);
}

static void scan(const char *name, unsigned pending, int wpa)
{
	if (!pending) return;
	int fd = effective(name);
	if (fd < 0) return;
	char block[1024];
	size_t len = 0;
	int first = 1, overflow = 0;
	while (pending && !invalid) {
		int n = read(fd, block, sizeof(block));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) {
			if (n < 0) invalid = 1;
			else if (len) parse_line(pending, wpa, first, len, overflow);
			break;
		}
		for (int i = 0; i < n; ++i) {
			char ch = block[i];
			if (ch == '\n') {
				pending = parse_line(pending, wpa, first, len, overflow);
				if (!pending || invalid) break;
				first = overflow = 0;
				len = 0;
			} else if (!ch || len == sizeof(line)-1) overflow = 1;
			else line[len++] = ch;
		}
	}
	close(fd);
	memset(line, 0, sizeof(line));
}

int cfg_select(unsigned wanted)
{
	unsigned by_file[2] = {0};
	used = invalid = 0;
	memset(values, 0, sizeof(values));
	ssid = NULL;
	mode = "sta";
	power[0] = 0;
	for (unsigned i = 0; i < COUNT; i++)
		if (selected(wanted, i) && keys[i].source != PUBLIC_KEY)
			by_file[keys[i].source] |= BIT(i);
	scan("config.txt", by_file[CONFIG], 0);
	scan("credentials.txt", by_file[CREDENTIALS], 0);
	/* Resolve defaults before emitting any batch output, even on overflow. */
	if ((selected(wanted, cfg_index("wifi_ssid")) && !*cfg_get("wifi_ssid", "")) ||
	    (selected(wanted, cfg_index("wifi_mode")) && !*cfg_get("wifi_mode", "")))
		scan("wpa_supplicant.conf", 1, 1);
	return invalid ? -1 : 0;
}

void cfg_refresh(void) { (void)cfg_select(~0u); }

const char *cfg_get(const char *key, const char *fallback)
{
	int i = cfg_index(key);
	return i >= 0 && values[i] ? values[i] : fallback;
}

static const char *txpower(void)
{
	if (*power) return skip(power);
	char path[CFG_PATH];
	if (!cfg_path(path, etc_board(), "wifi-txpower")) {
		int fd = open(path, O_RDONLY | O_CLOEXEC, 0);
		if (fd >= 0) {
			int n = read(fd, power, sizeof(power) - 20);
			if (n > 0) {
				power[n] = 0;
				char *end = strchr(power, '\n');
				if (end) *end = 0;
				trim(power);
			}
			close(fd);
		}
	}
	if (!*power) strcpy(power, "auto");
	strcat(power, " (board default)");
	return skip(power);
}

const char *cfg_display(const char *key)
{
	const char *s = cfg_get(key, "");
	if (cfg_secret(key)) return *s ? "set" : "not set";
	if (*s) return s;
	if (!strcmp(key, "wifi_ap_prefix")) return "24";
	if (!strcmp(key, "wifi_txpower")) return txpower();
	if (!strcmp(key, "wifi_mode") || !strcmp(key, "wifi_ssid")) {
		if (!strcmp(key, "wifi_mode")) return mode;
		if (ssid && *ssid) return ssid;
	}
	return "(unset)";
}
