// SPDX-License-Identifier: GPL-2.0-only
/* Before the first login, merge both password fields in a single private
 * shadow file and bind it once. Live updates remain with bootsyncd. */
#include "auth.h"
#include <sys/mount.h>

struct account {
	const char *user, *key, *label;
	int seen;
	char hash[128];
};

static int make_hash(struct account *a, char *value)
{
	a->seen = 1;
	size_t n = strlen(value);
	if (!n || strchr(value, ':')) {
		boot_log("ES_CREDENTIALS: no usable %s= in credentials.txt", a->key);
		return 0;
	}
	if (n < 8 || n > 64) {
		boot_log("ES_CREDENTIALS: %s= must be 8-64 characters; %s", a->key, a->label);
		return 0;
	}
	int pipefd[2];
	if (pipe2(pipefd, O_CLOEXEC)) return -1;
	/* A full password and newline always fit in an empty pipe. */
	int bad = write_all(pipefd[1], value, n) || write_all(pipefd[1], "\n", 1);
	close(pipefd[1]);
	if (!bad)
		bad = capture_input(ARGS(P("/usr/bin/cryptpw"), "-m", "sha512"),
				    pipefd[0], a->hash, sizeof(a->hash));
	close(pipefd[0]);
	a->hash[strcspn(a->hash, "\r\n")] = 0;
	if (bad || strncmp(a->hash, "$6$", 3) || !a->hash[3] || strchr(a->hash, ':')) {
		a->hash[0] = 0;
		return -1;
	}
	return 0;
}

static int read_accounts(FILE *in, struct account *a)
{
	char *line = NULL;
	size_t cap = 0;
	int first = 1;
	ssize_t n;
	while ((n = getline(&line, &cap, in)) >= 0) {
		if (memchr(line, 0, n)) break;
		if (n && line[n-1] == '\n') line[--n] = 0;
		if (n && line[n-1] == '\r') line[--n] = 0;
		char *p = line;
		if (first && !strncmp(p, BOM, 3)) p += 3;
		first = 0;
		for (int i = 0; i < 2; ++i) {
			size_t k = strlen(a[i].key);
			if (!a[i].seen && !strncmp(p, a[i].key, k) && p[k] == '=' &&
			    make_hash(&a[i], p+k+1))
				boot_log("ES_CREDENTIALS FAIL: cryptpw unavailable; %s", a[i].label);
		}
		if (a[0].seen && a[1].seen) break;
	}
	if (line) clear_secret(line, cap);
	free(line);
	if (ferror(in) || ((!a[0].seen || !a[1].seen) && !feof(in))) return -1;
	for (int i = 0; i < 2; ++i)
		if (!a[i].seen)
			boot_log("ES_CREDENTIALS: no usable %s= in credentials.txt", a[i].key);
	return 0;
}

static int merge_shadow(FILE *in, FILE *out, const struct account *a)
{
	int matched[2] = {0};
	char *line = NULL;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, in)) >= 0) {
		if (memchr(line, 0, n)) break;
		int i;
		for (i = 0; i < 2; ++i) {
			size_t len = strlen(a[i].user);
			if (!*a[i].hash || strncmp(line, a[i].user, len) || line[len] != ':') continue;
			const char *tail = strchr(line+len+1, ':');
			if (!tail || matched[i]++) { free(line); return -1; }
			fprintf(out, "%s:%s%s", a[i].user, a[i].hash, tail);
			break;
		}
		if (i == 2) fputs(line, out);
		if (n && line[n-1] != '\n') fputc('\n', out);
	}
	free(line);
	return !feof(in) || ferror(in) || (*a[0].hash && !matched[0]) ||
	       (*a[1].hash && !matched[1]) ? -1 : 0;
}

static int apply_shadow(struct account *a)
{
	const char *shadow = P("/run/shadow"), *tmp = P("/run/shadow.new");
	const char *etc = P("/etc/shadow");
	FILE *in = auth_read(CREDS);
	if (!in) return errno == ENOENT ? 0 : -1;
	int bad = read_accounts(in, a);
	fclose(in);
	if (bad) return -1;
	if (!*a[0].hash && !*a[1].hash) return 0;
	/* Do not overwrite or replace an existing live bind. */
	if (!access(shadow, F_OK) || errno != ENOENT) return -1;
	in = auth_read(etc);
	if (!in) return -1;
	FILE *out = private_file(tmp);
	if (!out) { fclose(in); return -1; }
	bad = merge_shadow(in, out, a);
	fclose(in);
	if (publish(out, tmp, shadow, bad)) return -1;
	if (mount(shadow, etc, NULL, MS_BIND, NULL)) { unlink(shadow); return -1; }
	for (int i = 0; i < 2; ++i)
		if (a[i].hash[0])
			boot_log("ES_CREDENTIALS: %s password applied from credentials.txt", a[i].user);
	return 0;
}

static int keys_write(FILE *in, int fd)
{
	int count = 0, first = 1;
	char *line = NULL;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, in)) >= 0) {
		if (memchr(line, 0, n)) goto fail;
		if (n && line[n-1] == '\n') line[--n] = 0;
		if (n && line[n-1] == '\r') line[--n] = 0;
		char *p = line;
		if (first && !strncmp(p, BOM, 3)) p += 3;
		first = 0;
		char *trim = p + strspn(p, " \t");
		if (!*trim || *trim == '#') continue;
		if (write_all(fd, p, strlen(p)) || write_all(fd, "\n", 1)) goto fail;
		++count;
	}
	free(line);
	return ferror(in) || !feof(in) ? -1 : count;
fail:
	free(line);
	return -1;
}

static void keys_install(int root)
{
	const char *user = root ? "root" : "m5";
	const char *src = root ? P("/boot/root_authorized_keys") : P("/boot/authorized_keys");
	const char *dir = root ? P("/root/.ssh") : P("/home/m5/.ssh");
	const char *flag = root ? P("/run/.es-keys-root") : P("/run/.es-keys-m5");
	const char *file = "authorized_keys", *tmp = ".authorized_keys.new";
	uid_t uid = root ? 0 : 1000;
	FILE *in = auth_read(src);
	if (!in && errno == ENOENT) return;
	int d = -1, count = -1, ok = 0;
	if (mkdir(dir, 0700) && errno != EEXIST) goto done;
	d = open(dir, O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
	if (d < 0 || !in || fchmod(d, 0700) || fchown(d, uid, uid)) goto done;
	int fd = openat(d, tmp, O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW, 0600);
	if (fd < 0) goto done;
	count = keys_write(in, fd);
	int bad = count < 0 || fchown(fd, uid, uid) || fchmod(fd, 0600) || fsync(fd);
	if (close(fd) || bad || renameat(d, tmp, d, file)) {
		unlinkat(d, tmp, 0);
		goto done;
	}
	if (!write_text(flag, "", 0600)) ok = 1;
done:
	if (in) fclose(in);
	if (d >= 0) {
		if (!ok) unlinkat(d, file, 0);
		close(d);
	}
	if (ok)
		boot_log("ES_SSH_KEYS: %d key(s) installed for %s from %s",
			 count, user, strrchr(src, '/')+1);
	else
		boot_log("ES_SSH_KEYS FAIL: could not install keys for %s", user);
}

void apply_accounts(void)
{
	struct account users[2] = {
		{.user = "m5", .key = "password", .label = "m5 password login stays disabled"},
		{.user = "root", .key = "root_password", .label = "root login stays locked"}
	};
	if (apply_shadow(users))
		boot_log("ES_CREDENTIALS FAIL: could not apply account passwords");
	clear_secret(users, sizeof(users));
	keys_install(0);
	keys_install(1);
}
