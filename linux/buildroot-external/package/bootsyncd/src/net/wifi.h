// SPDX-License-Identifier: GPL-2.0-only
#ifndef S40_WIFI_H
#define S40_WIFI_H

#include "net.h"

#define IW_BIN ROOT "/usr/sbin/iw"
#define RESPAWN_BIN ROOT "/usr/sbin/respawn"
#define DHCP_SERVER ROOT "/usr/sbin/udhcpd"
#define DHCP_SUP RUN ".es-udhcpd-sup"
#define STATUS_BIN ROOT "/usr/sbin/update-status"

void ssh_restart(void);
int wifi_status(const char *state, const char *ip, const char *mask,
		const char *gw, const char *ssid, const char *mode);
void start_wpa(void);
int save_supervisor(const char *path, pid_t pid);
void start_ap(void);

#endif
