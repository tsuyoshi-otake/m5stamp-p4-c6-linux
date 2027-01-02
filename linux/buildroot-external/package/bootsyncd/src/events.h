/* SPDX-License-Identifier: GPL-2.0-only */
/* Private to bootsyncd. All events are hints; the state on disk wins. */
#ifndef BOOTSYNC_EVENTS_H
#define BOOTSYNC_EVENTS_H
#include <sys/inotify.h>
#include <sys/socket.h>
#include <linux/rtnetlink.h>
#include <poll.h>

#define EVENT_SEQ ROOT "/sys/module/usb_f_mass_storage/parameters/event_seq"
enum { DRIVE_EVENT = 8, IMAGE_WRITE = 16, RESCAN = DRIVE_EVENT | NET_REQUEST | NET_LINK };
enum { FILES, LINKS, USB, SOURCES };
struct sources {
	struct pollfd fd[SOURCES];
	int run, tmp, local;
};

static uint64_t monotonic_ms(void)
{
#ifdef BOOTSYNC_RV32
	long long ts[2];
	if (syscall(SYS_clock_gettime64, CLOCK_MONOTONIC, ts)) _exit(1);
	return ts[0] * 1000ULL + (unsigned)ts[1] / 1000000U;
#else
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts)) _exit(1);
	return ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000;
#endif
}

/* Keep child exits and shutdown pending between reaping and ppoll. The
 * syscall swaps this mask atomically when sleeping. Never pass a blocked
 * SIGCHLD to the shell or to an asynchronous network worker. */
static uint64_t normal_mask;
static int block_signals(void)
{
	uint64_t mask = (1ULL << (SIGCHLD-1)) | (1ULL << (SIGINT-1)) | (1ULL << (SIGTERM-1));
	if (syscall(SYS_rt_sigprocmask, SIG_BLOCK, &mask, &normal_mask, sizeof(mask))) return -1;
	normal_mask &= ~mask;
	return 0;
}

static int wait_events(struct sources *s, unsigned ms)
{
#ifdef BOOTSYNC_RV32
	long long ts[] = {ms / 1000, (ms % 1000) * 1000000};
	return syscall(SYS_ppoll_time64, s->fd, SOURCES, ts, &normal_mask, sizeof(normal_mask));
#else
	struct timespec ts = {ms / 1000, (ms % 1000) * 1000000};
	sigset_t mask;
	sigemptyset(&mask);
	memcpy(&mask, &normal_mask, sizeof(normal_mask));
	return ppoll(s->fd, SOURCES, &ts, &mask);
#endif
}

static void drop_source(struct pollfd *p)
{
	if (p->fd >= 0) close(p->fd);
	p->fd = -1;
}

static int watch_files(struct sources *s)
{
	int fd = syscall(SYS_inotify_init1, O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return -1;
	/* Watch the containing directories, not an inode replaced by rename.
	 * On older kernels kernel_write() still emits FS_MODIFY and fput()
	 * emits FS_CLOSE for the backing file, including a read-only LUN. */
	unsigned mask = IN_DELETE_SELF | IN_MOVE_SELF | IN_MOVED_TO | IN_DELETE | IN_MOVED_FROM;
	s->run = syscall(SYS_inotify_add_watch, fd, RUN, mask | IN_CLOSE_WRITE | IN_CREATE);
	s->tmp = syscall(SYS_inotify_add_watch, fd, ROOT "/tmp", mask | IN_MODIFY | IN_CLOSE);
	if (s->run >= 0 && s->tmp >= 0 && s->run != s->tmp) return fd;
	close(fd);
	return -1;
}

static int watch_links(void)
{
	struct sockaddr_nl addr = {.nl_family=AF_NETLINK, .nl_groups=RTMGRP_LINK};
	int fd = syscall(SYS_socket, AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC,
			 NETLINK_ROUTE);
	if (fd < 0) return -1;
	if (!syscall(SYS_bind, fd, &addr, sizeof(addr))) return fd;
	close(fd);
	return -1;
}

static int arm_usb(int fd)
{
	char text[16];
	ssize_t n = pread(fd, text, sizeof(text), 0);
	if (n < 2 || n > 11 || text[n-1] != '\n') return -1;
	for (int i = 0; i < n-1; i++)
		if (text[i] < '0' || text[i] > '9') return -1;
	return 0;
}

static void subscribe(struct sources *s)
{
	if (s->fd[FILES].fd < 0) s->fd[FILES].fd = watch_files(s);
	if (s->fd[LINKS].fd < 0) s->fd[LINKS].fd = watch_links();
	if (!s->local && s->fd[USB].fd < 0) {
		int fd = open(EVENT_SEQ, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			if (arm_usb(fd)) close(fd);
			else s->fd[USB].fd = fd;
		}
	}
}

/* A bounded batch lets deadlines run even when /tmp is busy. */
static int file_events(struct sources *s)
{
	_Alignas(struct inotify_event) char buf[1024];
	ssize_t n = read(s->fd[FILES].fd, buf, sizeof(buf));
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
	if (n <= 0) return -1;
	int flags = 0;
	for (size_t pos=0; pos < (size_t)n;) {
		struct inotify_event *e = (void *)(buf+pos);
		if ((size_t)n-pos < sizeof(*e) || e->len > (size_t)n-pos-sizeof(*e)) return -1;
		pos += sizeof(*e) + e->len;
		if (e->mask & (IN_IGNORED | IN_UNMOUNT | IN_MOVE_SELF | IN_DELETE_SELF)) return -1;
		if (e->mask & IN_Q_OVERFLOW) { flags |= RESCAN | IMAGE_WRITE; continue; }
		if (!e->len || e->name[e->len-1]) return -1;
		if (e->wd == s->tmp && !strcmp(e->name, "boot.img")) {
			flags |= DRIVE_EVENT;
			if (e->mask & (IN_MOVED_TO | IN_MODIFY)) flags |= IMAGE_WRITE;
		} else if (e->wd == s->run) {
			if (!strcmp(e->name, ".boot-reserve")) flags |= DRIVE_EVENT;
			if (!(e->mask & (IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE | IN_MOVED_FROM))) continue;
			if (!strcmp(e->name, ".boot-request")) flags |= DRIVE_EVENT;
			if (!(e->mask & (IN_MOVED_TO | IN_CLOSE_WRITE))) continue;
			if (!strcmp(e->name, ".es-netreq")) flags |= NET_REQUEST;
			if (!strcmp(e->name, "wifi-txpower.done")) flags |= NET_LINK;
		}
	}
	return flags;
}

static unsigned collect(struct sources *s)
{
	unsigned flags = 0;
	for (int i=0; i<SOURCES; i++) {
		struct pollfd *p = &s->fd[i];
		int events = p->revents;
		p->revents = 0;
		if (!events) continue;
		if (!(events & (POLLNVAL | POLLHUP))) {
			/* sysfs normally reports POLLERR together with POLLPRI. */
			if (i == USB && (events & POLLPRI) && !arm_usb(p->fd)) {
				flags |= DRIVE_EVENT;
				continue;
			}
			if (i == FILES && (events & POLLIN)) {
				int got = file_events(s);
				if (got >= 0) { flags |= got; continue; }
			}
			if (i == LINKS) {
				/* Discard payload, including untrusted attributes. Reread
				 * wlan0 from sysfs even after a netlink queue overrun. */
				char byte;
				ssize_t n = read(p->fd, &byte, 1);
				if (n > 0 || (n < 0 && (errno == ENOBUFS || errno == EINTR || errno == EAGAIN))) {
					flags |= NET_LINK;
					continue;
				}
			}
		}
		drop_source(p);
		flags |= RESCAN;
	}
	return flags;
}

/* The outer loop always schedules a rescan within ten seconds. Clamp
 * elapsed deadlines before narrowing to a relative poll timeout. */
static unsigned earlier(unsigned delay, uint64_t due, uint64_t now)
{
	if (due <= now) return 0;
	unsigned left = (unsigned)(due - now);
#if defined(BOOTSYNC_ZBB) && BOOTSYNC_ZBB && defined(__riscv)
	__asm__(".option push\n\t.option arch,+zbb\n\tminu %0,%1,%2\n\t.option pop"
		: "=r"(delay) : "r"(delay), "r"(left));
	return delay;
#else
	return delay < left ? delay : left;
#endif
}
#endif
