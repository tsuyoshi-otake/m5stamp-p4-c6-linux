// SPDX-License-Identifier: GPL-2.0-only
/* Validate values before locking the drive. Edit the private FAT copy only. */
#include "write.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

static int letter(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int digit(char c)
{
	return c >= '0' && c <= '9';
}

static int decimal(const char *v, unsigned lo, unsigned hi)
{
	if (!*v || (v[0] == '0' && v[1])) return 0;
	unsigned n = 0;
	while (*v) {
		if (!digit(*v)) return 0;
		n = 10 * n + *v++ - '0';
		if (n > hi) return 0;
	}
	return n >= lo;
}

static const char *period(const char *v)
{
	unsigned n = 0;
	const char *p = v;
	while (digit(*p) && p - v < 9) n = n * 10 + *p++ - '0';
	if (p == v || digit(*p)) return "lp_period looks like 1s or 500ms";
	unsigned limit;
	if (same(p,"ms")) limit = 3600000;
	else if (!*p || same(p,"s")) limit = 3600;
	else if (same(p,"m")) limit = 60;
	else if (same(p,"h")) limit = 1;
	else return "lp_period unit is ms, s, m or h";
	return n > limit ? "lp_period is at most 1h" : NULL;
}

static int keys(const char *k)
{
	return same(k,"authorized_keys") || same(k,"root_authorized_keys");
}

static int member(const char *v, const char *options)
{
	size_t len = strlen(v);
	while (*options) {
		size_t n = strcspn(options, " ");
		if (n == len && !strncmp(v, options, n)) return 1;
		options += n;
		if (*options) ++options;
	}
	return 0;
}

static const char *invalid(const char *k, const char *v)
{
	static const struct { const char *name, *values, *error; } choices[] = {
		{"wifi_ap_prefix", "24 27", "wifi_ap_prefix is 24 or 27"},
		{"wifi_mode", "ap sta", "wifi_mode is ap or sta"},
		{"wifi_pmf", "0 1", "wifi_pmf is 0 or 1"},
		{"debug", "0 1", "debug is 0 or 1"},
		{"watchdog", "0 1", "watchdog is 0 or 1"},
		{"ext5v_en", "0 1", "ext5v_en is 0 or 1"},
		{"ext_ant_en", "0 1", "ext_ant_en is 0 or 1"},
		{"sdio_mhz", "1 2 5 10 20 40", "sdio_mhz is 1, 2, 5, 10, 20 or 40"},
		{"deepsleep", "yes no", "deepsleep is yes or no"},
		{"ssh_password_auth", "yes no", "ssh_password_auth is yes or no"},
		{"auto_reboot", "yes no", "auto_reboot is yes or no"},
		{"autorun_restart", "yes no", "autorun_restart is yes or no"},
		{"camera", "on off", "camera is on or off"},
		{"charger", "auto on off", "charger is auto, on or off"},
		{"lp_core", "always sleep off", "lp_core is always, sleep or off"},
		{"text_color", "white green amber orange cyan blue pink red lcd",
		 "text_color is one of: white green amber orange cyan blue pink red lcd"}
	};
	size_t n = strlen(v);
	int password = same(k,"password") || same(k,"root_password");
	if (strpbrk(v, "\n\r"))
		return password ? "password must not contain : or a line break" : "line break in value";
	for (unsigned i = 0; i < sizeof(choices)/sizeof(*choices); ++i)
		if (same(k, choices[i].name))
			return member(v, choices[i].values) ? NULL : choices[i].error;
	if (password || same(k,"wifi_ssid") || same(k,"wifi_psk")) {
		if (strchr(" \t", v[0]) || strchr(" \t", v[n-1]))
			return "value must not start or end with a blank";
		if (password) {
			if (n < 8 || n > 64) return "password is 8-64 characters";
			return strchr(v, ':') ? "password must not contain : or a line break" : NULL;
		}
		if (same(k,"wifi_ssid")) {
			if (n > 32) return "SSID is at most 32 bytes";
			return strpbrk(v, "\"\\") ? "wifi_ssid must not contain \" or \\" : NULL;
		}
		if (n < 8 || n > 63) return "passphrase is 8-63 characters";
		return strpbrk(v, "\"\\") ? "wifi_psk must not contain \" or \\" : NULL;
	}
	if (same(k,"channel")) return decimal(v,1,13) ? NULL : "channel is 1-13";
	if (same(k,"brightness")) return decimal(v,5,100) ? NULL : "brightness is 5-100 (percent)";
	if (same(k,"country"))
		return n == 2 && letter(v[0]) && letter(v[1]) ? NULL :
		       "country is a two-letter code (e.g. JP)";
	if (same(k,"wifi_txpower"))
		return same(v,"auto") || decimal(v,8,20) ? NULL : "wifi_txpower is 8-20 (dBm) or auto";
	if (same(k,"lp_period")) return period(v);
	if (keys(k)) {
		const char *body = strchr(v,' ');
		return ((!strncmp(v,"ssh-rsa ",8) || !strncmp(v,"ssh-dss ",8) ||
			 !strncmp(v,"ssh-ed25519 ",12) || !strncmp(v,"ecdsa-",6) ||
			 !strncmp(v,"sk-",3)) && body && body[strspn(body," \t")]) ? NULL :
		       "not an SSH public key line (ssh-ed25519 AAAA...)";
	}
	int hostname = same(k,"hostname"), ntp = same(k,"ntp_server");
	const char *reason;
	if (hostname) {
		if (n > 32) return "hostname is at most 32 characters";
		reason = "hostname is letters, digits and dashes (no edge dashes)";
		if (*v == '-' || v[n-1] == '-') return reason;
	} else if (ntp) reason = "ntp_server is a host name or IP, or none";
	else if (same(k,"autorun")) reason = "autorun is off or a file name";
	else if (same(k,"lp_program")) reason = "lp_program is a file name on the drive";
	else return "unknown key";
	for (; *v; ++v)
		if (!letter(*v) && !digit(*v) && !strchr(hostname ? "-" : ntp ? "._:-" : "._-", *v))
			return reason;
	return NULL;
}

/* Read one complete line. Do not expose secret answers in argv or diagnostics. */
static const char *answer(const char *key, int prompt)
{
	static char input[8194];
	struct termios old;
	int hide = prompt && cfg_secret(key);
	if (hide) {
		if (tcgetattr(0, &old)) return NULL;
		struct termios t = old;
		t.c_lflag &= ~(ECHO | ECHONL);
		if (tcsetattr(0, TCSANOW, &t)) return NULL;
	}
	if (prompt) { printf("new %s: ", key); fflush(stdout); }
	size_t n = 0;
	int ch = EOF;
	while (!cancelled && (ch = getchar()) != EOF && ch != '\n') {
		if (!ch || n >= sizeof(input)-1) { ch = EOF; break; }
		input[n++] = ch;
	}
	if (hide) {
		int rc;
		do rc = tcsetattr(0, TCSANOW, &old); while (rc && errno == EINTR);
		if (rc) return NULL;
		putchar('\n');
	}
	if (cancelled || ch != '\n') return NULL;
	if (n && input[n-1] == '\r') --n;
	input[n] = 0;
	return input;
}

int write_check(struct change *c, int argc, char **argv)
{
	if (argc < 3 || argc > 4) return 64;
	c->touch = !strncmp(argv[1],"touch-",6);
	c->menu = c->touch || !strncmp(argv[1],"menu-",5);
	c->put = same(argv[1],"menu-put") || same(argv[1],"touch-put");
	if (c->put) {
		if (argc != 4 || !same(argv[3],"ble-bonds.dat") ||
		    !same(argv[2],cfg_env("M5CFG_BLE_BONDS","/tmp/ble-bonds.dat"))) return 64;
		c->key = argv[3];
		c->value = argv[2];
		return 0;
	}
	if (!same(argv[1],"set") && !same(argv[1],"menu-set") && !same(argv[1],"touch-set")) return 64;
	const char *k = c->key = argv[2];
	if (!cfg_known(k)) {
		const char *why = cfg_explain(k);
		if (why) fprintf(stderr, "m5-config: %s\n", why);
		else fprintf(stderr, "m5-config: unknown key '%s' (see: m5-config list)\n", k);
		return 64;
	}
	if (!cfg_present(k)) {
		fprintf(stderr, "m5-config: %s is not present on this board\n", k);
		return 1;
	}
	if (argc == 3 && !isatty(0)) return 64;
	c->value = argc == 3 || same(argv[3],"-") ? answer(k, argc == 3) : argv[3];
	if (!c->value) {
		fputs("m5-config: no value on stdin\n", stderr);
		return 64;
	}
	if (!*c->value) {
		if (!same(k,"password") && !same(k,"root_password")) return 0;
		fprintf(stderr, "m5-config: %s cannot be removed; set a new value\n", k);
		return 1;
	}
	const char *why = invalid(k, c->value);
	if (why) {
		fprintf(stderr, "m5-config: rejected: %s\n", why);
		return 1;
	}
	if (same(k,"ssh_password_auth") && same(c->value,"no")) {
		char file[CFG_PATH];
		struct stat st;
		if (cfg_path(file, cfg_env("M5CFG_HOME_M5","/home/m5"), ".ssh/authorized_keys") ||
		    stat(file,&st) || !S_ISREG(st.st_mode) || !st.st_size) {
			fputs("m5-config: rejected: no authorized_keys installed for m5; key-only login would have no keys\n",stderr);
			return 1;
		}
	}
	return 0;
}

static int end_output(FILE *file)
{
	int bad = ferror(file) || fflush(file) || fsync(fileno(file));
	return fclose(file) || bad ? -1 : 0;
}

/* First definition is effective. Collapse any duplicates on set and remove
 * them all on deletion. Preserve unrelated bytes, indentation, BOM and CRLF. */
static int rewrite(FILE *in, FILE *out, const struct change *c)
{
	char *line = NULL;
	size_t cap = 0, keylen = strlen(c->key);
	int first = 1, seen = 0, changed = 0, need_nl = 0;
	ssize_t len;
	while (!cancelled && (len = getline(&line,&cap,in)) >= 0) {
		if (memchr(line, 0, len)) { free(line); return -1; }
		char *p = line;
		if (first && !strncmp(p,"\xef\xbb\xbf",3)) p += 3;
		first = 0;
		p += strspn(p," \t");
		char *eq = !strncmp(p,c->key,keylen) ? p+keylen : p;
		eq += strspn(eq," \t");
		if (eq == p || *eq != '=') {
			if (out) fwrite(line,1,len,out);
			need_nl = line[len-1] != '\n';
			continue;
		}
		if (seen++ || !*c->value) { changed = 1; continue; }
		char *v = eq+1;
		v += strspn(v," \t");
		size_t n = strlen(v);
		while (n && strchr(" \t\r\n",v[n-1])) --n;
		if (n != strlen(c->value) || strncmp(v,c->value,n)) changed = 1;
		if (out) {
			fwrite(line,1,p-line,out);
			fprintf(out,"%s=%s%s\n",c->key,c->value,
				len >= 2 && line[len-2] == '\r' ? "\r" : "");
		}
	}
	free(line);
	if (cancelled || !feof(in) || ferror(in)) return -1;
	if (!seen && *c->value) {
		changed = 1;
		if (out) fprintf(out,"%s%s=%s\n",need_nl ? "\n" : "",c->key,c->value);
	}
	return changed;
}

int write_edit(const struct change *c, const char *dir)
{
	char path[CFG_PATH];
	if (cfg_path(path,dir,c->put ? c->key : cfg_file(c->key))) return -1;
	if (c->put) return write_copy(c->value,path) ? -1 : 1;
	if (keys(c->key)) {
		if (!*c->value) return !unlink(path) ? 1 : errno == ENOENT ? 0 : -1;
		FILE *out = fopen(path,"a+");
		if (!out) return -1;
		int separate = !fseek(out,-1,SEEK_END) && fgetc(out) != '\n';
		if (ferror(out) || fseek(out,0,SEEK_END)) { fclose(out); return -1; }
		if (separate) fputc('\n',out);
		fprintf(out,"%s\n",c->value);
		return end_output(out) ? -1 : 1;
	}
	FILE *in = fopen(path,"r");
	if (!in) return -1;
	/* Check for an effective change before allocating any new FAT clusters. */
	int result = rewrite(in,NULL,c);
	if (result > 0) {
		if (fseek(in,0,SEEK_SET)) result = -1;
		else {
			/* Only the private copy is writable. No backup file on the
			 * live image and no accidental overwrite of a user's .new. */
			char temp[CFG_PATH];
			if (cfg_path(temp,dir,".m5cfg.tmp")) result = -1;
			else {
				int fd = open(temp,O_WRONLY|O_CREAT|O_EXCL,0600);
				FILE *out = fd < 0 ? NULL : fdopen(fd,"w");
				if (!out) {
					if (fd >= 0) close(fd);
					result = -1;
				} else {
					result = rewrite(in,out,c);
					if (end_output(out) || result != 1 || rename(temp,path))
						result = -1;
				}
			}
		}
	}
	if (fclose(in)) return -1;
	return result;
}
