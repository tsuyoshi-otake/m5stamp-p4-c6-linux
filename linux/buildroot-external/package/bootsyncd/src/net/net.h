// SPDX-License-Identifier: GPL-2.0-only
#ifndef S40_NET_H
#define S40_NET_H
#include <sys/types.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#ifndef ROOT
#define ROOT ""
#endif
#define RUN ROOT "/run/"
#define WLAN ROOT "/sys/class/net/wlan0/"
#define WPA_DEFAULT ROOT "/etc/board/wpa_supplicant.conf"
#define DONE RUN ".netapply.done"
/* Fixed paths. Tests supply ROOT at compile time. Command arguments are
 * always literal argv entries. Process functions expect absolute paths. */
int read_line(const char *path, char *out, size_t cap); /* first line, trim CR/LF, 0=OK */
int put_file(const char *path, const char *data); /* atomic, 0600, no added newline */
int read_int(const char *path); /* 0 on error */
void note(const char *fmt, ...) __attribute__((format(printf,1,2)));
void wait_seconds(unsigned int sec);
int command(const char *const *argv, char *out, size_t cap); /* 0=OK, NULL discards */
pid_t background(const char *const *argv); /* -1 failure */
#define CMD(...) command((const char *const[]){__VA_ARGS__,NULL}, NULL, 0)
#define CAPTURE(buf,sz,...) command((const char *const[]){__VA_ARGS__,NULL},buf,sz)
#define SPAWN(...) background((const char *const[]){__VA_ARGS__,NULL})
int process(const char *name, int sig); /* boolean if found, sig 0 check, else signal all */
int wlan_present(void);
int has_ip(void);
int set_iface(const char *name, const char *ip, const char *mask, int up); /* NULL leaves unchanged */
void clear_wpa(void); /* remove stale socket files */
int c6_reinit(void); /* stop_wpa + down + re-init, 0 on success */
const char *select_cfg(void);
int setting(const char *file,const char *key,char *out,size_t cap); /* 0 incl missing key (""); strip spaces, -1 file error */
extern const char *conf; /* resolved wpa config */
int select_conf(void); /* resolves cfg, generates wpa, hostname stored; returns 1 for AP, else 0 */
void apply_channel(void); /* may update conf */
void conf_ssid(char *out,size_t cap); /* read from conf */
int apply_country(int live); /* 0 if region applied, nonzero otherwise */
void txpower_apply(const char *phase); /* pre/up/live; call select_cfg() */
void stop_wpa(void);
void stop_udhcpd(void);
void connect_wifi(int is_ap); /* includes country */
int apply_wpa_hup(void); /* select_conf; 0 if success */
void wifi_link(void);
void ap_dhcp_status(void);
int command_pass(const char *const *argv);
int stream_command(const char *const *argv, void (*line)(const char *,void *), void *arg);
struct settings { char ssid[128], psk[128], mode[32], pmf[32], hostname[256]; };
int wifi_config(const char *path, struct settings *out);
void boot_hostname(void);
void set_host(const char *hostname);
void set_debug(void);
int load_sdio(void);
int net_acquire(void);
int net_owns(void);
int net_unlock(void);
int c6_link_ok(void);
int c6_rebind(int dead);
int still_owner(void);
int reset_pulse(void);
int write_node(const char *file, const char *value);
#ifdef TAB5
int wifi_ntp_sync(const char *host);
int stock_recovery(const char *action, const char *dir);
#endif
#define LOCK RUN ".netapply.lock"
#define STOCK RUN ".c6-stock-restore"
extern int stock_owner;
int reserved(void);
int dispatch(char *keys, int single);
int reload_network(void);
void stop_network(void);
int start_network(void);
void report_reset(void);
int recover_link(int single);
#endif
