// SPDX-License-Identifier: GPL-2.0-only
/* Test-only guest. Start from ::once:/bench on a disposable image.
 * ::once:/bench stress checks both shells, then 100 m5sh sessions. The probe
 * changes /run/m5sh{,-c}. Never copy terminal contents to UART. */
#include "rv.h"
#include <asm/poll.h>
#include <linux/resource.h>

static const char *mode = "init", *step = "startup";
static int uart = 1, master, child;
static volatile int spawn_error;
static unsigned probe_size;
static char data[8192], output[256], host[128];

static void send_all(int fd, const char *s)
{
	unsigned left = strlen(s);
	while (left) {
		int n = write(fd, s, left);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) {
			if (fd != uart) send_all(uart, "MB_FAIL write\n");
			_exit(1);
		}
		left -= n;
		s += n;
	}
}

static char *decimal(char *s, unsigned n)
{
	char digits[10];
	unsigned i = 0;
	do {
		digits[i++] = '0' + n % 10;
		n /= 10;
	} while (n);
	while (i) *s++ = digits[--i];
	*s = 0;
	return s;
}

static void start_line(const char *what)
{
	strcpy(output, "MB ");
	strcat(output, mode);
	strcat(output, " ");
	strcat(output, what);
}

static void field(const char *key, unsigned value)
{
	strcat(output, key);
	decimal(output + strlen(output), value);
}

static void print_line(void)
{
	strcat(output, "\n");
	send_all(uart, output);
}

static _Noreturn void fail(const char *why)
{
	strcpy(output, "MB_FAIL ");
	strcat(output, mode);
	strcat(output, " ");
	strcat(output, step);
	strcat(output, " ");
	strcat(output, why);
	field(" errno=", errno);
	print_line();
	_exit(1);
}

/* Unsigned difference is valid over each short interval, even on wrap. */
static unsigned now_us(void)
{
	long long ts[2];
	if (check(raw_call(__NR_clock_gettime64, 1, ts))) fail("clock");
	return (unsigned)ts[0] * 1000000U + (unsigned)ts[1] / 1000;
}

static void pause_ms(unsigned ms)
{
	long long timeout[2] = {ms / 1000, ms % 1000 * 1000000};
	while (check(raw_call(__NR_clock_nanosleep_time64, 1, 0, timeout, timeout)))
		if (errno != EINTR) fail("sleep");
}

static int load(const char *path)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC, 0);
	if (fd < 0) fail("open-counter");
	int n;
	do n = read(fd, data, sizeof(data) - 1); while (n < 0 && errno == EINTR);
	close(fd);
	if (n <= 0) fail("read-counter");
	data[n] = 0;
	return n;
}

static char *find(const char *needle)
{
	size_t n = strlen(needle);
	for (char *p = data; *p; ++p)
		if (*p == *needle && !strncmp(p, needle, n)) return p + n;
	return NULL;
}

static const char *value(const char *key)
{
	const char *s = find(key);
	if (!s) fail("missing-key");
	while (*s == ' ' || *s == '\t' || *s == ':') ++s;
	return s;
}

static unsigned number(const char *s)
{
	unsigned n = 0;
	if (*s < '0' || *s > '9') fail("counter-format");
	do n = 10 * n + (*s++ - '0'); while (*s >= '0' && *s <= '9');
	return n;
}

static void proc(int pid, const char *file)
{
	char path[48] = "/proc/";
	strcpy(decimal(path + 6, pid), file);
	load(path);
}

struct usage {
	unsigned bytes, ns, switches, reaped;
};

static void task_stat(int pid, struct usage *u)
{
	proc(pid, "/stat");
	char *s = strrchr(data, ')');
	if (!s) fail("comm");
	++s;
	u->reaped = 0;
	for (int i = 3; i <= 23; ++i) {
		if (!s || *s != ' ') fail("stat-columns");
		++s;
		if (i == 16 || i == 17) u->reaped += number(s);
		if (i == 23) u->bytes = number(s);
		s = strchr(s, ' ');
	}
}

static struct usage scheduler(void)
{
	struct usage u;
	task_stat(child, &u);
	proc(child, "/sched");
	const char *s = value("se.sum_exec_runtime");
	u.ns = number(s) * 1000000U;
	while (*s >= '0' && *s <= '9') ++s;
	if (*s != '.') fail("sched-format");
	for (unsigned scale = 100000; scale && s[1] >= '0' && s[1] <= '9'; scale /= 10)
		u.ns += (*++s - '0') * scale;
	u.switches = number(value("nr_switches"));
	return u;
}

static void snapshot(const char *phase)
{
	struct usage u = {0};
	if (child) u = scheduler();
	load("/sys/kernel/board/nommu_pool");
	start_line("pool ");
	strcat(output, phase);
	field(" used=", number(value("\nused ")));
	field(" largest=", number(value("largest_free ")));
	field(" probe=", probe_size);
	field(" shell=", u.bytes);
	field(" cpu_ns=", u.ns);
	field(" switches=", u.switches);
	field(" children_ticks=", u.reaped);
	field(" alloc_fail=", number(value("alloc_fail ")));
	print_line();
}

/* The vfork trampoline starts this function below the parent's stack. */
void child_exec(void *p)
{
	char *args[] = {"-/usr/sbin/console-wait", NULL};
	char *env[] = {"HOME=/", "USER=root", "SHELL=/bin/sh", "TERM=linux",
		       "PATH=/sbin:/usr/sbin:/bin:/usr/bin", NULL};
	if (check(raw_call(__NR_setsid)) < 0) { spawn_error = 1; _exit(121); }
	int fd = open((char *)p, O_RDWR | O_NOCTTY, 0);
	if (fd < 0) { spawn_error = 2; _exit(122); }
	if (ioctl(fd, TIOCSCTTY, 0)) { spawn_error = 3; _exit(122); }
	for (int i = 0; i < 3; ++i)
		if (fd != i && dup3(fd, i, 0) < 0) { spawn_error = 4; _exit(123); }
	if (fd > 2) close(fd);
	execve("/usr/sbin/console-wait", args, env);
	spawn_error = 5;
	_exit(124);
}

static void start_child(void)
{
	char slave[32] = "/dev/pts/";
	int lock = 0;
	unsigned pty = 0;
	master = open("/dev/ptmx", O_RDWR | O_NOCTTY | O_CLOEXEC, 0);
	if (master < 0) fail("ptmx");
	if (ioctl(master, TIOCSPTLCK, &lock) || ioctl(master, TIOCGPTN, &pty))
		fail("unlock");
	decimal(slave + 9, pty);
	spawn_error = 0;
	child = check(spawn(slave));
	static const char *const errors[] = {"ok", "setsid", "slave-open", "ctty", "dup3", "exec"};
	if (spawn_error) fail(errors[spawn_error]);
	if (child <= 0) fail("spawn");
}

enum marker { PROMPT, CONSOLE_READY, LOGIN_ACK };

static void receive(enum marker target)
{
	unsigned n = 0;
	for (;;) {
		struct pollfd p = { .fd = master, .events = POLLIN };
		long long timeout[2] = {8, 0};
		int status = check(raw_call(__NR_ppoll_time64, &p, 1, timeout, 0, 8));
		if (status < 0 && errno == EINTR) continue;
		if (status <= 0) fail(status ? "poll" : "timeout");
		if (n >= sizeof(data) - 1) fail("too-much-output");
		int k = read(master, data + n, sizeof(data) - n - 1);
		if (k < 0 && errno == EINTR) continue;
		if (k <= 0) fail("pty-read");
		n += k;
		data[n] = 0;
		if (target == CONSOLE_READY) {
			if (find("M5 console ready")) return;
		} else if (n >= 2 && data[n-2] == '#' && data[n-1] == ' ') {
			if (target == PROMPT || find("\nM5check")) return;
		}
	}
}

static void expect(const char *expected)
{
	/* Discard the echoed input. A matching command line is not a result. */
	char *p = strchr(data, '\n');
	if (!p) fail("no-result");
	char *q = data;
	for (++p; *p; ++p) if (*p != '\r') *q++ = *p;
	*q = 0;
	if (!find(expected)) fail("wrong-result");
}

#define READY_TEST "echo M5check\n"
#define LONG_WORD "abcdefghijklmnopABCDEFGHIJKLMNOP0123456789abcdefghijklmnopqrstuv"
#define ROUNDS 20

static unsigned reply(const char *line, const char *expected)
{
	unsigned start = now_us();
	send_all(master, line);
	receive(PROMPT);
	unsigned dt = now_us() - start;
	expect(expected);
	return dt;
}

static void login(int measure)
{
	step = "console-wait";
	start_child();
	receive(CONSOLE_READY);
	if (measure) snapshot("wait");
	step = "prompt";
	send_all(master, "\n");
	receive(PROMPT);
	/* The initial empty line can produce a second prompt. Wait for the
	 * actual response even if that stale prompt was still queued. */
	send_all(master, READY_TEST);
	receive(LOGIN_ACK);
	expect("M5check\n");
	proc(child, "/stat");
	if (strcmp(mode, "hush") == 0 ? !find("(sh)") && !find("(hush)") && !find("(busybox)") :
	    strcmp(mode, "m5sh") == 0 ? !find("(m5sh)") : !find("(m5sh-c)"))
		fail("wrong-shell");
}

static void logout(int measure)
{
	step = "exit";
	send_all(master, "exit 0\n");
	struct rusage ru = {0};
	siginfo_t info = {0};
	for (int i = 0; i < 200; ++i) {
		if (check(raw_call(__NR_waitid, P_PID, child, &info, WEXITED | WNOHANG, &ru))) {
			if (errno == EINTR) continue;
			fail("waitid");
		}
		if (info.si_pid == child) break;
		pause_ms(10);
	}
	if (info.si_pid != child || info.si_code != CLD_EXITED || info.si_status)
		fail("child-status");
	close(master);
	child = 0;
	if (measure) {
		start_line("end");
		field(" user_us=", ru.ru_utime.tv_sec * 1000000U + ru.ru_utime.tv_usec);
		field(" sys_us=", ru.ru_stime.tv_sec * 1000000U + ru.ru_stime.tv_usec);
		field(" status=", info.si_status);
		print_line();
	}
}

static void run(const char *name, const char *line, const char *expected)
{
	unsigned elapsed[ROUNDS];
	step = name;
	reply(line, expected);
	pause_ms(10);
	struct usage before = scheduler();
	for (int i = 0; i < ROUNDS; ++i) elapsed[i] = reply(line, expected);
	pause_ms(10);
	struct usage after = scheduler();
	start_line("cmd ");
	strcat(output, name);
	field(" cpu_ns=", after.ns - before.ns);
	field(" children_ticks=", after.reaped - before.reaped);
	for (int i = 0; i < ROUNDS; ++i) {
		if (elapsed[i] >= 10000000) fail("round-limit");
		field(i ? "," : " us=", elapsed[i]);
	}
	print_line();
}

static void measure(void)
{
	snapshot("before");
	login(1);
	pause_ms(20);
	snapshot("prompt");
	pause_ms(2000);
	snapshot("idle");
	step = "external";
	unsigned t = now_us();
	send_all(master, "/bin/sleep 1\n");
	pause_ms(150);
	snapshot("external");
	receive(PROMPT);
	if (now_us() - t < 800000) fail("sleep");
	run("echo", "echo OK\n", "OK\n");
	run("pwd", "pwd\n", "/\n");
	run("ls", "ls /etc\n", "hostname");
	run("cat", "cat /etc/hostname\n", host);
	run("uname", "/bin/uname -s\n", "Linux\n");
	run("xls", "/bin/ls /etc\n", "hostname");
	run("xcat", "/bin/cat /etc/hostname\n", host);
	run("long", "echo " LONG_WORD "\n", LONG_WORD "\n");
	logout(1);
	snapshot("after");
}

static void select_shell(const char *name)
{
	mode = name;
	step = "select";
	const char *opts[] = {"/run/m5sh", "/run/m5sh-c"};
	int count = !strcmp(mode, "hush") ? 0 : !strcmp(mode, "m5sh") ? 1 : 2;
	for (int i = 0; i < 2; i++) {
		if (i < count) {
			int fd = open(opts[i], O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
			if (fd < 0) fail("selector");
			close(fd);
		} else if (check(raw_call(__NR_unlinkat, AT_FDCWD, opts[i], 0)) && errno != ENOENT)
			fail("unlink");
	}
}

/* Count both the parent's descriptors (includes the enumeration fd)
 * and the live shell's descriptors, without executing ls/wc/awk. */
static unsigned descriptors(int pid)
{
	char path[48] = "/proc/";
	strcpy(decimal(path + 6, pid), "/fd");
	int fd = open(path, O_DIRECTORY | O_RDONLY | O_CLOEXEC, 0);
	if (fd < 0) fail("proc-fd");
	unsigned n = 0;
	for (;;) {
		int bytes = check(raw_call(__NR_getdents64, fd, data, sizeof(data)));
		if (bytes < 0 && errno == EINTR) continue;
		if (bytes < 0) fail("getdents");
		if (!bytes) break;
		for (int off = 0; off < bytes; ) {
			unsigned short len;
			if (bytes - off < 20) fail("fd-entry");
			memcpy(&len, data + off + 16, sizeof(len));
			if (len < 20 || len > bytes - off) fail("fd-length");
			if (data[off + 19] != '.') ++n;
			off += len;
		}
	}
	close(fd);
	return n;
}

static void functional(const char *name)
{
	select_shell(name);
	login(0);
	step = "profile";
	reply("echo \"$EDITOR $PATH\"\n", "/bin/vi /bin:/sbin:/usr/bin:/usr/sbin\n");
	step = "quotes";
	reply("export M5_TEST='one two'\n", "# ");
	reply("echo '$M5_TEST' \"${M5_TEST}\" a\\ b\n", "$M5_TEST one two a b\n");
	reply("printenv M5_TEST\n", "one two\n");
	step = "cd";
	reply("cd /tmp\n", "# ");
	reply("pwd\n", "/tmp\n");
	step = "redirect";
	reply("echo first > m5test\n", "# ");
	reply("echo second >> m5test\n", "# ");
	reply("cat m5test\n", "first\nsecond\n");
	step = "pipeline";
	reply("cat < m5test | grep second\n", "second\n");
	if (find("first\n")) fail("unfiltered");
	step = "while-read";
	reply("while read -r x; do echo \"R:$x\"; done < m5test\n", "R:first\nR:second\n");
	reply("rm m5test\n", "# ");
	step = "status";
	reply("/bin/false\n", "# ");
	reply("echo rc=$?\n", "rc=1\n");
	step = "enoent";
	reply("/bin/m5-missing\n", "m5-missing");
	reply("echo rc=$?\n", "rc=127\n");

	/* Keep the first login alive, with its own cwd and environment. */
	int first = master, pid = child;
	login(0);
	step = "second-tty";
	reply("echo B:$M5_TEST\n", "B:\n");
	reply("pwd\n", "/\n");
	reply("export M5_TEST=other\n", "# ");
	reply("echo B:$M5_TEST\n", "B:other\n");
	logout(0);
	master = first;
	child = pid;
	step = "first-tty";
	reply("echo A:$M5_TEST\n", "A:one two\n");
	reply("pwd\n", "/tmp\n");
	if (!strcmp(name, "m5sh")) {
		step = "utf8";
		reply("echo '日本語'\n", "日本語\n");
		step = "ctrl-c";
		send_all(master, "echo discard\003");
		receive(PROMPT);
		reply("echo rc=$?\n", "rc=130\n");
	}
	logout(0);
	start_line("functional ok");
	print_line();
}

static void stress(void)
{
	functional("hush");
	functional("m5sh");
	select_shell("m5sh");
	unsigned base = descriptors(getpid()), initial = 0;
	snapshot("before");
	for (unsigned i = 1; i <= 100; i++) {
		login(0);
		pause_ms(10);
		unsigned fds = descriptors(child);
		if (i == 1) initial = fds;
		if (fds != initial) fail("shell-fd-count");
		logout(0);
		siginfo_t info;
		if (check(raw_call(__NR_waitid, P_ALL, 0, &info, WEXITED | WNOHANG, 0)) != -1 ||
		    errno != ECHILD) fail("extra-child");
		if (descriptors(getpid()) != base) fail("probe-fd-count");
		if (i == 1 || i % 10 == 0) {
			load("/sys/kernel/board/nommu_pool");
			start_line("cycle");
			field(" n=", i);
			field(" shell_fds=", fds);
			field(" parent_fds=", base);
			field(" used=", number(value("\nused ")));
			field(" largest=", number(value("largest_free ")));
			field(" alloc_fail=", number(value("alloc_fail ")));
			print_line();
		}
	}
	snapshot("after");
}

int main(int argc, char **argv)
{
	int fd = open("/dev/ttyS0", O_WRONLY | O_NOCTTY | O_CLOEXEC, 0);
	if (fd >= 0) uart = fd;
	send_all(uart, "MB_START\n");
	if (getpid() == 1 || chdir("/")) fail("init");
	int n = load("/etc/hostname");
	if (n >= (int)sizeof(host)) fail("hostname");
	strcpy(host, data);
	struct usage u;
	task_stat(getpid(), &u);
	probe_size = u.bytes;
	pause_ms(2000);
	if (argc == 2 && !strcmp(argv[1], "stress")) stress();
	else if (argc == 1) {
		select_shell("hush");
		measure();
		select_shell("m5sh");
		measure();
		fd = open("/usr/bin/m5sh-c", O_RDONLY | O_CLOEXEC, 0);
		if (fd >= 0) {
			close(fd);
			select_shell("m5sh-c");
			measure();
		}
	} else fail("arguments");
	select_shell("hush");
	send_all(uart, "MB_DONE\n");
	return 0;
}
