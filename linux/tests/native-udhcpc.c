// SPDX-License-Identifier: GPL-2.0-only
/* Synthetic DHCP peer and clock. No network or host addressing changes. */
#include <assert.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include "watch-io.h"
#include "udhcpc-wire.h"

static int device(struct client *c)
{
	assert(!strcmp(c->name, "wlan0"));
	memcpy(c->mac, "client", 6);
	return 0;
}

static time_t tick;
static int clock_now(clockid_t clock, struct timespec *ts)
{
	assert(clock == CLOCK_MONOTONIC);
	ts->tv_sec = tick;
	ts->tv_nsec = 0;
	return 0;
}

static enum phase last, events[40];
static int sent, scenario, reply, idle;
static int start_socket(const struct client *c, int unicast)
{
	(void)c;
	(void)unicast;
	return open("/dev/null", O_RDONLY | O_CLOEXEC);
}

static uint8_t packet[REQUEST_BYTES];
static int send_packet(int fd, const struct client *c, enum phase phase)
{
	assert(fd >= 0 && sent < 40);
	request_packet(packet, c, phase);
	events[sent++] = last = phase;
	return 0;
}

#define ADDRESS 0xc0000202u
#define SERVER 0xc0000201u
static int answer(int fd, int unicast, uint8_t *out, size_t cap)
{
	assert(fd >= 0 && cap >= sizeof(packet) && unicast == (last == RENEWING));
	memcpy(out, packet, 240);
	out[0] = 2;
	store32(out + 16, ADDRESS);
	uint8_t options[] = {
		53,1,reply, 54,4,192,0,2,1, 1,4,255,255,255,0, 28,4,192,0,2,255,
		51,4,0,0,0,12, 58,4,0,0,0,5, 59,4,0,0,0,10,
		3,4,192,0,2,1, 6,8,192,0,2,10,192,0,2,11, 15,3,'l','a','b',
		119,11,3,'l','a','b',0,3,'d','e','v',192,0,
		121,13,0,192,0,2,1,24,198,51,100,192,0,2,12, 255
	};
	memcpy(out + 240, options, sizeof(options));
	return 240 + sizeof(options);
}

static int wait_event(struct pollfd *, nfds_t, const struct timespec *, const sigset_t *);
#define get_device device
#define open_client start_socket
#define transmit send_packet
#define receive_reply answer
#define ppoll wait_event
#define clock_gettime clock_now
#define main client_main
#include "udhcpc.c"
#undef main
#undef get_device
#undef open_client
#undef transmit
#undef receive_reply

static int wait_event(struct pollfd *p, nfds_t count, const struct timespec *t, const sigset_t *s)
{
	assert(count == 1 && s == &saved && tick < 1000);
	if (p->fd < 0) {
		++idle;
		if ((scenario == 6 || scenario == 7) && sent >= 2 && last == REQUESTING) {
			signal_event(SIGTERM);
			return 0;
		}
		if (scenario == 5) {
			if (idle == 1) signal_event(SIGUSR1); /* force renewal */
			else if (idle == 2) signal_event(SIGUSR2); /* release */
			else if (idle == 3) {
				assert(!t);
				signal_event(SIGUSR1); /* reacquire */
			} else signal_event(SIGTERM);
			return 0;
		}
		assert(t);
		tick += t->tv_sec;
		return 0;
	}
	if (scenario == 2 || (scenario == 3 && (last == RENEWING || last == REBINDING))) {
		tick += t->tv_sec;
		return 0;
	}
	if ((scenario == 3 || scenario == 4) && sent > 2 && last == SELECTING) {
		signal_event(SIGTERM);
		return 0;
	}
	reply = last == SELECTING ? OFFER : scenario == 4 ? NAK : ACK;
	p->revents = POLLIN;
	return 1;
}

static const char *var(const struct environment *e, const char *key)
{
	for (size_t i = 0; i < e->count; ++i) {
		size_t n = strlen(key);
		if (!strncmp(e->vars[i], key, n) && e->vars[i][n] == '=') return e->vars[i] + n + 1;
	}
	return "";
}

static void test_wire(void)
{
	/* Production transport remains compiled, but is never called. */
	(void)get_device;
	(void)open_client;
	(void)transmit;
	(void)receive_reply;
	struct client c;
	char *args[] = {"udhcpc", "-fnqR", "-iwlan0", "-T1", "-t", "3", "-A5"};
	assert(!options(&c, 7, args) && c.tries == 3 && c.interval == 1 && c.again == 5);
	assert(c.foreground && c.fail && c.quit && c.release && !strcmp(c.name, "wlan0"));
	assert(!strcmp(c.script, "/usr/lib/board/lease-apply"));
	args[2] = "-itwo words";
	assert(options(&c, 7, args));
	args[2] = "-ieth0";
	args[3] = "-T-1";
	assert(options(&c, 7, args));
	c.xid = 42;
	memcpy(c.mac, "client", 6);
	uint8_t frame[FRAME_BYTES];
	make_frame(frame, &c, SELECTING);
	assert(sum16(0, frame, 20) == 65535);
	assert(udp_sum(frame, frame + 20, sizeof(frame) - 20) == 65535);
	assert(!read32(frame + 12) && read32(frame + 16) == 0xffffffff);
	assert(read16(frame + 20) == 68 && read16(frame + 22) == 67);
	assert(!unpack(frame, sizeof(frame), 0)); /* ignore our own request */
	store16(frame + 20, 67);
	store16(frame + 22, 68);
	assert(!unpack(frame, sizeof(frame) - 1, 0));
	frame[29] ^= 1;
	assert(!unpack(frame, sizeof(frame), 0));
	frame[29] ^= 1;
	assert(unpack(frame, sizeof(frame), 0) == REQUEST_BYTES);
	assert(frame[242] == DISCOVER && read32(frame + 4) == c.xid && read16(frame + 10) == 0x8000);
	c.lease.ip = ADDRESS;
	c.lease.server = SERVER;
	request_packet(packet, &c, REQUESTING);
	struct reply r = {0};
	assert(parse_options(&r, packet + 240, sizeof(packet) - 240));
	assert(option32(&r, 50, 0) == ADDRESS && option32(&r, 54, 0) == SERVER);
	request_packet(packet, &c, RENEWING);
	r = (struct reply){0};
	assert(read32(packet + 12) == ADDRESS && parse_options(&r, packet + 240, sizeof(packet) - 240));
	assert(!r.opt[50] && !r.opt[54]);
	request_packet(packet, &c, RELEASED);
	r = (struct reply){0};
	assert(parse_options(&r, packet + 240, sizeof(packet) - 240));
	assert(r.opt[53][1] == RELEASE && option32(&r, 54, 0) == SERVER);

	uint8_t data[704];
	reply = ACK;
	int n = answer(1, 0, data, sizeof(data));
	assert(!parse_reply(&r, &c, data, 239));
	assert(!parse_reply(&r, &c, data, n - 2));
	for (int i = 0; i < 3; ++i) {
		const int fields[] = {4, 28, 236};
		data[fields[i]] ^= 1;
		assert(!parse_reply(&r, &c, data, n));
		data[fields[i]] ^= 1;
	}
	assert(parse_reply(&r, &c, data, n));
	assert(!accept_reply(&c, &r, SELECTING, 50));
	assert(accept_reply(&c, &r, REQUESTING, 50) == ACK);
	assert(c.lease.renew == 55 && c.lease.rebind == 60 && c.lease.expire == 62);
	struct environment e;
	hook_env(&e, &c, &r);
	assert(!strcmp(var(&e,"ip"),"192.0.2.2") && !strcmp(var(&e,"lease"),"12"));
	assert(!strcmp(var(&e,"subnet"),"255.255.255.0") && !strcmp(var(&e,"mask"),"24"));
	assert(!strcmp(var(&e,"router"),"192.0.2.1") && !strcmp(var(&e,"broadcast"),"192.0.2.255"));
	assert(!strcmp(var(&e,"dns"),"192.0.2.10 192.0.2.11"));
	assert(!strcmp(var(&e,"domain"),"lab") && !strcmp(var(&e,"search"),"lab dev.lab"));
	assert(!strcmp(var(&e,"staticroutes"),"0.0.0.0/0 192.0.2.1 198.51.100.0/24 192.0.2.12"));
	r.opt[119] = (const uint8_t[]){2,192,0};
	r.opt[121] = (const uint8_t[]){3,33,0,0};
	r.opt[15] = (const uint8_t[]){4,'x','\n','y','z'};
	hook_env(&e, &c, &r);
	assert(!*var(&e,"domain") && !*var(&e,"search") && !*var(&e,"staticroutes"));
	struct reply short_lease = r;
	short_lease.opt[51] = (const uint8_t[]){4,0,0,0,1};
	struct lease timers = {0};
	set_timers(&timers, &short_lease, 200);
	assert(timers.renew == 201 && timers.rebind == 201 && timers.expire == 201);
	r.server++;
	assert(!accept_reply(&c, &r, RENEWING, 60));
	assert(accept_reply(&c, &r, REBINDING, 60) == ACK);
	r.type = NAK;
	assert(accept_reply(&c, &r, RENEWING, 61) == NAK);
}

int main(int argc, char **argv)
{
	assert(argc == 3);
	test_wire();
	scenario = number(argv[1]);
	char *args[] = {"udhcpc", "-i", "wlan0", "-t2", "-T1", "-s", argv[2], "-f", NULL};
	if (scenario == 1 || scenario == 8) args[7] = "-fnq";
	if (scenario == 2) args[7] = "-fn";
	int rc = client_main(8, args, NULL);
	assert(rc == (scenario == 2 || scenario == 8));
	assert(events[0] == SELECTING && events[1] == (scenario == 2 ? SELECTING : REQUESTING));
	if (scenario <= 2) assert(sent == 2);
	if (scenario == 6) assert(sent == 5 && events[2] == RELEASED && tick == 20);
	if (scenario == 7) assert(sent == 2 && tick == 20);
	if (scenario == 8) assert(sent == 3 && events[2] == RELEASED && !tick);
	if (scenario == 3) assert(sent == 5 && events[2] == RENEWING && events[3] == REBINDING &&
				   events[4] == SELECTING && tick == 12);
	if (scenario == 4) assert(sent == 3 && tick == 3);
	if (scenario == 5) assert(sent == 6 && events[2] == RENEWING && events[3] == RELEASED &&
				   events[4] == SELECTING && events[5] == REQUESTING);
	return 0;
}
