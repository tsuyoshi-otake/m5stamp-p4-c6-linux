// SPDX-License-Identifier: GPL-2.0-only
#include "net.h"

const char *conf = WPA_DEFAULT;
static const char *pick(const char *boot, const char *tmp, const char *fallback)
{
	return !access(boot, F_OK) ? boot : !access(tmp, F_OK) ? tmp : fallback;
}

const char *select_cfg(void)
{
	return pick(ROOT "/boot/config.txt", ROOT "/tmp/config.txt", ROOT "/etc/board/config.txt");
}

struct field {
	const char *key;
	char *value;
	size_t cap;
	int quoted, seen;
};

/* Parse each file once. A blank first match still takes precedence. No
 * expansion, word splitting or loss of spaces in a credential. */
static int parse(const char *path, struct field *fields, size_t count)
{
	for (size_t i = 0; i < count; i++) fields[i].value[0] = 0;
	FILE *fp = fopen(path, "r");
	if (!fp) return -1;
	int first = 1, rc = 0;
	char buf[1024];
	while (fgets(buf, sizeof(buf), fp)) {
		if (!strchr(buf, '\n') && !feof(fp)) {
			int c;
			while ((c = fgetc(fp)) != EOF && c != '\n') {}
			first = 0;
			continue;
		}
		buf[strcspn(buf, "\r\n")] = 0;
		char *p = buf;
		if (first && !strncmp(p, "\xef\xbb\xbf", 3)) p += 3;
		first = 0;
		p += strspn(p, " \t");
		char *end = p + strcspn(p, " \t=");
		char *val = end + strspn(end, " \t");
		if (*val != '=') continue;
		val++;
		val += strspn(val, " \t");
		*end = 0;
		for (size_t i = 0; i < count; i++) {
			struct field *f = fields + i;
			if (f->seen || strcmp(p, f->key)) continue;
			f->seen = 1;
			if (f->quoted) {
				if (*val == '"') val++;
				char *last = val + strlen(val);
				while (last > val && (last[-1] == ' ' || last[-1] == '\t')) last--;
				if (last > val && last[-1] == '"') last[-1] = 0;
			} else {
				char *q = val;
				for (char *r = val; *r; ++r) if (*r != ' ') *q++ = *r;
				*q = 0;
			}
			if (strlen(val) >= f->cap) rc = -1;
			else strcpy(f->value, val);
			break;
		}
	}
	if (ferror(fp)) rc = -1;
	fclose(fp);
	return rc;
}

int setting(const char *path, const char *key, char *out, size_t cap)
{
	struct field one = {key, out, cap, 0, 0};
	return parse(path, &one, 1);
}

void conf_ssid(char *out, size_t cap)
{
	struct field one = {"ssid", out, cap, 1, 0};
	parse(conf, &one, 1);
}

int wifi_config(const char *path, struct settings *out)
{
#define FIELD(k, member, quoted) { k, out->member, sizeof(out->member), quoted, 0 }
	struct field keys[] = {
		FIELD("wifi_ssid", ssid, 1), FIELD("wifi_psk", psk, 1),
		FIELD("wifi_mode", mode, 0), FIELD("wifi_pmf", pmf, 0),
		FIELD("hostname", hostname, 0)
	};
#undef FIELD
	return parse(path, keys, sizeof(keys)/sizeof(keys[0]));
}

static void generate(const struct settings *v)
{
	size_t len = strlen(v->psk);
	int ap = !strcmp(v->mode, "ap"), pmf = len && !strcmp(v->pmf, "1");
	if (!v->ssid[0]) return;
	if (strlen(v->ssid) > 32 || strpbrk(v->ssid, "\"\\") ||
	    strpbrk(v->psk, "\"\\") || (len && (len < 8 || len > 63)) || (ap && !len)) {
		note("M3-lab: CONFIG ERROR: invalid Wi-Fi settings; using %s", conf);
		return;
	}
	char text[640];
	int n = snprintf(text, sizeof(text),
		"update_config=0\nap_scan=1\nnetwork={\n\tssid=\"%s\"\n"
		"%s\tkey_mgmt=%s\n%s%s%s%s%s}\n", v->ssid,
		ap ? "\tmode=2\n\tfrequency=2437\n" : "\tscan_ssid=1\n",
		pmf ? "WPA-PSK WPA-PSK-SHA256" : len ? "WPA-PSK" : "NONE",
		ap ? "\tproto=RSN\n\tpairwise=CCMP\n\tgroup=CCMP\n" : "",
		pmf ? "\tieee80211w=1\n" : "", len ? "\tpsk=\"" : "", v->psk, len ? "\"\n" : "");
	if (n < 0 || (size_t)n >= sizeof(text) || put_file(RUN "wpa_cfg.conf", text)) {
		note("M3-lab: cannot generate Wi-Fi configuration; using %s", conf);
		return;
	}
	conf = RUN "wpa_cfg.conf";
	note("M3-lab: Wi-Fi config generated from config.txt (mode=%s%s)",
	     ap ? "ap" : "sta", pmf ? " pmf=optional" : "");
}

static int has_key(const char *prefix)
{
	FILE *fp = fopen(conf, "r");
	if (!fp) return 0;
	char buf[512];
	int found = 0;
	while (fgets(buf, sizeof(buf), fp)) {
		if (!strncmp(buf + strspn(buf, " \t"), prefix, strlen(prefix))) {
			found = 1;
			break;
		}
	}
	fclose(fp);
	return found;
}

static struct settings current;
void boot_hostname(void)
{
	if (access(select_cfg(), F_OK)) return;
	if (!current.hostname[0]) read_line(ROOT "/etc/hostname", current.hostname, sizeof(current.hostname));
	set_host(current.hostname);
}

int select_conf(void)
{
	conf = pick(ROOT "/boot/wpa_supplicant.conf", ROOT "/tmp/wpa_supplicant.conf", WPA_DEFAULT);
	if (!wifi_config(select_cfg(), &current)) generate(&current);
	int ap = has_key("mode=2");
	if ((!strcmp(current.mode, "ap") && !ap) || (!strcmp(current.mode, "sta") && ap))
		note("M3-lab: CONFIG ERROR: wifi_mode=%s contradicts %s; starting %s",
		     current.mode, conf, ap ? "SoftAP" : "station");
	return ap;
}

void apply_channel(void)
{
	char ch[32];
	if (setting(select_cfg(), "channel", ch, sizeof(ch)) || !*ch) return;
	if (*ch == '0' || ch[strspn(ch,"0123456789")] || strlen(ch) > 2 || atoi(ch) > 13) {
		note("M3-lab: ignoring invalid channel=%s (expected 1-13)", ch);
		return;
	}
	int freq = 2407 + 5 * atoi(ch), replace = has_key("frequency=");
	FILE *in = fopen(conf, "r");
	if (!in) return;
	const char *tmp = RUN ".wpa_ap.tmp", *dest = RUN "wpa_ap.conf";
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
	FILE *out = fd < 0 ? NULL : fdopen(fd, "w");
	if (!out) { if (fd >= 0) close(fd); fclose(in); unlink(tmp); return; }
	char buf[512];
	while (fgets(buf, sizeof(buf), in)) {
		int indent = (int)strspn(buf," \t");
		char *p = buf + indent;
		if (replace && !strncmp(p, "frequency=", 10)) {
			fprintf(out, "%.*sfrequency=%d\n", indent, buf, freq);
		} else {
			fputs(buf, out);
			if (!replace && !strncmp(p, "mode=2", 6))
				fprintf(out, "%s%.*sfrequency=%d\n", strchr(buf,'\n') ? "" : "\n", indent, buf, freq);
		}
	}
	int err = ferror(in) || ferror(out);
	fclose(in);
	if (fclose(out) || err || rename(tmp, dest)) { unlink(tmp); return; }
	conf = dest;
	note("M3-lab: SoftAP channel %s (%d MHz)", ch, freq);
}
