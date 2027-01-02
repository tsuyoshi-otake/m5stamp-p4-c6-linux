// SPDX-License-Identifier: GPL-2.0-only
/* Inputs for test-deep-sleep-contract.py, including the real shared ABI. */
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>
#include <stdarg.h>
#include <limits.h>
#ifdef _MSC_VER
#define __attribute__(a)
#endif
#include "deep_sleep.h"

typedef uint32_t u32;
typedef int32_t s32;
typedef int64_t s64;
typedef long ssize_t;
typedef long loff_t;
struct kobject { int unused; };
struct file { int unused; };
struct kobj_attribute { int unused; };
struct work_struct { int unused; };
struct notifier_block { int unused; };
struct timespec64 { s64 tv_sec; long tv_nsec; };
struct bin_attribute { size_t size; };

static unsigned long jiffies;
static u32 mode, seq, value, rtc_pins, level, wakeups, reboots, lp_stage_len;
static bool updating, running;
static struct sleep_request mailbox;
#undef SLEEP_REQUEST_PA
#define SLEEP_REQUEST_PA (&mailbox)
#define committed (mailbox.commit_word == SLEEP_REQUEST_COMMIT)
static struct timespec64 wall;
static u32 timing_seq, elapsed_ms, notifications;
static void capture_log(const char *format, ...)
{
	if (strstr(format, "reboot_notify_ms=")) {
		va_list args;
		va_start(args, format);
		timing_seq = va_arg(args, unsigned int);
		elapsed_ms = va_arg(args, unsigned int);
		va_end(args);
		notifications++;
	}
}

static u32 ieee_crc32(const void *data, size_t n)
{
	const unsigned char *p = data;
	u32 crc = ~0u;
	while (n--) {
		crc ^= *p++;
		for (int i = 0; i < 8; i++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
	}
	return ~crc;
}
#define lower_32_bits(n) ((u32)(n))
#define upper_32_bits(n) ((u32)((n) >> 32))
#define NSEC_PER_USEC 1000
#define WRITE_ONCE(p,v) ((p) = (v))
static char *lp_stage, ram[16384];
static char *lp_ram = ram, *lp_sys = ram;
static u32 lp_bytes = sizeof(ram);
static struct wake_info report;
static float temperature;
static struct { struct { u32 out; } ctrl; } LP_TSENS;
#define BIT(n) (1u << (n))
#define HZ 100
#define SYS_RESTART 1
#define NOTIFY_DONE 0
#define time_before(x, y) ((long)((x) - (y)) < 0)
#define time_after_eq(x, y) (!time_before(x, y))
#define mod_delayed_work(...) ((void)0)
#define cancel_delayed_work(...) ((void)0)
#define pr_info capture_log
#define jiffies_to_msecs(n) ((unsigned int)((n) * (1000 / HZ)))
#define pr_warn(...) ((void)0)
#define ktime_get_real_ts64(t) (*(t) = wall)
#define mailbox_writeback(...) ((void)0)
#define get_random_u32() (seq += 2)
#define orderly_reboot() (++reboots)
#define boot_update_pending() updating
#define mutex_lock(m) ((void)0)
#define mutex_unlock(m) ((void)0)
#define strim(s) (s)
#define kfree(p) free(p)
#define kmalloc(size, flags) malloc(size)
#define min_t(t, x, y) ((x) < (y) ? (x) : (y))
#define memcpy_toio(d, s, n) memcpy(d, s, n)
#define lp_running() running
#define lp_start(m, p, f) (-EINVAL)
#define lp_stop() (running = false)
#define writel(v, reg) (mode = 0)
/* The IDF linker places .shared_mem at the end of a full reserve image. */
#define CONFIG_ULP_COPROC_RESERVE_MEM 16384u
#define REG_READ(r) registration
#define LP_CORE_LL_WAKEUP_SOURCE_HP_CPU 1u
#define LP_CORE_LL_WAKEUP_SOURCE_LP_TIMER 2u
#define ULP_LP_CORE_WAKEUP_SOURCE_HP_CPU 1u
#define ULP_LP_CORE_WAKEUP_SOURCE_LP_TIMER 2u
#define lp_core_ll_get_wakeup_source() (running ? 2u : 0u)
#define ulp_lp_core_memory_shared_cfg_get() (&shared_cfg)
#define ulp_lp_core_run(cfg) (run_error)
static u32 registration, image_size = sizeof(ram);
static int run_error;
static struct { struct { unsigned ck_en_lp_core; } clk_en; } LPPERI;
static struct { uint64_t sleep_duration_us; } shared_cfg;
typedef struct { u32 wakeup_source; uint64_t lp_timer_sleep_duration_us; } ulp_lp_core_cfg_t;
#ifdef BOARD_TAB5
#define of_machine_is_compatible(name) (!strcmp(name, "m5stack,tab5"))
#else
#define of_machine_is_compatible(name) (!strcmp(name, "tsuyoshi-otake,stamp-p4"))
#endif
static u32 lp_mode(u32 *crc, u32 *bytes)
{
	if (bytes)
		*bytes = image_size;
	return mode;
}

static char *kstrndup_copy(const char *s, size_t n)
{
	char *copy = malloc(n + 1);
	memcpy(copy, s, n);
	copy[n] = 0;
	return copy;
}
#define kstrndup(s, n, flags) kstrndup_copy(s, n)
static int kstrtouint(const char *s, int base, u32 *result)
{
	char *end;
	*result = strtoul(s, &end, base);
	return end == s || *end ? -EINVAL : 0;
}
#define kstrtou32 kstrtouint
static char *split(char **p, const char *delim)
{
	char *s = *p, *end;
	if (!s)
		return NULL;
	end = s + strcspn(s, delim);
	if (*end) {
		*end = 0;
		*p = end + 1;
	} else {
		*p = NULL;
	}
	return s;
}
#define strsep split

typedef void *temperature_sensor_handle_t;
#define temperature_sensor_config_t int
#define TEMPERATURE_SENSOR_CONFIG_DEFAULT(a, b) 0
#define temperature_sensor_install(c, h) ((*(h) = ram), 0)
#define temperature_sensor_enable(h) 0
#define temperature_sensor_disable(h) 0
#define temperature_sensor_uninstall(h) 0
#define temperature_sensor_get_celsius(h, p) ((*(p) = temperature), 0)
#define temperature_sensor_ll_get_raw_value() value
#define ESP_OK 0
#define ets_printf(...) ((void)0)
#define esp_rom_delay_us(d) ((void)0)
#define esp_sleep_sub_mode_config(...) ((void)0)
#define esp_sleep_disable_wakeup_source(s) ((void)0)
#define rtc_gpio_init(p) ((rtc_pins |= BIT(p)), 0)
#define rtc_gpio_deinit(p) (rtc_pins &= ~BIT(p))
#define rtc_gpio_get_level(p) (level)
#define rtc_gpio_set_direction(p, c) 0
#define rtc_gpio_pullup_dis(p) 0
#define rtc_gpio_pulldown_dis(p) 0
#define rtc_gpio_pullup_en(p) 0
#define rtc_gpio_pulldown_en(p) 0
#define ulp_lp_core_stop() ((void)0)
#define ulp_lp_core_wakeup_main_processor() (++wakeups)

/* INSERT IMPLEMENTATION */

static int request(const char *s)
{
	return deep_sleep_store(NULL, NULL, s, strlen(s));
}

static void reset(void)
{
	sleep_prepare_cleanup();
	assert(!rtc_pins && !temp_sensor);
	mode = 0;
	running = updating = false;
	memset(&mailbox, 0, sizeof(mailbox));
	memset(&wall, 0, sizeof(wall));
	pending_state = SLEEP_IDLE;
}

static void gpio_tests(void)
{
	char buf[64];
	assert(wake_gpio_mask() == BOARD_SLEEP_WAKE_GPIO_MASK);
	for (unsigned pin = 0; pin < 16; ++pin) {
		for (unsigned hi = 0; hi < 2; ++hi) {
			for (unsigned timer = 0; timer < 2; ++timer) {
				reset();
				level = !hi;
				sprintf(buf, "pull=1 gpio=%u:%u timer_ms=%u", pin, hi, 12000 * timer);
				if (BIT(pin) & BOARD_SLEEP_WAKE_GPIO_MASK) {
					assert(request(buf) > 0);
					assert(check_request(&pending, false) == SLEEP_SKIP_NONE);
					assert(rtc_pins == BIT(pin));
				} else {
					assert(request(buf) == -EINVAL);
					assert(pending_state == SLEEP_IDLE);
				}
			}
		}
	}
	reset();
	assert(request("gpio=4:0,9:1 timer_ms=1") == -EINVAL);
}

static void temp_tests(u32 raw, float now)
{
	const char *bad[] = { "temp_above=125", "temp_below=-40",
		"temp_below=-40 temp_above=75 timer_ms=12000 pull=1 gpio=4:0" };
	level = 1;
	temperature = now;
	value = raw;
	for (unsigned i = 0; i < 3; i++) {
		reset();
		assert(request(bad[i]) > 0);
		assert(check_request(&pending, false) == SLEEP_SKIP_TEMP_RANGE);
	}
	reset();
	assert(request("temp_above=10 gpio=4:0 pull=1") > 0);
	assert(check_request(&pending, false) == SLEEP_SKIP_TEMP_ACTIVE);
	reset();
	assert(request("temp_above=75 pull=1 timer_ms=12000") > 0);
	assert(check_request(&pending, false) == SLEEP_SKIP_NONE);
	assert(temp_high_raw > raw && temp_high_raw <= 255);
	wakeups = streak_high = streak_low = why = 0;
	LP_TSENS.ctrl.out = high_raw = temp_high_raw;
	tick();
	assert(!wakeups);
	tick();
	assert(wakeups == 1 && why == 2);
	reset();
}

/* Reference a fresh mailbox at every reset. Only the boot shim consumes
 * an accepted record. This test never requests a physical reboot. */
static void notification_tests(void)
{
	reset();
	notifications = 0;
	jiffies = ULONG_MAX - 2 * HZ;
	assert(request("timer_ms=12000") > 0);
	u32 first = pending.seq;
	assert(!committed && mailbox.seq == first && mailbox.timer_ms == 12000);
	assert(request("timer_ms=7000") == -EBUSY);
	assert(control_store(NULL, NULL, "start mode=sleep", 16) == -EBUSY);
	assert(control_store(NULL, NULL, "restart mode=always", 19) == -EBUSY);
	jiffies += 3 * HZ;
	sleep_timeout_work(NULL);
	sleep_reboot_notify(NULL, 0, NULL);
	assert(!committed && !notifications);
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(committed && mailbox.seq == first && !mailbox.wall_sec_lo);
	assert(timing_seq == first && elapsed_ms == 3000 && notifications == 1);
	assert(mailbox.record_crc32 == ieee_crc32(&mailbox, offsetof(struct sleep_request, record_crc32)));
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(notifications == 1 && committed);

	reset();
	assert(request("timer_ms=1") > 0);
	jiffies = pending_deadline;
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(!committed && pending_state == SLEEP_IDLE && elapsed_ms == 60000);
	assert(request("timer_ms=2") > 0);
	sleep_timeout_work(NULL);
	assert(pending_state == SLEEP_REBOOT_WAIT && !committed);
	jiffies = pending_deadline - 1;
	wall.tv_sec = 1800000000;
	wall.tv_nsec = 123456789;
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(committed && mailbox.timer_ms == 2 && mailbox.wall_sec_lo == 1800000000);
	assert(mailbox.wall_usec == 123456 && elapsed_ms == 60000 - 1000 / HZ);
	assert(mailbox.record_crc32 == ieee_crc32(&mailbox, offsetof(struct sleep_request, record_crc32)));

	reset();
	assert(request("timer_ms=1000") > 0);
	jiffies = pending_deadline;
	sleep_timeout_work(NULL);
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(!committed && pending_state == SLEEP_IDLE && notifications == 3);
	assert(request("timer_ms=2000") > 0);
	updating = true;
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(!committed && pending_state == SLEEP_IDLE && notifications == 4);
	reset();
}

static void pending_tests(void)
{
	struct bin_attribute attr = { 512 };
	char data[] = "x";
	reset();
	assert(program_write(NULL, NULL, &attr, data, 0, 1) == 1);
	assert(memory_write(NULL, NULL, &attr, data, 0, 1) == 1);
	assert(request("timer_ms=12000 pull=1") > 0);
	u32 first = pending.seq;
	assert(!committed && request("timer_ms=7000") == -EBUSY);
	assert(first == pending.seq && pending.timer_ms == 12000);
	assert(control_store(NULL, NULL, "stop", 4) == -EBUSY);
	assert(program_write(NULL, NULL, &attr, "y", 0, 1) == -EBUSY);
	assert(memory_write(NULL, NULL, &attr, "y", 0, 1) == -EBUSY);
	assert(lp_stage[0] == 'x' && ram[0] == 'x');
	jiffies += 59 * HZ;
	sleep_timeout_work(NULL);
	assert(pending_state == SLEEP_REBOOT_WAIT);
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(committed);
	jiffies += 2 * HZ;
	sleep_timeout_work(NULL);
	assert(committed && pending_state == SLEEP_REBOOT_RUNNING);
	reset();
	assert(request("timer_ms=1") > 0);
	jiffies += 61 * HZ;
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(!committed && pending_state == SLEEP_IDLE);
	assert(request("timer_ms=2") > 0);
	jiffies += 61 * HZ;
	sleep_timeout_work(NULL);
	assert(!committed && pending_state == SLEEP_IDLE);
	assert(request("timer_ms=3") > 0);
	sleep_timeout_work(NULL);
	assert(pending_state == SLEEP_REBOOT_WAIT);
	updating = true;
	sleep_reboot_notify(NULL, SYS_RESTART, NULL);
	assert(!committed && pending_state == SLEEP_IDLE);
	reset();
	mode = LP_MODE_ALWAYS;
	registration = (LP_PROGRAM_MAGIC << 24) | (mode << 22) | image_size;
	assert(request("timer_ms=0 pull=1") == -EINVAL);
	running = true;
	assert(request("timer_ms=0 pull=1") > 0);
	assert(!lp_request_valid(&pending));
	LPPERI.clk_en.ck_en_lp_core = 1;
	assert(lp_request_valid(&pending));
	assert(check_request(&pending, false) == SLEEP_SKIP_NONE);
	running = false;
	assert(check_request(&pending, false) == SLEEP_SKIP_LP_UNAVAILABLE);
	pending.timer_ms = 12000;
	assert(check_request(&pending, false) == SLEEP_SKIP_LP_UNAVAILABLE);
	running = true;
	assert(control_store(NULL, NULL, "stop", 4) == -EBUSY && running);
	reset();
	mode = LP_MODE_SLEEP;
	assert(request("timer_ms=0 pull=1") > 0);
	assert(pending.flags & SLEEP_FLAG_LP_RUN);
	assert(!lp_request_valid(&pending)); /* stale always registration */
	registration = (LP_PROGRAM_MAGIC << 24) | (mode << 22) | image_size;
	assert(lp_request_valid(&pending));
	run_error = 1;
	assert(!lp_user_start());
	run_error = 0;
	assert(lp_user_start());
	registration++;
	assert(!lp_request_valid(&pending) && !lp_user_start());
	image_size++;
	assert(!lp_sleep_ready(SLEEP_FLAG_LP_RUN));
	image_size = 0;
	assert(!lp_sleep_ready(SLEEP_FLAG_LP_RUN));
	reset();
	free(lp_stage);
}

int main(void)
{
	gpio_tests();
	temp_tests(146, 39.7f);
	temp_tests(125, 32.9f);
	notification_tests();
	pending_tests();
	return 0;
}
