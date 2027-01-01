// SPDX-License-Identifier: GPL-2.0-only
/* Small IPv4 DHCP client for the lab's station interface. Keep the lease
 * and deadlines only. No packet socket or timer tick while bound. */
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include "watch-io.h"
#include "udhcpc-wire.h"
#include "udhcpc-env.h"

static volatile sig_atomic_t renew_now, release_now, stopping;
static sigset_t saved;

static void signal_event(int sig)
{
	if (sig == SIGUSR1) renew_now = 1;
	else if (sig == SIGUSR2) release_now = 1;
	else stopping = 1;
}

static int install_signals(void)
{
	struct sigaction action = { .sa_handler = signal_event };
	const int events[] = {SIGUSR1, SIGUSR2, SIGINT, SIGTERM};
	sigset_t blocked;
	sigemptyset(&blocked);
	for (unsigned i = 0; i < sizeof(events)/sizeof(events[0]); ++i) {
		sigaddset(&blocked, events[i]);
		if (sigaction(events[i], &action, NULL)) return -1;
	}
	return sigprocmask(SIG_BLOCK, &blocked, &saved);
}

static int number(const char *s)
{
	int n = 0;
	if (!*s) return -1;
	for (; *s; ++s) {
		if (*s < '0' || *s > '9') return -1;
		n = 10 * n + *s - '0';
		if (n > 86400) return -1;
	}
	return n;
}

static int options(struct client *c, int argc, char **argv)
{
	*c = (struct client){ .name = "eth0", .script = "/usr/lib/board/lease-apply",
			      .tries = 3, .interval = 3, .again = 20 };
	for (int i = 1; i < argc; ++i) {
		const char *s = argv[i];
		if (*s++ != '-' || !*s) return -1;
		while (*s) {
			char opt = *s++;
			switch (opt) {
			case 'f': c->foreground = 1; break;
			case 'n': c->fail = 1; break;
			case 'q': c->quit = 1; break;
			case 'b': c->background = 1; break;
			case 'R': c->release = 1; break;
			case 't': case 'T': case 'A': case 'i': case 's': {
				if (!*s && ++i >= argc) return -1;
				const char *v = *s ? s : argv[i];
				if (opt == 's') c->script = v;
				else if (opt == 'i') c->name = v;
				else {
					int n = number(v);
					if (n < 0 || (!n && opt != 't')) return -1;
					if (opt == 't') c->tries = n;
					else if (opt == 'T') c->interval = n;
					else c->again = n;
				}
				s += strlen(s);
				break;
			}
			default: return -1;
			}
		}
	}
	if (!*c->name || strlen(c->name) >= IFNAMSIZ || !*c->script) return -1;
	for (const char *p = c->name; *p; ++p)
		if (!host_char(*p) && *p != '.') return -1;
	return 0;
}

static int hook(const struct client *c, const char *action, const struct reply *r)
{
	struct environment env;
	hook_env(&env, c, r);
	char *args[] = {(char *)c->script, (char *)action, NULL};
	pid_t child = vfork();
	if (!child) {
		if (sigprocmask(SIG_SETMASK, &saved, NULL)) _exit(126);
		execve(c->script, args, env.vars);
		_exit(127);
	}
	int status;
	if (child < 0) return -1;
	while (waitpid(child, &status, 0) < 0)
		if (errno != EINTR) return -1;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

/* Transfer deadlines through a private pipe on NOMMU. Re-exec never
 * deconfigures an already assigned address or calls the bound hook twice. */
static int detach(const struct client *c, int argc, char **argv, char **env)
{
	int state[2], ready[2];
	if (argc > 60 || pipe(state) || pipe(ready)) return 1;
	if (write(state[1], &c->lease, sizeof(c->lease)) != sizeof(c->lease)) return 1;
	close(state[1]);
	char *args[64] = {"/sbin/udhcpc", "--resume"};
	for (int i = 1; i < argc; ++i) args[i + 1] = argv[i];
	pid_t pid = vfork();
	if (!pid) {
		close(ready[0]);
		if (dup2(state[0], 0) < 0 || dup2(ready[1], 1) < 0 ||
		    sigprocmask(SIG_SETMASK, &saved, NULL)) _exit(126);
		if (state[0] > 2) close(state[0]);
		if (ready[1] > 2) close(ready[1]);
		execve(args[0], args, env);
		_exit(127);
	}
	close(state[0]);
	close(ready[1]);
	char ack;
	ssize_t n;
	do n = read(ready[0], &ack, 1); while (n < 0 && errno == EINTR);
	close(ready[0]);
	return n != 1 || ack != '+';
}

static int resume(struct client *c)
{
	int fd = open("/dev/null", O_RDWR);
	if (fd < 0 || setsid() < 0 || read(0, &c->lease, sizeof(c->lease)) != sizeof(c->lease) ||
	    dup2(fd, 0) < 0 || dup2(fd, 2) < 0 || write(1, "+", 1) != 1 ||
	    dup2(fd, 1) < 0) return -1;
	if (fd > 2) close(fd);
	c->foreground = 1;
	c->fail = c->background = 0;
	return 0;
}

static uint32_t transaction(void)
{
	uint32_t id;
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		int ok = read(fd, &id, sizeof(id)) == sizeof(id);
		close(fd);
		if (ok) return id;
	}
	struct timespec ts = {0};
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_nsec ^ (uint32_t)ts.tv_sec ^ (uint32_t)getpid();
}

static time_t seconds(void)
{
	struct timespec now;
	if (clock_gettime(CLOCK_MONOTONIC, &now)) _exit(1);
	return now.tv_sec;
}

static void disconnect(int *fd)
{
	if (*fd >= 0) close(*fd);
	*fd = -1;
}

static int release_lease(struct client *c)
{
	if (c->lease.ip && c->lease.expire > seconds()) {
		int fd = open_client(c, 1);
		if (fd >= 0) {
			c->xid = transaction();
			transmit(fd, c, RELEASED);
			close(fd);
		}
	}
	c->lease = (struct lease){0};
	return hook(c, "deconfig", NULL);
}

static void set_timers(struct lease *l, const struct reply *r, time_t now)
{
	uint32_t duration = option32(r, 51, 3600);
	uint32_t t1 = option32(r, 58, 0), t2 = option32(r, 59, 0);
	if (!t2 || t2 >= duration) t2 = duration - (duration / 8 + !!(duration % 8));
	if (!t1 || t1 >= t2) t1 = duration / 2;
	/* Second granularity: a one-second lease must expire before a
	 * new transaction instead of repeatedly rebinding in this tick. */
	if (!t2) t2 = 1;
	if (!t1 || t1 > t2) t1 = t2;
	l->renew = now + t1;
	l->rebind = now + t2;
	l->expire = now + duration;
}

static int accept_reply(struct client *c, const struct reply *r, enum phase phase, time_t now)
{
	if (phase == SELECTING) {
		if (r->type != OFFER || !r->ip) return 0;
		c->lease.ip = r->ip;
		c->lease.server = r->server;
		return OFFER;
	}
	if (phase != REQUESTING && phase != RENEWING && phase != REBINDING) return 0;
	if (phase != REBINDING && r->server != c->lease.server) return 0;
	if (r->type == NAK) return NAK;
	if (r->type != ACK || (r->ip && r->ip != c->lease.ip) ||
	    (phase == REQUESTING && !r->ip) || !option32(r, 51, 3600)) return 0;
	c->lease.server = r->server;
	set_timers(&c->lease, r, now);
	return ACK;
}

static time_t next_retry(time_t now, time_t stop)
{
	time_t remaining = stop - now;
	if (remaining <= 1) return stop;
	time_t delay = remaining / 2;
	if (delay < 60) delay = remaining < 60 ? remaining : 60;
	return now + delay;
}

int main(int argc, char **argv, char **env)
{
	struct client c;
	int resumed = argc > 1 && !strcmp(argv[1], "--resume");
	if (options(&c, argc - resumed, argv + resumed)) return 2;
	if (install_signals() || get_device(&c)) return 1;
	enum phase phase = SELECTING;
	int fd = -1, reset = !resumed;
	unsigned tries = 0;
	time_t due = 0;
	if (resumed) {
		if (resume(&c)) return 1;
		if (c.lease.ip) {
			phase = BOUND;
			due = c.lease.renew;
		} else due = seconds() + c.again;
	}

	for (;;) {
		time_t now = seconds();
		if (stopping) break;
		if (release_now) {
			release_now = 0;
			disconnect(&fd);
			reset = release_lease(&c);
			phase = RELEASED;
			tries = 0;
		}
		if (renew_now) {
			renew_now = 0;
			if (phase == RELEASED) phase = SELECTING;
			if (phase == SELECTING || phase == BOUND || phase == RENEWING) due = 0;
		}
		if (phase >= BOUND && phase <= REBINDING && now >= c.lease.expire) {
			disconnect(&fd);
			reset = hook(&c, "deconfig", NULL);
			c.lease = (struct lease){0};
			phase = SELECTING;
			tries = 0;
			due = 0;
		}
		if (phase != RELEASED && now >= due) {
			/* The long-running STA client has no supervisor. If a helper
			 * cannot start, retry with the configured backoff. */
			if (reset) {
				if (hook(&c, "deconfig", NULL)) {
					if (c.fail || c.quit || !c.foreground) return 1;
					due = seconds() + c.again;
					continue;
				}
				reset = 0;
				now = seconds();
			}
			if (phase == BOUND) {
				phase = RENEWING;
				c.xid = transaction();
			}
			if (phase == RENEWING && now >= c.lease.rebind) {
				disconnect(&fd);
				phase = REBINDING;
			}
			if ((phase == SELECTING && c.tries && tries >= c.tries) ||
			    (phase == REQUESTING && tries >= 3)) {
				disconnect(&fd);
				hook(&c, "leasefail", NULL);
				c.lease = (struct lease){0};
				if (c.background && !c.foreground) return detach(&c, argc, argv, env);
				if (c.fail) return 1;
				phase = SELECTING;
				tries = 0;
				due = seconds() + c.again;
				continue;
			}
			if (phase == SELECTING && !tries) {
				if (get_device(&c)) return 1;
				c.xid = transaction();
			}
			if (fd < 0) fd = open_client(&c, phase == RENEWING);
			if (fd >= 0 && transmit(fd, &c, phase)) disconnect(&fd);
			if (phase == RENEWING) due = next_retry(now, c.lease.rebind);
			else if (phase == REBINDING) due = next_retry(now, c.lease.expire);
			else {
				due = now + c.interval;
				tries++;
			}
		}
		struct pollfd sock = { .fd = fd, .events = POLLIN };
		struct timespec timeout = { .tv_sec = due > now ? due - now : 0 };
		int ret = ppoll(&sock, 1, phase == RELEASED ? NULL : &timeout, &saved);
		if (ret < 0 && errno != EINTR) return 1;
		if (ret <= 0) continue;
		if (sock.revents & (POLLERR | POLLHUP | POLLNVAL)) {
			disconnect(&fd);
			continue;
		}
		uint8_t data[704];
		struct reply r;
		int n = receive_reply(fd, phase == RENEWING, data, sizeof(data));
		if (!parse_reply(&r, &c, data, n)) continue;
		now = seconds();
		switch (accept_reply(&c, &r, phase, now)) {
		case OFFER:
			phase = REQUESTING;
			tries = 0;
			due = 0;
			break;
		case NAK:
			disconnect(&fd);
			hook(&c, "nak", &r);
			if (phase != REQUESTING) reset = hook(&c, "deconfig", NULL);
			c.lease = (struct lease){0};
			phase = SELECTING;
			tries = 0;
			due = seconds() + 3;
			break;
		case ACK:
			disconnect(&fd);
			if (hook(&c, phase == REQUESTING ? "bound" : "renew", &r)) {
				reset = release_lease(&c);
				if (c.fail || c.quit || !c.foreground) return 1;
				phase = SELECTING;
				tries = 0;
				due = seconds() + c.again;
				continue;
			}
			write_all(2, "udhcpc: lease obtained\n");
			if (c.quit) {
				if (c.release) release_lease(&c);
				return 0;
			}
			if (!c.foreground) return detach(&c, argc, argv, env);
			c.fail = 0;
			phase = BOUND;
			due = c.lease.renew;
			break;
		}
	}
	disconnect(&fd);
	if (c.release && c.lease.ip) release_lease(&c);
	return 0;
}
