// SPDX-License-Identifier: GPL-2.0-only
/* One blocking m5-key process per VT event, no command substitution,
 * password scratch file or polling in either terminal mode. */
#include "ui.h"
#include "config.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t interrupted, helper;
static int touch, have_tty, secret_mode;
static struct termios original;
static const char *m5key;
static int page, keep_page, per_page = 8, ordinal, header, choice;
static char back[16];
static struct slot { char id[8], label[36]; } slots[8];
static void (*preview)(int, int);

int ui_touch(void) { return touch; }
int ui_stopped(void) { return interrupted != 0; }
int ui_choice_index(void) { return choice; }
void ui_preview(void (*fn)(int, int)) { preview = fn; }

static void stop(int sig)
{
	int saved = errno;
	interrupted = sig;
	if (helper > 0) kill(helper, SIGTERM);
	errno = saved;
}

static int echo_mode(int hide)
{
	secret_mode = hide;
	if (!have_tty) return isatty(0) ? -1 : 0;
	struct termios t = original;
	if (hide) t.c_lflag &= ~(ECHO | ECHONL);
	int r;
	do r = tcsetattr(0, TCSANOW, &t); while (r < 0 && errno == EINTR);
	return r;
}

int ui_read_attr(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, cap - 1);
	close(fd);
	if (n < 0) return -1;
	while (n && (buf[n-1] == '\r' || buf[n-1] == '\n')) --n;
	buf[n] = 0;
	return 0;
}

static void delay(int ticks)
{
	fflush(stdout);
	if (*cfg_env("M5CFG_SPIN", "")) return;
	struct timespec ts = { ticks / 5, (ticks % 5) * 200000000L };
	while (!interrupted && nanosleep(&ts, &ts) && errno == EINTR) {}
}

void ui_flash(void) { delay(1); }

/* The vfork child has its own descriptor table. Do not run stdio, change
 * parent storage, or return through the parent's C frames before exec. */
static pid_t start_key(int *fds, int quiet, int probe)
{
	char *args[] = {(char *)m5key, probe ? "probe" : NULL, NULL};
	pid_t pid = vfork();
	if (!pid) {
		close(fds[0]);
		if (dup2(fds[1], 1) < 0 || (quiet >= 0 && dup2(quiet, 2) < 0))
			_exit(126);
		close(fds[1]);
		if (quiet >= 0) close(quiet);
		execv(m5key, args);
		_exit(127);
	}
	return pid;
}

static int read_key(int probe, char *text, size_t cap)
{
	int fds[2], status;
	fflush(stdout);
	if (interrupted) return 1;
	if (pipe(fds)) return 2;
	int quiet = open("/dev/null", O_WRONLY);
	pid_t pid = start_key(fds, quiet, probe);
	if (quiet >= 0) close(quiet);
	close(fds[1]);
	if (pid < 0) { close(fds[0]); return 2; }
	helper = pid;
	if (interrupted) kill(pid, SIGTERM);
	size_t used = 0;
	while (!interrupted && used < cap - 1) {
		ssize_t n = read(fds[0], text + used, cap - 1 - used);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		used += n;
	}
	close(fds[0]);
	pid_t waited;
	do waited = waitpid(pid, &status, 0); while (waited < 0 && errno == EINTR);
	helper = 0;
	/* If the child died with the VT raw, restore the enclosing mode. */
	if (echo_mode(secret_mode) && secret_mode) return 1;
	if (interrupted || waited != pid) return 1;
	if (!WIFEXITED(status) || WEXITSTATUS(status) >= 126) return 2;
	if (WEXITSTATUS(status)) return 1;
	if (probe) return 0;
	if (used < 2 || text[used-1] != '\n') return 2;
	text[used-1] = 0;
	return 0;
}

int ui_init(void)
{
	struct sigaction action = { .sa_handler = stop };
	sigemptyset(&action.sa_mask);
	if (sigaction(SIGINT, &action, NULL) || sigaction(SIGHUP, &action, NULL) ||
	    sigaction(SIGTERM, &action, NULL)) return -1;
	have_tty = tcgetattr(0, &original) == 0;
	if (cfg_is_ssh()) return 0;
	m5key = cfg_env("M5CFG_M5_KEY", "/usr/bin/m5-key");
	if (!*cfg_env("M5CFG_FORCE_TOUCH", "")) {
		char path[96];
		ssize_t n = readlink("/proc/self/fd/0", path, sizeof(path)-1);
		if (!have_tty || n <= 8 || memcmp(path, "/dev/tty", 8) || access(m5key, X_OK))
			return 0;
		for (ssize_t i = 8; i < n; i++) if (path[i] < '0' || path[i] > '9') return 0;
		for (int i = 0; ; i++) {
			int rc = read_key(1, path, sizeof(path));
			if (!rc) break;
			if (rc != 2 || i == 3) return 0;
			delay(25);
		}
	}
	int n = atoi(cfg_env("M5CFG_TPP", "8"));
	if (n >= 1 && n <= 8) per_page = n;
	touch = 1;
	ui_colors_begin();
	return 0;
}

void ui_cleanup(void)
{
	if (have_tty) echo_mode(0);
	if (touch) {
		ui_colors_end();
		ui_clear();
		touch = 0;
	}
	fflush(stdout);
}

static int coord(const char **ptr)
{
	const char *p = *ptr;
	if (*p < '0' || *p > '9') return -1;
	int r = *p++ - '0';
	if (*p >= '0' && *p <= '9') r = r * 10 + (*p++ - '0');
	*ptr = p;
	return r;
}

int ui_event_read(struct ui_event *ev)
{
	char text[32];
	for (int i = 0; i < 30 && !interrupted; ++i) {
		int rc = read_key(0, text, sizeof(text));
		if (rc == 1) return -1;
		if (rc == 2) {
			ui_msg("  busy (low memory), tap again");
			delay(25);
			continue;
		}
		ev->row = ev->col = -1;
		ev->key[0] = 0;
		if (!strncmp(text, "K ", 2) && strlen(text+2) < sizeof(ev->key)) {
			strcpy(ev->key, text+2);
		} else if (!strncmp(text, "T ", 2)) {
			const char *p = text+2;
			int row = coord(&p);
			if (*p == ' ') {
				++p;
				int col = coord(&p);
				if (!*p && row >= 0 && row < 22 && col >= 0 && col < 80) {
					ev->row = row;
					ev->col = col;
				}
			}
		}
		return 0;
	}
	return -1;
}

void ui_clear(void)
{
	fputs("\033[0m\033[2J\033[H", stdout);
	ordinal = header = 0;
	if (!keep_page) page = 0;
	keep_page = 0;
	strcpy(back, "back");
	memset(slots, 0, sizeof(slots));
}

void ui_message_area(void)
{
	if (touch) printf("\033[%d;1H\033[J", UI_MSG + 1);
	fflush(stdout);
}

/* Do not let a config value move the panel cursor or change the VT palette. */
static void format(char *buf, size_t cap, const char *fmt, va_list ap)
{
	vsnprintf(buf, cap, fmt, ap);
	for (char *p = buf; *p; ++p)
		if ((unsigned char)*p < 32 || *p == 127) *p = ' ';
}

void ui_say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (touch) {
		char buf[81];
		format(buf, sizeof(buf), fmt, ap);
		if (*buf && header < UI_TOP) {
			const char *style = ui_mono() ? (header ? "" : "\033[1m")
			                             : (header ? "\033[33m" : "\033[36m");
			printf("\033[%d;1H%s%s\033[K\033[0m", ++header, style, buf);
		}
	} else {
		vprintf(fmt, ap);
		putchar('\n');
	}
	va_end(ap);
}

void ui_msg(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (touch) {
		char buf[81];
		format(buf, sizeof(buf), fmt, ap);
		printf("\033[%d;1H\033[0m%s\033[K", UI_MSG + 1, buf);
	} else {
		vprintf(fmt, ap);
		putchar('\n');
	}
	va_end(ap);
}

/* Row and column are zero-based. A button always occupies three rows. */
void ui_box(int row, int col, int width, const char *label, int flash)
{
	const char *style = ui_mono() ? (flash ? "\033[30;40;5m" : "\033[7m")
	                              : (flash ? "\033[37;45m" : "\033[37;44m");
	int len = strlen(label);
	if (len > width - 2) len = width - 2;
	int left = (width - len) / 2;
	for (int i = 0; i < 3; ++i) {
		printf("\033[%d;%dH%s", row + i + 1, col + 1, style);
		if (i == 1) printf("%*s%.*s%*s", left, "", len, label, width - left - len, "");
		else printf("%*s", width, "");
		fputs("\033[0m", stdout);
	}
}

static void item_box(int index, int flash)
{
	ui_box(UI_TOP + index/2*4, 1 + index%2*40, 36, slots[index].label, flash);
}

void ui_item(const char *id, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (!touch) {
		printf(" %s ", id);
		vprintf(fmt, ap);
		putchar('\n');
	} else if (!strcmp(id, "0")) {
		format(back, sizeof(back), fmt, ap);
	} else {
		int n = ordinal++;
		if (n / per_page == page) {
			int index = n % per_page;
			struct slot *s = &slots[index];
			snprintf(s->id, sizeof(s->id), "%s", id);
			size_t off = strlen(s->id) + 1;
			memcpy(s->label, s->id, off - 1);
			s->label[off - 1] = ' ';
			format(s->label + off, sizeof(s->label) - off, fmt, ap);
			item_box(index, 0);
		}
	}
	va_end(ap);
}

static void nav(int current, int pages, const char *label)
{
	char buf[48];
	snprintf(buf, sizeof(buf), "[ %s ]", label);
	ui_box(UI_NAV, 1, 36, buf, 0);
	if (pages > 1) {
		ui_box(UI_NAV, 40, 16, "[< prev ]", 0);
		snprintf(buf, sizeof(buf), "[ more %d/%d > ]", current + 1, pages);
		ui_box(UI_NAV, 60, 16, buf, 0);
	}
}

static void turn(int *current, int pages, int col)
{
	if (col < 60 && *current > 0) --*current;
	else if (col >= 60 && *current + 1 < pages) ++*current;
}

static int plain(const char *prompt, char *buf, size_t cap)
{
	fputs(prompt, stdout);
	fflush(stdout);
	size_t n = 0;
	int overflow = 0;
	buf[0] = 0;
	while (!interrupted) {
		char c;
		if (read(0, &c, 1) != 1) return -1;
		if (c == '\n') {
			if (overflow) return -1;
			if (n && buf[n-1] == '\r') --n;
			buf[n] = 0;
			return 0;
		}
		if (!c || n + 1 >= cap) overflow = 1;
		else buf[n++] = c;
	}
	return -1;
}

int ui_ask(const char *prompt, char *buf, size_t cap, int secret)
{
	if (!cap || interrupted) return -1;
	if (secret && echo_mode(1)) {
		echo_mode(0);
		return -1;
	}
	int rc = touch ? ui_text(prompt, buf, cap, secret) : plain(prompt, buf, cap);
	if (secret) {
		if (echo_mode(0)) rc = -1;
		if (!touch) putchar('\n');
	}
	if (rc || interrupted) {
		buf[0] = 0;
		return -1;
	}
	return 0;
}

int ui_pick(char *buf, size_t cap)
{
	if (!touch) return plain("? ", buf, cap);
	int pages = (ordinal + per_page - 1) / per_page;
	nav(page, pages, back);
	struct ui_event e;
	if (ui_event_read(&e)) return -1;
	const char *id = "";
	if (e.key[0]) id = e.key;
	else if (e.row >= UI_NAV) {
		if (e.col < 40) id = "0";
		else turn(&page, pages, e.col);
	} else if (e.row >= UI_TOP && e.row < UI_MSG) {
		int index = (e.row - UI_TOP)/4*2 + e.col/40;
		if (slots[index].id[0]) {
			id = slots[index].id;
			item_box(index, 1);
			ui_flash();
		}
	}
	keep_page = !*id;
	snprintf(buf, cap, "%s", id);
	return 0;
}

void ui_pause(void)
{
	if (touch) {
		struct ui_event e;
		ui_box(UI_NAV, 1, 36, "[ tap to continue ]", 0);
		ui_event_read(&e);
	} else {
		char buf[8];
		plain("  [Enter] ", buf, sizeof(buf));
	}
}

int ui_confirm(const char *question)
{
	if (!touch) {
		char buf[16];
		printf("  %s", question);
		return !plain(" type yes: ", buf, sizeof(buf)) && !strcmp(buf, "yes");
	}
	for (;;) {
		ui_clear();
		ui_say("== %s ==", question);
		ui_box(UI_TOP, 1, 36, "yes", 0);
		ui_box(UI_TOP, 41, 36, "no", 0);
		struct ui_event e;
		if (ui_event_read(&e)) return 0;
		if (*e.key) return !strcmp(e.key, "y");
		if (e.row >= UI_TOP && e.row < UI_TOP+4) return e.col < 40;
	}
}

/* A value picker has a local page. A digit selects an item relative to
 * the start of this page. Keep key 9 available for the ninth preset. */
int ui_choose(const char *title, const char *items, char *buf, size_t cap)
{
	int n = 0, current = 0;
	choice = -1;
	if (!touch || !cap) return -1;
	buf[0] = 0;
	for (const char *p = items; *p; ++p)
		if (*p != ' ' && (p == items || p[-1] == ' ')) ++n;
	if (!n) return -1;
	int pages = (n + per_page - 1) / per_page;
	while (!interrupted) {
		ui_clear();
		ui_say("== %s ==", title);
		const char *values[9], *p = items;
		int count = 0, skip = current * per_page;
		for (int i = 0; i < n && count < 9; ++i) {
			while (*p == ' ') ++p;
			const char *word = p;
			while (*p && *p != ' ') ++p;
			if (i < skip) continue;
			values[count++] = word;
			if (count > per_page) continue;
			char label[64];
			int len = p-word > 35 ? 35 : (int)(p-word);
			snprintf(label, sizeof(label), "%d %.*s", i+1, len, word);
			ui_box(UI_TOP + (count-1)/2*4, 1 + (count-1)%2*40, 36, label, 0);
		}
		nav(current, pages, "back");
		struct ui_event e;
		if (ui_event_read(&e)) return -1;
		int k = -1;
		if (e.key[0]) {
			k = e.key[0] - '1';
			if (k < 0 || k >= count || e.key[1]) return 0;
		} else if (e.row >= UI_NAV) {
			if (e.col < 40) return 0;
			turn(&current, pages, e.col);
		} else if (e.row >= UI_TOP && e.row < UI_MSG) {
			k = (e.row-UI_TOP)/4*2 + e.col/40;
			if (k >= per_page) continue;
		}
		if (k >= 0 && k < count) {
			size_t len = strcspn(values[k], " ");
			if (len >= cap) return -1;
			memcpy(buf, values[k], len);
			buf[len] = 0;
			choice = skip + k;
			return 0;
		}
	}
	return -1;
}

int ui_adjust(const char *title, int value, int min, int max, int step, char *buf, size_t cap)
{
	void (*update)(int, int) = preview;
	preview = NULL;
	if (!touch || !cap || min > max || step <= 0) return -1;
	int initial = value, accepted = 0, rc = 0;
	if (value < min) value = min;
	if (value > max) value = max;
	buf[0] = 0;
	size_t len = 0;
	char minus[32], plus[32];
	snprintf(minus, sizeof(minus), "[ -%d ]", step);
	snprintf(plus, sizeof(plus), "[ +%d ]", step);
	while (!interrupted) {
		ui_clear();
		ui_say("== %s ==", title);
		ui_say("  %d .. %d", min, max);
		ui_box(UI_TOP, 1, 36, minus, 0);
		ui_box(UI_TOP, 41, 36, plus, 0);
		ui_box(UI_TOP + 4, 1, 36, "[ OK ]", 0);
		ui_box(UI_TOP + 4, 41, 36, "[ cancel ]", 0);
		if (len) ui_msg("value: %s", buf);
		else ui_msg("value: %d", value);
		struct ui_event e;
		if (ui_event_read(&e)) { rc = -1; break; }
		if (e.key[0]) {
			if (!strcmp(e.key, "c")) break;
			if (!strcmp(e.key, "enter")) { accepted = 1; break; }
			if (!strcmp(e.key, "bs") && len) buf[--len] = 0;
			if (e.key[0] >= '0' && e.key[0] <= '9' && len + 1 < cap) {
				buf[len++] = e.key[0];
				buf[len] = 0;
			}
		} else if (e.row >= UI_TOP && e.row < UI_TOP + 4) {
			buf[0] = 0;
			len = 0;
			long long next = (long long)value + (e.col < 40 ? -step : step);
			value = next < min ? min : next > max ? max : (int)next;
			if (update) update(value, 0);
		} else if (e.row >= UI_TOP + 4 && e.row < UI_TOP + 8) {
			accepted = e.col < 40;
			break;
		}
	}
	if (accepted && !len && snprintf(buf, cap, "%d", value) >= (int)cap) rc = -1;
	if (!accepted || rc || interrupted) {
		buf[0] = 0;
		if (update) update(initial, 1);
	}
	return interrupted ? -1 : rc;
}

static int next_line(FILE *fp, char *buf, int cap)
{
	if (!fgets(buf, cap, fp)) return 0;
	if (!strchr(buf, '\n')) {
		int c;
		do c = fgetc(fp); while (c != EOF && c != '\n');
	}
	buf[strcspn(buf, "\r\n")] = 0;
	for (char *p = buf; *p; ++p)
		if ((unsigned char)*p < 32 || *p == 127) *p = ' ';
	return 1;
}

void ui_page(const char *path)
{
	FILE *fp = fopen(path, "r");
	if (!fp) return;
	char buf[81];
	int n = 0, current = 0;
	while (!interrupted && next_line(fp, buf, sizeof(buf))) {
		if (!touch) puts(buf);
		++n;
	}
	int pages = (n + UI_NAV - 1) / UI_NAV;
	while (touch && !interrupted) {
		rewind(fp);
		ui_clear();
		for (int i = 0; i < (current + 1)*UI_NAV && next_line(fp, buf, sizeof(buf)); ++i) {
			if (i < current*UI_NAV) continue;
			const char *color = !strncmp(buf, "==", 2) ?
			                    (ui_mono() ? "\033[1m" : "\033[36m") : "\033[0m";
			printf("\033[%d;1H%s%s\033[K\033[0m", i%UI_NAV + 1, color, buf);
		}
		nav(current, pages, "back");
		struct ui_event e;
		if (ui_event_read(&e) || e.key[0]) break;
		if (e.row < UI_NAV) continue;
		if (e.col < 40) break;
		turn(&current, pages, e.col);
	}
	fclose(fp);
}
