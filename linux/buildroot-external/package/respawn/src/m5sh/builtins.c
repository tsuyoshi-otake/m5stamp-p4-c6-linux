// SPDX-License-Identifier: GPL-2.0-only
#include "os.h"

const char *const builtins[] = {"cd","pwd","echo","export","exit","cat","ls",NULL};
enum op { CD, PWD, OP_ECHO, EXPORT, EXIT, CAT, LS };

int sh_mode(const char *path)
{
#ifdef M5_RV32
	struct statx s;
	return raw_call(__NR_statx, AT_FDCWD, path, 0, STATX_TYPE | STATX_MODE, &s)
	       ? 0 : s.stx_mode;
#else
	struct stat s;
	return stat(path, &s) ? 0 : (int)s.st_mode;
#endif
}

int sh_each(const char *dir, int (*visit)(const char *, void *), void *data)
{
	struct entry {
		unsigned long long ino, off;
		unsigned short size;
		unsigned char type;
		char name[];
	};
	int fd = open(dir, O_DIRECTORY | O_RDONLY | O_CLOEXEC, 0);
	if (fd < 0) return -1;
	_Alignas(8) char block[1024];
	int rc = 0;
	for (;;) {
		int n = syscall(SYS_getdents64, fd, block, sizeof(block));
		if (n <= 0) { rc = n; break; }
		for (int i = 0; i < n;) {
			struct entry *e = (void *)(block + i);
			if (e->size < sizeof(*e) || e->size > n - i) { rc = -1; goto done; }
			if (visit(e->name, data)) goto done;
			i += e->size;
		}
	}
done:
	close(fd);
	return rc;
}

static int copy(int in, int out)
{
	char b[1024];
	for (;;) {
		ssize_t n = read(in, b, sizeof(b));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return n < 0;
		if (write_bytes(out, b, n)) return 1;
	}
}

struct names {
	unsigned short index[160];
	unsigned count, used;
	char buf[3072];
};

static int add_name(const char *name, void *data)
{
	struct names *v = data;
	if (*name == '.') return 0;
	unsigned n = strlen(name) + 1;
	if (v->count == sizeof(v->index)/sizeof(v->index[0]) ||
	    v->used + n > sizeof(v->buf)) {
		v->used = sizeof(v->buf) + 1;
		return 1;
	}
	unsigned k = v->count++;
	while (k && strcmp(v->buf + v->index[k-1], name) > 0) {
		v->index[k] = v->index[k-1];
		k--;
	}
	v->index[k] = v->used;
	memcpy(v->buf + v->used, name, n);
	v->used += n;
	return 0;
}

/* Inspect before output or redirection so large or unusual directories
 * can still use the original ls without repeating any side effects. */
static int list(struct command *c)
{
	struct names v;
	v.count = v.used = 0;
	if (c->argc > 2 || c->in || c->out || (c->argc == 2 && c->argv[1][0] == '-'))
		return -1;
	if (sh_each(c->argc == 2 ? c->argv[1] : ".", add_name, &v) || v.used > sizeof(v.buf))
		return -1;
	char block[512];
	size_t used = 0;
	for (unsigned i = 0; i < v.count; ++i) {
		const char *s = v.buf + v.index[i];
		size_t n = strlen(s);
		if (used + n + 1 > sizeof(block)) {
			if (write_bytes(1, block, used)) return 1;
			used = 0;
		}
		if (n >= sizeof(block)) {
			if (write_bytes(1, s, n) || write_bytes(1, "\n", 1)) return 1;
			continue;
		}
		memcpy(block + used, s, n);
		used += n;
		block[used++] = '\n';
	}
	return write_bytes(1, block, used) != 0;
}

static int assign(char *arg)
{
	char *eq = strchr(arg, '=');
	if (!eq || eq == arg) return 1;
	for (char *s = arg; s < eq; s++) {
		char c = *s;
		if (c != '_' && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z')
		    && !(s != arg && c >= '0' && c <= '9')) return 1;
	}
	*eq = 0;
	return set_value(arg, eq+1) != 0;
}

static int builtin(int op, struct command *c, int out, int last, int *leave)
{
	char **a = c->argv;
	char b[LINE_MAX_SH + 1];
	switch (op) {
	case CD: {
		const char *to = a[1] ? a[1] : sh_getenv("HOME");
		if (c->argc > 2 || !to) return 1;
		int old = open(".", O_DIRECTORY | O_RDONLY | O_CLOEXEC, 0);
		if (old < 0) return 1;
		int rc = chdir(to) != 0;
		if (!rc && (!getcwd(b, sizeof(b)) || set_value("PWD", b))) {
			int restored = fchdir(old);
			(void)restored; /* Best effort. cd already failed. */
			rc = 1;
		}
		close(old);
		return rc;
	}
	case PWD:
		if (!getcwd(b, sizeof(b))) return 1;
		size_t n = strlen(b);
		b[n] = '\n';
		return write_bytes(out, b, n+1) != 0;
	case OP_ECHO: {
		int first = a[1] && !strcmp(a[1], "-n") ? 2 : 1;
		/* Consume the parsed words only after deciding to run locally.
		 * Reuse their NUL terminators for separators and the newline. */
		for (int i = first; i < c->argc; ++i) {
			size_t len = strlen(a[i]);
			if (a[i+1]) a[i][len++] = ' ';
			else if (first == 1) a[i][len++] = '\n';
			if (write_bytes(out, a[i], len)) return 1;
		}
		return c->argc == 1 && write_bytes(out, "\n", 1);
	}
	case EXPORT:
		if (!a[1]) {
			for (int i = 0; environment[i]; ++i) {
				if (write_bytes(out, environment[i], strlen(environment[i])) ||
				    write_bytes(out, "\n", 1)) return 1;
			}
		}
		for (int i = 1; a[i]; ++i) if (assign(a[i])) return 1;
		return 0;
	case EXIT:
		if (c->argc > 2) return 2;
		if (a[1]) {
			if (!*a[1]) return 2;
			last = 0;
			for (char *p = a[1]; *p; ++p) {
				if (*p < '0' || *p > '9') return 2;
				last = (last * 10 + *p - '0') & 255;
			}
		}
		*leave = 1;
		return last;
	case CAT: {
		int fd = open(a[1], O_RDONLY | O_CLOEXEC, 0);
		if (fd < 0) return 1;
		int rc = copy(fd, out);
		close(fd);
		return rc;
	}
	}
	return 1;
}

int run_builtin(struct command *c, int last, int *leave)
{
	int op = 0;
	while (builtins[op] && strcmp(c->argv[0], builtins[op])) ++op;
	if (!builtins[op]) return -1;
	if (op == LS) return list(c);
	if (op == CAT && (c->argc != 2 || c->argv[1][0] == '-' || c->out || c->in ||
			  !strncmp(c->argv[1], "/proc/", 6) || !strncmp(c->argv[1], "/sys/", 5) ||
			  !S_ISREG(sh_mode(c->argv[1])))) return -1;
	if (op == PWD && c->argc > 1) return -1;
	int in = 0, out = 1;
	int rc = redirect(c, &in, &out) ? 1 : builtin(op, c, out, last, leave);
	if (in > 2) close(in);
	if (out > 2 && close(out)) rc = 1;
	if (rc && !*leave) {
		emit(2, c->argv[0]);
		emit(2, ": failed\n");
	}
	return rc;
}
