// SPDX-License-Identifier: GPL-2.0-only
/* Standalone nl80211 TX-power limit helper for the locked link-reapply path. */
#include <limits.h>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define RX_SIZE 8192U
#define TX_SIZE 256U

struct request {
	_Alignas(struct nlmsghdr) unsigned char data[TX_SIZE];
	size_t length;
};

/* The family reply contains the entire nl80211 operations list. Keep
 * one aligned receive area off the small bFLT stack. */
static _Alignas(struct nlmsghdr) unsigned char buffer[RX_SIZE];
static const struct sockaddr_nl kernel = { .nl_family = AF_NETLINK };

static int parse_uint(const char *text, unsigned int *value)
{
	unsigned int result = 0;

	if (*text == '\0')
		return -1;
	for (; *text != '\0'; text++) {
		unsigned int digit;

		if (*text < '0' || *text > '9')
			return -1;
		digit = (unsigned int)(*text - '0');
		if (result > (UINT_MAX - digit) / 10U)
			return -1;
		result = result * 10U + digit;
	}
	*value = result;
	return 0;
}

static int request_start(struct request *request, uint16_t type, uint8_t command,
			 unsigned int sequence)
{
	struct nlmsghdr *header;
	struct genlmsghdr *genl;

	memset(request, 0, sizeof(*request));
	header = (struct nlmsghdr *)request->data;
	header->nlmsg_len = NLMSG_HDRLEN + GENL_HDRLEN;
	header->nlmsg_type = type;
	header->nlmsg_flags = NLM_F_REQUEST;
	header->nlmsg_seq = sequence;
	genl = (struct genlmsghdr *)(request->data + NLMSG_HDRLEN);
	genl->cmd = command;
	genl->version = 1;
	request->length = header->nlmsg_len;
	return 0;
}

static int request_attribute(struct request *request, uint16_t type,
			     const void *value, size_t value_length)
{
	struct nlattr *attribute;
	size_t length = NLA_HDRLEN + value_length;
	size_t aligned = NLA_ALIGN(length);

	if (length > UINT16_MAX || aligned > TX_SIZE - request->length)
		return -1;
	attribute = (struct nlattr *)(request->data + request->length);
	attribute->nla_type = type;
	attribute->nla_len = (uint16_t)length;
	memcpy((unsigned char *)attribute + NLA_HDRLEN, value, value_length);
	memset((unsigned char *)attribute + length, 0, aligned - length);
	request->length += aligned;
	((struct nlmsghdr *)request->data)->nlmsg_len = (uint32_t)request->length;
	return 0;
}

static int send_request(int fd, const struct request *request)
{
	ssize_t n = sendto(fd, request->data, request->length, 0,
			   (const struct sockaddr *)&kernel, sizeof(kernel));
	return n == (ssize_t)request->length ? 0 : -1;
}

/* The nlmsg_pid field in a reply can be our own port ID. Check the
 * originating socket address supplied by the kernel instead. */
static ssize_t receive(int fd)
{
	struct sockaddr_nl peer = { 0 };
	socklen_t size = sizeof(peer);
	ssize_t n = recvfrom(fd, buffer, sizeof(buffer), MSG_TRUNC,
			     (struct sockaddr *)&peer, &size);

	if (n < 0 || (size_t)n > sizeof(buffer) || size != sizeof(peer) ||
	    peer.nl_family != AF_NETLINK || peer.nl_pid != 0 || peer.nl_groups != 0)
		return -1;
	return n;
}

static int find_attribute(const unsigned char *data, size_t length, uint16_t type,
			  const void **value, size_t *value_length)
{
	while (length != 0) {
		const struct nlattr *attribute;
		size_t attribute_length;
		size_t aligned;

		if (length < NLA_HDRLEN)
			return -1;
		attribute = (const struct nlattr *)data;
		attribute_length = attribute->nla_len;
		aligned = NLA_ALIGN(attribute_length);
		if (attribute_length < NLA_HDRLEN || attribute_length > length ||
		    aligned > length)
			return -1;
		if (attribute->nla_type == type) {
			*value = data + NLA_HDRLEN;
			*value_length = attribute_length - NLA_HDRLEN;
			return 0;
		}
		data += aligned;
		length -= aligned;
	}
	return 1;
}

static int valid_header(const struct nlmsghdr *header, ssize_t received,
			unsigned int sequence, uint16_t type)
{
	if (received < (ssize_t)sizeof(*header) ||
	    header->nlmsg_len != (size_t)received ||
	    header->nlmsg_type != type || header->nlmsg_seq != sequence ||
	    (header->nlmsg_flags & NLM_F_MULTI) != 0)
		return -1;
	return 0;
}

static int valid_wlan0(const unsigned char *attributes, size_t attributes_length,
		       unsigned int expected_ifindex, int verify_power, int expected_power)
{
	const void *value;
	size_t value_length;
	uint32_t ifindex;
	int32_t power;

	if (find_attribute(attributes, attributes_length, NL80211_ATTR_IFINDEX,
			   &value, &value_length) != 0 || value_length != sizeof(ifindex))
		return -1;
	memcpy(&ifindex, value, sizeof(ifindex));
	if (ifindex != expected_ifindex ||
	    find_attribute(attributes, attributes_length, NL80211_ATTR_IFNAME,
			   &value, &value_length) != 0 || value_length != sizeof("wlan0") ||
	    memcmp(value, "wlan0", sizeof("wlan0")) != 0)
		return -1;
	if (!verify_power)
		return 0;
	if (find_attribute(attributes, attributes_length,
			   NL80211_ATTR_WIPHY_TX_POWER_LEVEL, &value, &value_length) != 0 ||
	    value_length != sizeof(power))
		return -1;
	memcpy(&power, value, sizeof(power));
	return power == expected_power ? 0 : -1;
}

static int receive_data(int fd, unsigned int sequence, uint16_t family,
			unsigned int ifindex, int verify_power, int power)
{
	const struct nlmsghdr *header = (const struct nlmsghdr *)buffer;
	const struct genlmsghdr *genl;
	ssize_t received = receive(fd);

	if (received < (ssize_t)(NLMSG_HDRLEN + GENL_HDRLEN) ||
	    valid_header(header, received, sequence, family) != 0)
		return -1;
	genl = (const struct genlmsghdr *)(buffer + NLMSG_HDRLEN);
	if (genl->cmd != NL80211_CMD_NEW_INTERFACE)
		return -1;
	return valid_wlan0(buffer + NLMSG_HDRLEN + GENL_HDRLEN,
		header->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN, ifindex, verify_power, power);
}

static int receive_ack(int fd, unsigned int sequence)
{
	const struct nlmsghdr *header = (const struct nlmsghdr *)buffer;
	const struct nlmsgerr *error;
	ssize_t received = receive(fd);

	if (received < (ssize_t)(NLMSG_HDRLEN + sizeof(*error)) ||
	    valid_header(header, received, sequence, NLMSG_ERROR) != 0 ||
	    header->nlmsg_len < NLMSG_HDRLEN + sizeof(*error))
		return -1;
	error = (const struct nlmsgerr *)(buffer + NLMSG_HDRLEN);
	return error->error == 0 ? 0 : -1;
}

static int resolve_family(int fd, unsigned int sequence, uint16_t *family)
{
	struct request request;
	const struct nlmsghdr *header = (const struct nlmsghdr *)buffer;
	const struct genlmsghdr *genl;
	const void *value;
	size_t value_length;
	ssize_t received;

	request_start(&request, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, sequence);
	if (request_attribute(&request, CTRL_ATTR_FAMILY_NAME, "nl80211", sizeof("nl80211")) != 0 ||
	    send_request(fd, &request) != 0)
		return -1;
	received = receive(fd);
	if (received < (ssize_t)(NLMSG_HDRLEN + GENL_HDRLEN) ||
	    valid_header(header, received, sequence, GENL_ID_CTRL) != 0)
		return -1;
	genl = (const struct genlmsghdr *)(buffer + NLMSG_HDRLEN);
	if (genl->cmd != CTRL_CMD_NEWFAMILY ||
	    find_attribute(buffer + NLMSG_HDRLEN + GENL_HDRLEN,
			   header->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN,
			   CTRL_ATTR_FAMILY_ID, &value, &value_length) != 0 ||
	    value_length != sizeof(*family))
		return -1;
	memcpy(family, value, sizeof(*family));
	return *family == 0 ? -1 : 0;
}

static int get_interface(int fd, uint16_t family, unsigned int sequence,
			 unsigned int ifindex, int verify_power, int power)
{
	struct request request;
	uint32_t index = ifindex;

	request_start(&request, family, NL80211_CMD_GET_INTERFACE, sequence);
	if (request_attribute(&request, NL80211_ATTR_IFINDEX,
			      &index, sizeof(index)) != 0 ||
	    send_request(fd, &request) != 0)
		return -1;
	return receive_data(fd, sequence, family, ifindex, verify_power, power);
}

static int set_power(int fd, uint16_t family, unsigned int sequence,
		     unsigned int ifindex, int power)
{
	struct request request;
	uint32_t index = ifindex;
	uint32_t setting = NL80211_TX_POWER_LIMITED;
	int32_t level = power;

	request_start(&request, family, NL80211_CMD_SET_WIPHY, sequence);
	if (request_attribute(&request, NL80211_ATTR_IFINDEX, &index, sizeof(index)) != 0 ||
	    request_attribute(&request, NL80211_ATTR_WIPHY_TX_POWER_SETTING,
			      &setting, sizeof(setting)) != 0 ||
	    request_attribute(&request, NL80211_ATTR_WIPHY_TX_POWER_LEVEL,
			      &level, sizeof(level)) != 0)
		return -1;
	((struct nlmsghdr *)request.data)->nlmsg_flags |= NLM_F_ACK;
	return send_request(fd, &request) == 0 ? receive_ack(fd, sequence) : -1;
}

int main(int argc, char **argv)
{
	struct sockaddr_nl address;
	struct timeval timeout = { 2, 0 };
	unsigned int ifindex;
	unsigned int dbm;
	unsigned int sequence = 0;
	uint16_t family;
	int fd;

	if (argc != 3 || parse_uint(argv[1], &ifindex) != 0 || ifindex == 0 || ifindex > INT_MAX ||
	    parse_uint(argv[2], &dbm) != 0 || dbm < 8 || dbm > 20)
		return 2;
	fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
	if (fd < 0)
		return 1;
	memset(&address, 0, sizeof(address));
	address.nl_family = AF_NETLINK;
	if (bind(fd, (const struct sockaddr *)&address, sizeof(address)) != 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0)
		goto fail;
	if (resolve_family(fd, ++sequence, &family) != 0)
		goto fail;
	if (get_interface(fd, family, ++sequence, ifindex, 0, 0) != 0)
		goto fail;
	if (set_power(fd, family, ++sequence, ifindex, (int)(dbm * 100U)) != 0)
		goto fail;
	if (get_interface(fd, family, ++sequence, ifindex, 1, (int)(dbm * 100U)) != 0)
		goto fail;
	(void)close(fd);
	return 0;
fail:
	(void)close(fd);
	return 1;
}
