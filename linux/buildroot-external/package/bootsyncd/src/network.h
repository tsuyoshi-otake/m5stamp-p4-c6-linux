/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BOOTSYNC_NETWORK_H
#define BOOTSYNC_NETWORK_H

#include <stdint.h>

enum {
	NET_REQUEST = 1, /* .es-netreq closed after write or moved into place */
	NET_LINK = 2,    /* link event or wifi-txpower.done updated */
	NET_POLL = 4,    /* either notification source unavailable */
};

/* Call at startup, on notifications and when due. Both times are absolute
 * CLOCK_MONOTONIC milliseconds. Events never count as health samples. */
uint64_t network_step(uint64_t now_ms, unsigned flags);

#endif /* BOOTSYNC_NETWORK_H */
