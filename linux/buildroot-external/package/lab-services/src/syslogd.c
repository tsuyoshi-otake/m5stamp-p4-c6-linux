// SPDX-License-Identifier: GPL-2.0-only
/* M3-lab local syslog. The fixed destination and rotation policy are shared
 * with S05tmpfs. No timers, SysV IPC, heap or stdio in the receive loop. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifndef ROOT
#define ROOT ""
#endif
#define LOG_SOCKET ROOT "/dev/log"
#define MESSAGES ROOT "/run/messages"
#define LOG_SIZE (32 * 1024)
#define LOG_INPUT 256

static volatile sig_atomic_t listener = -1;
static int output = -1;
static off_t used;
static char host[65];

static int open_log(void)
{
	struct stat st;
	int fd = open(MESSAGES, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC |
		      O_NONBLOCK | O_NOFOLLOW, 0600);
	if (fd < 0) return -1;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 || fchmod(fd, 0600)) {
		close(fd);
		return -1;
	}
	used = st.st_size;
	output = fd;
	return 0;
}

static void append_record(const char *line, size_t len)
{
	if (output < 0 && open_log()) return;
	if (used > LOG_SIZE - (off_t)len) {
		if (rename(MESSAGES, MESSAGES ".0")) {
			if (errno != ENOENT) return;
		}
		close(output);
		output = -1;
		if (open_log()) return;
	}
	while (len) {
		ssize_t n = write(output, line, len);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		line += n;
		len -= n;
		used += n;
	}
}

static void digits(char *s, unsigned int n)
{
	s[0] = '0' + n / 10;
	s[1] = '0' + n % 10;
}

/* Most senders include a local timestamp. The lab system clock is UTC. */
static void timestamp(char *s)
{
	struct timespec ts;
	struct tm tm;
	memcpy(s, "Jan  1 00:00:00", 15);
	if (clock_gettime(CLOCK_REALTIME, &ts) || !gmtime_r(&ts.tv_sec, &tm)) return;
	memcpy(s, "JanFebMarAprMayJunJulAugSepOctNovDec" + 3 * tm.tm_mon, 3);
	digits(s + 4, tm.tm_mday);
	if (s[4] == '0') s[4] = ' ';
	digits(s + 7, tm.tm_hour);
	digits(s + 10, tm.tm_min);
	digits(s + 13, tm.tm_sec);
}

static char *copy_text(char *out, const char *text)
{
	while (*text) *out++ = *text++;
	return out;
}

static void record(const char *msg)
{
	static const char *const facilities[] = {
		"kern", "user", "mail", "daemon", "auth", "syslog", "lpr", "news",
		"uucp", "cron", "authpriv", "ftp", NULL, NULL, NULL, NULL,
		"local0", "local1", "local2", "local3", "local4", "local5", "local6", "local7"
	};
	static const char *const levels[] = {
		"emerg", "alert", "crit", "err", "warn", "notice", "info", "debug"
	};
	unsigned int pri = 13; /* user.notice */
	if (*msg == '<' && msg[1] >= '0' && msg[1] <= '9') {
		const char *s = msg + 1;
		unsigned int n = 0;
		while (*s >= '0' && *s <= '9' && n < 192)
			n = n * 10 + (*s++ - '0');
		if (*s == '>' && n < 192 && facilities[n / 8]) {
			pri = n;
			msg = s + 1;
		}
	}
	/* At most two output bytes per input byte, plus the bounded prefix. */
	char line[2 * LOG_INPUT + sizeof(host) + 40];
	if (strlen(msg) >= 16 && msg[3] == ' ' && msg[6] == ' ' && msg[9] == ':' &&
	    msg[12] == ':' && msg[15] == ' ' && strcspn(msg, "\r\n") >= 16) {
		memcpy(line, msg, 15);
		msg += 16;
	} else {
		timestamp(line);
	}
	char *p = line + 15;
	*p++ = ' ';
	p = copy_text(p, host);
	*p++ = ' ';
	p = copy_text(p, facilities[pri / 8]);
	*p++ = '.';
	p = copy_text(p, levels[pri % 8]);
	*p++ = ' ';
	while (*msg) {
		unsigned char c = *msg++;
		if (c == '\n') c = ' ';
		if (c < 32 && c != '\t') {
			*p++ = '^';
			c += '@';
		}
		*p++ = c;
	}
	*p++ = '\n';
	append_record(line, p - line);
}

static int bind_log(void)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = LOG_SOCKET };
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	/* /dev is devtmpfs. Replace a stale socket, never another running server. */
	struct sockaddr *sa = (struct sockaddr *)&addr;
	if (bind(fd, sa, sizeof(addr))) {
		struct stat st;
		if (errno != EADDRINUSE || lstat(LOG_SOCKET, &st) || !S_ISSOCK(st.st_mode) ||
		    !connect(fd, sa, sizeof(addr)) || errno != ECONNREFUSED ||
		    unlink(LOG_SOCKET) || bind(fd, sa, sizeof(addr))) {
			close(fd);
			return -1;
		}
	}
	if (chmod(LOG_SOCKET, 0666)) {
		unlink(LOG_SOCKET);
		close(fd);
		return -1;
	}
	return fd;
}

static void stop(int sig)
{
	(void)sig;
	int fd = listener;
	listener = -1;
	if (fd >= 0) close(fd);
}

static int serve(int detached)
{
	struct sigaction action = { .sa_handler = SIG_IGN };
	if (sigaction(SIGHUP, &action, NULL)) return 1;
	if (gethostname(host, sizeof(host))) strcpy(host, "localhost");
	host[strcspn(host, ".")] = 0;
	listener = bind_log();
	if (listener < 0) return 1;
	action.sa_handler = stop;
	int rc = 1;
	if (sigaction(SIGINT, &action, NULL) || sigaction(SIGTERM, &action, NULL) ||
	    open_log()) goto done;
	record("<46>syslogd started");
	if (detached && (write(1, "+", 1) != 1 || dup2(0, 1) < 0)) goto done;

	while (listener >= 0) {
		char buf[LOG_INPUT];
		ssize_t n = recv(listener, buf, sizeof(buf) - 1, 0);
		if (n < 0) {
			if (errno == EINTR) continue;
			break;
		}
		while (n && (!buf[n - 1] || buf[n - 1] == '\n')) --n;
		buf[n] = 0;
		for (char *s = buf; s < buf + n; s += strlen(s) + 1)
			if (*s) record(s);
	}
	record("<46>syslogd exiting");
	rc = listener >= 0;
done:
	if (output >= 0) close(output);
	stop(0);
	unlink(LOG_SOCKET);
	return rc;
}

/* vfork on NOMMU. The parent waits for the new image to create /dev/log
 * before rcS continues, including when the child fails to exec. */
static int detach(char **env)
{
	int ready[2];
	if (pipe(ready)) return 1;
	char *args[] = {ROOT "/sbin/syslogd", "--serve", NULL};
	pid_t pid = vfork();
	if (!pid) {
		close(ready[0]);
		if (dup2(ready[1], 1) < 0) _exit(1);
		if (ready[1] != 1) close(ready[1]);
		execve(args[0], args, env);
		_exit(1);
	}
	close(ready[1]);
	char ack;
	ssize_t n;
	do n = read(ready[0], &ack, 1); while (n < 0 && errno == EINTR);
	close(ready[0]);
	return n != 1 || ack != '+';
}

int main(int argc, char **argv, char **env)
{
	umask(077);
	if (argc == 2 && !strcmp(argv[1], "--serve")) {
		int fd = open("/dev/null", O_RDWR);
		if (fd < 0 || dup2(fd, 0) < 0 || dup2(fd, 2) < 0 ||
		    setsid() < 0 || chdir("/")) return 1;
		if (fd > 2) close(fd);
		return serve(1);
	}
	int foreground = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-n")) foreground = 1;
		else if (i + 1 < argc &&
		         ((!strcmp(argv[i], "-O") && !strcmp(argv[i + 1], "/run/messages")) ||
		          (!strcmp(argv[i], "-s") && !strcmp(argv[i + 1], "32")) ||
		          (!strcmp(argv[i], "-b") && !strcmp(argv[i + 1], "1")))) i++;
		else return 2;
	}
	return foreground ? serve(0) : detach(env);
}
