/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef M5_CONFIG_H
#define M5_CONFIG_H
#ifndef M5_TAB5
#define M5_TAB5 0
#endif
int cfg_known(const char *key);
int cfg_present(const char *key);
int cfg_secret(const char *key);
const char *cfg_explain(const char *key);
const char *cfg_file(const char *key);
const char *cfg_env(const char *name, const char *fallback);
int cfg_is_ssh(void);
int cfg_recovery_console(void);
void cfg_refresh(void);
const char *cfg_get(const char *key, const char *fallback);
const char *cfg_display(const char *key);
#endif
