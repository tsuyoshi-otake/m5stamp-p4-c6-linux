// SPDX-License-Identifier: GPL-2.0-only
/* S40network execs this worker for an isolated C6 retry. Keep its PID,
 * system-work mark and queued request across the entire hardware wait. */
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include "watch-io.h"

#ifndef ROOT
#define ROOT ""
#endif
#define LOCK_DIR ROOT "/run/.netapply.lock"
#define LOCK LOCK_DIR "/pid"
#define NETWORK ROOT "/etc/init.d/S40network"
#define DEVMEM ROOT "/sbin/devmem"

int c6_rebind(int dead);
static char **env;
static int console = -1;

void recovery_log(const char *message)
{
	if (console < 0) return;
	write_all(console, message);
	write_all(console, "\n");
}

static int matches(const char *path, const char *expected)
{
	char actual[32];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, actual, sizeof(actual));
	close(fd);
	return n > 0 && (size_t)n == strlen(expected) && !memcmp(actual, expected, n);
}

static int absent(const char *path)
{
	return access(path, F_OK) < 0 && errno == ENOENT;
}

int still_owner(void)
{
	char pid[32], request[sizeof(ROOT) + 64];
	format_text(pid, sizeof(pid), "%ld\n", (long)getpid());
	format_text(request, sizeof(request), ROOT "/run/.netapply.pending.req.%ld.0",
		    (long)getpid());
	return matches(LOCK, pid) && matches(request, "c6link\n") &&
	       absent(ROOT "/run/.c6-stock-restore") && absent(ROOT "/run/.c6-stock.lock");
}

void wait_seconds(unsigned int seconds)
{
	/* Use the monotonic clock even if a network time sync just completed. */
#ifdef BOOTSYNC_RV32
	long long delay[2] = {seconds, 0};
	while (syscall(SYS_clock_nanosleep_time64, CLOCK_MONOTONIC, 0, delay, delay)) {
		if (errno != EINTR) _exit(1);
	}
#else
	struct timespec delay = {.tv_sec = seconds};
	while (nanosleep(&delay, &delay))
		if (errno != EINTR) _exit(1);
#endif
}

int poke(const char *address, const char *mask)
{
	char *args[] = {DEVMEM, (char *)address, "32", (char *)mask, NULL};
	pid_t pid = vfork();
	if (!pid) {
		execve(args[0], args, env);
		_exit(127);
	}
	if (pid < 0) return 1;
	int status;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR) return 1;
	return !WIFEXITED(status) || WEXITSTATUS(status);
}

int main(int argc, char **argv, char **envp)
{
	if (argc != 2 || (strcmp(argv[1], "dead") && strcmp(argv[1], "alive")))
		return 2;
	if (!still_owner()) return 1;
	env = envp;
	console = open(ROOT "/dev/console", O_WRONLY | O_CLOEXEC | O_NOCTTY);
	int result = c6_rebind(!strcmp(argv[1], "dead"));
	if (!still_owner()) return 1;
	char *args[] = {NETWORK, "--c6-finish",
			result == 2 ? "spontaneous" : result ? "failed" : "rebound", NULL};
	for (int attempt = 0; ; attempt++) {
		execve(args[0], args, env);
		if (attempt == 2 || (errno != ENOMEM && errno != EAGAIN)) break;
		wait_seconds(1);
		if (!still_owner()) return 1;
	}
	/* bootsyncd defers retries while the directory exists. Keep the
	 * pending request but release our own lock if the shell cannot load. */
	if (still_owner() && !unlink(LOCK)) (void)rmdir(LOCK_DIR);
	recovery_log("M3-lab: cannot resume S40network after C6 re-init");
	return 1;
}
