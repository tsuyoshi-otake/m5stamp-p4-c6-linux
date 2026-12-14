/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Lightweight, allocation-free network watches formerly kept in bootsyncd's
 * shell loop.  Call once per second from the daemon's main loop.
 */
#ifndef BOOTSYNC_NETWORK_H
#define BOOTSYNC_NETWORK_H

void network_tick(void);

#endif /* BOOTSYNC_NETWORK_H */
