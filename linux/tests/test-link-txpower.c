// SPDX-License-Identifier: GPL-2.0-only
/* Host test for the standalone nl80211 TX-power helper.  No real netlink. */
#include <errno.h>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static _Alignas(struct nlmsghdr) unsigned char sent[4][256];
static unsigned int sent_count;
static unsigned int response_step;
static unsigned int reported_ifindex = 23;
static int reported_power = 1100;
static int ack_error;
static int wrong_peer, truncated;

#define socket test_socket
#define bind test_bind
#define setsockopt test_setsockopt
#define sendto test_sendto
#define recvfrom test_recvfrom
#define close test_close
#define main txpower_program
#include "../buildroot-external/package/bootsyncd/src/txpower.c"
#undef main
#undef close
#undef recvfrom
#undef sendto
#undef setsockopt
#undef bind
#undef socket

static void fail(const char *message)
{
	fprintf(stderr, "FAIL: %s\n", message);
	exit(1);
}

static void add_attribute(unsigned char *buffer, size_t *length, uint16_t type,
			  const void *value, size_t value_length)
{
	struct nlattr *attribute = (struct nlattr *)(buffer + *length);
	size_t attribute_length = NLA_HDRLEN + value_length;
	size_t aligned = NLA_ALIGN(attribute_length);

	attribute->nla_type = type;
	attribute->nla_len = (uint16_t)attribute_length;
	memcpy(buffer + *length + NLA_HDRLEN, value, value_length);
	memset(buffer + *length + attribute_length, 0, aligned - attribute_length);
	*length += aligned;
}

static ssize_t reply_interface(void *buffer, size_t size, int include_power)
{
	const struct nlmsghdr *request = (const struct nlmsghdr *)sent[response_step];
	struct nlmsghdr *header = buffer;
	struct genlmsghdr *genl;
	size_t length = NLMSG_HDRLEN + GENL_HDRLEN;
	uint32_t ifindex = reported_ifindex;
	int32_t power = reported_power;

	if (size < 128)
		return -1;
	memset(buffer, 0, size);
	header->nlmsg_pid = 27; /* Kernel replies can carry our port ID. */
	header->nlmsg_type = 42;
	header->nlmsg_seq = request->nlmsg_seq;
	genl = (struct genlmsghdr *)((unsigned char *)buffer + NLMSG_HDRLEN);
	genl->cmd = NL80211_CMD_NEW_INTERFACE;
	add_attribute(buffer, &length, NL80211_ATTR_IFINDEX, &ifindex, sizeof(ifindex));
	add_attribute(buffer, &length, NL80211_ATTR_IFNAME, "wlan0", sizeof("wlan0"));
	if (include_power)
		add_attribute(buffer, &length, NL80211_ATTR_WIPHY_TX_POWER_LEVEL,
			      &power, sizeof(power));
	header->nlmsg_len = (uint32_t)length;
	return (ssize_t)length;
}

int test_socket(int domain, int type, int protocol)
{
	return domain == AF_NETLINK && type == SOCK_RAW && protocol == NETLINK_GENERIC ? 7 : -1;
}

int test_bind(int fd, const struct sockaddr *address, socklen_t length)
{
	const struct sockaddr_nl *netlink = (const struct sockaddr_nl *)address;

	return fd == 7 && length == sizeof(*netlink) && netlink->nl_family == AF_NETLINK ? 0 : -1;
}

int test_setsockopt(int fd, int level, int option, const void *value, socklen_t length)
{
	const struct timeval *timeout = value;

	return fd == 7 && level == SOL_SOCKET && (option == SO_RCVTIMEO || option == SO_SNDTIMEO) &&
		length == sizeof(*timeout) && timeout->tv_sec == 2 && timeout->tv_usec == 0 ? 0 : -1;
}

ssize_t test_send(int fd, const void *buffer, size_t length, int flags)
{
	if (fd != 7 || flags != 0 || sent_count >= 4 || length > sizeof(sent[0]))
		return -1;
	memcpy(sent[sent_count++], buffer, length);
	return (ssize_t)length;
}

ssize_t test_sendto(int fd, const void *buffer, size_t length, int flags,
		    const struct sockaddr *address, socklen_t address_length)
{
	const struct sockaddr_nl *netlink = (const struct sockaddr_nl *)address;

	if (address_length != sizeof(*netlink) || netlink->nl_family != AF_NETLINK ||
	    netlink->nl_pid != 0 || netlink->nl_groups != 0)
		return -1;
	return test_send(fd, buffer, length, flags);
}

ssize_t test_recv(int fd, void *buffer, size_t size, int flags)
{
	const struct nlmsghdr *request;
	struct nlmsghdr *header;
	struct nlmsgerr *error;
	size_t length;
	uint16_t family = 42;

	if (fd != 7 || flags != 0 || response_step >= sent_count)
		return -1;
	request = (const struct nlmsghdr *)sent[response_step];
	if (response_step == 0) {
		if (size < 64)
			return -1;
		memset(buffer, 0, size);
		header = buffer;
		header->nlmsg_type = GENL_ID_CTRL;
		header->nlmsg_seq = request->nlmsg_seq;
		length = NLMSG_HDRLEN + GENL_HDRLEN;
		((struct genlmsghdr *)((unsigned char *)buffer + NLMSG_HDRLEN))->cmd = CTRL_CMD_NEWFAMILY;
		add_attribute(buffer, &length, CTRL_ATTR_FAMILY_ID, &family, sizeof(family));
		header->nlmsg_len = (uint32_t)length;
	} else if (response_step == 1) {
		length = (size_t)reply_interface(buffer, size, 0);
	} else if (response_step == 2) {
		if (size < NLMSG_HDRLEN + sizeof(*error))
			return -1;
		memset(buffer, 0, size);
		header = buffer;
		header->nlmsg_len = NLMSG_HDRLEN + sizeof(*error);
		header->nlmsg_type = NLMSG_ERROR;
		header->nlmsg_seq = request->nlmsg_seq;
		error = (struct nlmsgerr *)((unsigned char *)buffer + NLMSG_HDRLEN);
		error->error = ack_error;
		length = header->nlmsg_len;
	} else {
		length = (size_t)reply_interface(buffer, size, 1);
	}
	response_step++;
	return (ssize_t)length;
}

ssize_t test_recvfrom(int fd, void *buffer, size_t size, int flags,
		      struct sockaddr *address, socklen_t *address_length)
{
	struct sockaddr_nl *netlink = (struct sockaddr_nl *)address;

	if (address == NULL || address_length == NULL || *address_length < sizeof(*netlink) ||
	    flags != MSG_TRUNC)
		return -1;
	memset(netlink, 0, sizeof(*netlink));
	netlink->nl_family = AF_NETLINK;
	netlink->nl_pid = wrong_peer ? 27 : 0;
	if (truncated) return (ssize_t)size + 1;
	*address_length = sizeof(*netlink);
	return test_recv(fd, buffer, size, 0);
}

int test_close(int fd)
{
	return fd == 7 ? 0 : -1;
}

static const struct nlattr *attribute(const struct nlmsghdr *header, uint16_t type)
{
	const unsigned char *cursor = (const unsigned char *)header + NLMSG_HDRLEN + GENL_HDRLEN;
	size_t length = header->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;

	while (length >= NLA_HDRLEN) {
		const struct nlattr *item = (const struct nlattr *)cursor;
		size_t aligned = NLA_ALIGN(item->nla_len);

		if (item->nla_len < NLA_HDRLEN || aligned > length)
			return NULL;
		if (item->nla_type == type)
			return item;
		cursor += aligned;
		length -= aligned;
	}
	return NULL;
}

static void reset(void)
{
	memset(sent, 0, sizeof(sent));
	sent_count = 0;
	response_step = 0;
	reported_ifindex = 23;
	reported_power = 1100;
	ack_error = 0;
	wrong_peer = truncated = 0;
}

static int run(const char *ifindex, const char *dbm)
{
	char *arguments[] = { (char *)"txpower", (char *)ifindex, (char *)dbm, NULL };

	return txpower_program(3, arguments);
}

int main(void)
{
	const struct nlmsghdr *set;
	const struct nlattr *item;
	uint32_t setting;
	int32_t level;

	reset();
	if (run("23", "11") != 0 || sent_count != 4)
		fail("valid transaction failed");
	set = (const struct nlmsghdr *)sent[2];
	if (set->nlmsg_type != 42 || set->nlmsg_flags != (NLM_F_REQUEST | NLM_F_ACK) ||
	    ((const struct genlmsghdr *)(sent[2] + NLMSG_HDRLEN))->cmd != NL80211_CMD_SET_WIPHY)
		fail("SET_WIPHY request is wrong");
	item = attribute(set, NL80211_ATTR_WIPHY_TX_POWER_SETTING);
	if (item == NULL || item->nla_len != NLA_HDRLEN + sizeof(setting))
		fail("missing TX power setting");
	memcpy(&setting, (const unsigned char *)item + NLA_HDRLEN, sizeof(setting));
	item = attribute(set, NL80211_ATTR_WIPHY_TX_POWER_LEVEL);
	if (item == NULL || item->nla_len != NLA_HDRLEN + sizeof(level))
		fail("missing TX power level");
	memcpy(&level, (const unsigned char *)item + NLA_HDRLEN, sizeof(level));
	if (setting != NL80211_TX_POWER_LIMITED || level != 1100)
		fail("wrong TX power attributes");
	if (attribute((const struct nlmsghdr *)sent[1], NL80211_ATTR_IFINDEX) == NULL ||
	    attribute((const struct nlmsghdr *)sent[3], NL80211_ATTR_IFINDEX) == NULL)
		fail("interface validation or verification request missing");

	reset();
	reported_ifindex = 24;
	if (run("23", "11") == 0 || sent_count != 2)
		fail("mismatched wlan0 index was accepted");
	reset();
	reported_power = 1000;
	if (run("23", "11") == 0 || sent_count != 4)
		fail("unverified power was accepted");
	reset();
	ack_error = -EPERM;
	if (run("23", "11") == 0 || sent_count != 3)
		fail("kernel SET error was accepted");
	reset();
	if (run("23x", "11") != 2 || sent_count != 0 || run("23", "7") != 2 ||
	    sent_count != 0 || run("0", "11") != 2 || sent_count != 0)
		fail("invalid arguments reached netlink");
	reset();
	wrong_peer = 1;
	if (run("23", "11") == 0 || sent_count != 1)
		fail("non-kernel reply was accepted");
	reset();
	truncated = 1;
	if (run("23", "11") == 0 || sent_count != 1)
		fail("truncated family reply was accepted");
	puts("PASS: nl80211 TX power helper");
	return 0;
}
