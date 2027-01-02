#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the freestanding Wi-Fi reader with synthetic ioctl and netlink replies."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile


MOCK = r'''
#include "info.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <linux/if.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>
#include <linux/sockios.h>

unsigned char scratch[8192] __attribute__((aligned(8)));
static const char *scenario;
static int sockets, closed, queries, received;
static unsigned sequence;
#define is(name) (!strcmp(scenario, name))
void emit(const void *p, size_t n) { fwrite(p, 1, n, stdout); }
void out(const char *s) { fputs(s, stdout); }
void number(unsigned n) { printf("%u", n); }
void hexbyte(unsigned n, int upper) { printf(upper ? "%02X" : "%02x", n); }
int close_fd(int fd) { assert(fd == 11 + closed++); return 0; }
int dir_ok(const char *p)
{
    assert(!strcmp(p, P("/sys/class/net")));
    return !is("no-sysfs");
}
int available(const char *p, int mode)
{
    assert(!strcmp(p, P("/sys/class/net/wlan0")) && mode == 0);
    return !is("no-wlan");
}

static int probe(unsigned cmd, struct ifreq *r)
{
    assert(!strcmp(r->ifr_name, "wlan0"));
    switch (cmd) {
    case SIOCGIFINDEX:
        if (is("gone")) return -ENODEV;
        r->ifr_ifindex = 7;
        return 0;
    case SIOCGIFFLAGS:
        r->ifr_flags = is("no-bcast") ? 0 : IFF_BROADCAST;
        return 0;
    case SIOCGIFHWADDR:
        memcpy(r->ifr_hwaddr.sa_data, "\x02\xab\x01\x23\xcd\xef", 6);
        return 0;
    case SIOCGIFADDR:
        if (is("no-ip")) return -EADDRNOTAVAIL;
        break;
    case SIOCGIFBRDADDR: assert(!is("no-bcast")); break;
    case SIOCGIFNETMASK: break;
    default: assert(0);
    }
    r->ifr_addr.sa_family = AF_INET;
    memcpy(r->ifr_addr.sa_data + 2, cmd == SIOCGIFADDR ? "\xc0\x00\x02\x17" :
           cmd == SIOCGIFBRDADDR ? "\xc0\x00\x02\xff" : "\xff\xff\xff\0", 4);
    return 0;
}

static unsigned n;
static void put(unsigned type, const void *p, unsigned len)
{
    struct nlattr a = {.nla_type = type, .nla_len = NLA_HDRLEN + len};
    memcpy(scratch+n, &a, sizeof(a));
    if (len) memcpy(scratch+n+NLA_HDRLEN, p, len);
    n += NLA_ALIGN(a.nla_len);
}

static void reply(unsigned type, unsigned index)
{
    unsigned start = n;
    struct nlmsghdr h = {.nlmsg_type = type, .nlmsg_seq = sequence,
                          .nlmsg_flags = queries == 2 ? NLM_F_MULTI : 0};
    n += NLMSG_HDRLEN;
    if (type == NLMSG_DONE) {
        if (is("interrupted")) h.nlmsg_flags |= NLM_F_DUMP_INTR;
        if (is("failed")) memset(scratch+n, 0xff, 4);
        n += 4;
    } else if (type == GENL_ID_CTRL) {
        scratch[n] = CTRL_CMD_NEWFAMILY;
        n += GENL_HDRLEN;
        uint16_t family = 42;
        put(CTRL_ATTR_FAMILY_ID, &family, 2);
        if (is("bad-size")) scratch[n-8] = 3;
    } else {
        scratch[n] = NL80211_CMD_NEW_SCAN_RESULTS;
        n += GENL_HDRLEN;
        put(NL80211_ATTR_IFINDEX, &index, 4);
        unsigned parent = n;
        put(NL80211_ATTR_BSS | NLA_F_NESTED, NULL, 0);
        unsigned state = is("auth") ? NL80211_BSS_STATUS_AUTHENTICATED :
                                      NL80211_BSS_STATUS_ASSOCIATED;
        put(NL80211_BSS_STATUS, &state, 4);
        put(NL80211_BSS_BSSID, "\x02\x03\xa1\x00\xff\x60", 6);
        unsigned char ies[] = {1,1,7, 0,4,'d','e','m','o'};
        if (is("escape")) memcpy(ies+5, " \n\\\377", 4);
        if (is("bad-ssid")) ies[4] = 33;
        put(NL80211_BSS_INFORMATION_ELEMENTS, ies, sizeof(ies));
        unsigned freq = 2412;
        put(NL80211_BSS_FREQUENCY, &freq, 4);
        uint16_t size = n-parent;
        memcpy(scratch+parent, &size, 2);
    }
    h.nlmsg_len = n-start;
    memcpy(scratch+start, &h, sizeof(h));
}

/* Validate the request against Linux headers, never issue a real syscall. */
long call6(long nr, long a, long b, long c, long d, long e, long f)
{
    if (nr == __NR_socket) {
        if (a == AF_INET) {
            assert(b == (SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC) && !c);
        } else {
            assert(a == AF_NETLINK && b == (SOCK_RAW|SOCK_NONBLOCK|SOCK_CLOEXEC));
            assert(c == NETLINK_GENERIC);
            if (is("no-nl")) return -EAFNOSUPPORT;
        }
        return 11 + sockets++;
    }
    if (nr == __NR_ioctl) {
        assert(a == 11);
        return probe(b, (void *)c);
    }
    assert(a == 12);
    struct sockaddr_nl *peer = (void *)e;
    if (nr == __NR_sendto) {
        assert(!d && f == sizeof(*peer) && peer->nl_family == AF_NETLINK);
        assert(!peer->nl_pid && !peer->nl_groups);
        struct nlmsghdr *h = (void *)b;
        struct genlmsghdr *g = NLMSG_DATA(h);
        struct nlattr *arg = (void *)((char *)g + GENL_HDRLEN);
        assert(h->nlmsg_len == c && (size_t)c == NLMSG_LENGTH(GENL_HDRLEN+NLA_ALIGN(arg->nla_len)));
        assert(g->version == 1);
        sequence = h->nlmsg_seq;
        if (++queries == 1) {
            assert(h->nlmsg_type == GENL_ID_CTRL && h->nlmsg_flags == NLM_F_REQUEST);
            assert(g->cmd == CTRL_CMD_GETFAMILY && arg->nla_type == CTRL_ATTR_FAMILY_NAME);
            assert(arg->nla_len == NLA_HDRLEN+8 && !memcmp(arg+1, "nl80211", 8));
        } else {
            assert(queries == 2 && h->nlmsg_type == 42);
            assert(h->nlmsg_flags == (NLM_F_REQUEST|NLM_F_DUMP));
            assert(g->cmd == NL80211_CMD_GET_SCAN && arg->nla_type == NL80211_ATTR_IFINDEX);
            unsigned index;
            memcpy(&index, arg+1, sizeof(index));
            assert(arg->nla_len == NLA_HDRLEN+4 && index == 7);
        }
        received = 0;
        return c;
    }
    assert(nr == __NR_recvfrom && (void *)b == scratch && c == sizeof(scratch));
    assert(d == MSG_TRUNC && *(unsigned *)f == sizeof(*peer));
    peer->nl_family = AF_NETLINK;
    memset(scratch, 0, sizeof(scratch));
    n = 0;
    assert(++received <= 32);
    if (queries == 1) reply(GENL_ID_CTRL, 0);
    else if (is("not-ready")) return -EAGAIN;
    else if (is("truncated")) return c+1;
    else if (is("flood") || (is("multipart") && received == 1)) reply(42, 9);
    else if (is("disconnected") || is("interrupted") || is("failed")) reply(NLMSG_DONE, 0);
    else {
        if (is("spoofed")) peer->nl_pid = 99;
        if (is("sequence")) sequence++;
        reply(42, 9); /* an unrelated BSS in the same datagram */
        reply(42, 7);
        reply(NLMSG_DONE, 0);
        if (is("short")) n = 7;
    }
    return n;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = argv[1];
    wifi();
    assert(closed == sockets);
    if (is("no-wlan")) assert(!sockets);
    else if (is("gone") || is("no-nl")) assert(sockets == 1 && !queries);
    else assert(sockets == 2 && queries == (is("bad-size") ? 1 : 2));
    return 0;
}
'''

HW = "wlan0     Link encap:Ethernet  HWaddr 02:AB:01:23:CD:EF  \n"
IP = "          inet addr:192.0.2.23  Bcast:192.0.2.255  Mask:255.255.255.0\n"
AP = "02:03:a1:00:ff:60 (on wlan0)\n"
LINK = "Connected to " + AP + "\tSSID: demo\n\tfreq: 2412.0\n"
CASES = {
    "connected": HW + IP + LINK,
    "no-sysfs": HW + IP + LINK,
    "no-wlan": "wlan0: not present\n",
    "gone": "wlan0: not present\n",
    "disconnected": HW + IP + "Not connected.\n",
    "auth": HW + IP + "Authenticated with " + AP + "Not connected.\n",
    "no-bcast": HW + IP.replace("  Bcast:192.0.2.255", "") + LINK,
    "no-ip": HW + LINK,
    "multipart": HW + IP + LINK,
    "escape": HW + IP + LINK.replace("demo", r"\x20\x0a\x5c\xff"),
    "bad-ssid": HW + IP + LINK.replace("\tSSID: demo\n", ""),
}
for case in ("no-nl", "bad-size", "spoofed", "short", "sequence", "not-ready",
             "interrupted", "failed", "truncated", "flood"):
    CASES[case] = HW + IP

with tempfile.TemporaryDirectory() as tmp:
    src = Path(sys.argv[1]).resolve()
    mock = Path(tmp) / "mock.c"
    exe = Path(tmp) / "test"
    mock.write_text(MOCK)
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O2",
                    '-DROOT="/mock"', "-I", src, src/"wifi.c", mock, "-o", exe],
                   check=True)
    for case, expected in CASES.items():
        actual = subprocess.check_output([exe, case], timeout=3, text=True)
        assert actual == expected, (case, actual, expected)
print(f"PASS: sysinfo wlan0, ioctl and nl80211 ({len(CASES)} synthetic cases)")
