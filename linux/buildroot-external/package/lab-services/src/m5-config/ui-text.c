// SPDX-License-Identifier: GPL-2.0-only
/* Three-layer on-screen keyboard on the 80x22 fbcon panel. The same row
 * specification determines rendering, tap hit zones, and _kbdump. */
#include "ui.h"
#include "config.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char *const layout[][5] = {
	{"q w e r t y u i o p", "a s d f g h j k l", "[ABC] z x c v b n m",
	 "", "[123] [spc] [del]"},
	{"Q W E R T Y U I O P", "A S D F G H J K L", "[abc] Z X C V B N M",
	 "", "[123] [spc] [del]"},
	{"1 2 3 4 5 6 7 8 9 0", "! \" # $ % & ' ( ) * +", ", - . / : ; < = > ? @",
	 "[ \\ ] ^ _ \x60 { | } ~", "[abc] [spc] [del]"}
};

int ui_kbdump(void)
{
	for (int i = 0; i < 3; ++i)
		for (int j = 0; j < 5; ++j)
			if (*layout[i][j]) puts(layout[i][j]);
	return 0;
}

static int input_attr(int dir, const char *file, char *buf, size_t cap)
{
	int fd = openat(dir, file, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, cap - 1);
	close(fd);
	if (n <= 0 || (size_t)n == cap-1) return -1;
	if (buf[n-1] == '\n') --n;
	buf[n] = 0;
	return 0;
}

static int is_keyboard(int fd)
{
	/* Linux prints a space-separated key bitmap most significant word
	 * first. Check all KEY_Q..KEY_P bits in the low word (16..25). */
	char buf[384];
	if (input_attr(fd, "capabilities/key", buf, sizeof(buf))) return 0;
	const char *word = strrchr(buf, ' ');
	word = word ? word+1 : buf;
	size_t n = strlen(word);
	if (n < 7 || !strchr("37bfBF", word[n-7]) ||
	    !strchr("fF", word[n-6]) || !strchr("fF", word[n-5])) return 0;
	int panel = !input_attr(fd, "name", buf, sizeof(buf)) &&
	            !strcmp(buf, "tab5-keyboard");
	if (!input_attr(fd, "device/present", buf, sizeof(buf))) return !strcmp(buf, "1");
	return !panel && faccessat(fd, "device/present", F_OK, 0) != 0;
}

static int keyboard(void)
{
	DIR *dir = opendir(cfg_env("M5CFG_INPUT_SYS", "/sys/class/input"));
	if (!dir) return 0;
	int found = 0;
	struct dirent *d;
	while (!found && (d = readdir(dir)) != NULL) {
		if (strncmp(d->d_name, "input", 5)) continue;
		int fd = openat(dirfd(dir), d->d_name, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		found = is_keyboard(fd);
		close(fd);
	}
	closedir(dir);
	return found;
}

enum { KEY_TOP = 2, SHOW_KEYS = 8 };

static void draw_row(int layer, int row, int hit, char *pressed)
{
	const char *p = layout[layer][row];
	if (!*p) return;
	int count = 1;
	for (const char *q = p; *q; ++q) if (*q == ' ') ++count;
	int pitch = 80 / count, col = (80 - count*pitch) / 2;
	int top = KEY_TOP + row * 3;
	int width = pitch > 7 ? pitch - 1 : pitch;
	while (*p) {
		size_t len = strcspn(p, " ");
		char label[8];
		memcpy(label, p, len);
		label[len] = 0;
		if (hit < 0) ui_box(top, col, width, label, 0);
		else if (hit >= col && hit < col + pitch) {
			strcpy(pressed, label);
			ui_box(top, col, width, label, 1);
			ui_flash();
			ui_box(top, col, width, label, 0);
			return;
		}
		p += len;
		if (*p == ' ') ++p;
		col += pitch;
	}
}

static void keys(int layer, int hidden)
{
	static const char *const names[] = { "abc", "ABC", "123+sym" };
	printf("\033[%d;1H\033[J", KEY_TOP + 1);
	if (hidden) ui_box(SHOW_KEYS, 1, 36, "[ on-screen keys ]", 0);
	else for (int i = 0; i < 5; ++i) draw_row(layer, i, -1, NULL);
	ui_box(UI_NAV, 1, 36, "[ cancel ]", 0);
	ui_box(UI_NAV, 41, 36, "[ OK ]", 0);
	if (hidden) ui_msg("  keyboard connected -- type, Enter or [OK] saves");
	else ui_msg("  layer %s -- tap keys or type, [OK] saves", names[layer]);
}

static void field(const char *buf, size_t n, int secret)
{
	fputs("\033[2;1H\033[0m> ", stdout);
	if (secret) {
		for (size_t i = 0; i < n && i < 68; ++i) putchar('*');
		printf(" (%u)", (unsigned)n);
	} else {
		if (n > 76) buf += n-76;
		printf("%.76s_", buf);
	}
	fputs("\033[K", stdout);
}

int ui_text(const char *prompt, char *buf, size_t cap, int secret)
{
	int hidden = keyboard(), manual = 0, layer = 0;
	size_t n = strnlen(buf, cap);
	if (n == cap) return -1;
	ui_clear();
	ui_say("== %s ==", prompt);
	field(buf, n, secret);
	keys(layer, hidden);
	for (;;) {
		struct ui_event e;
		if (ui_event_read(&e)) return -1;
		int physical = *e.key != 0;
		if (physical) {
			if (!strcmp(e.key, "enter")) return 0;
		} else if (e.row >= UI_NAV) {
			if (e.col < 40) buf[0] = 0;
			return 0;
		} else if (hidden) {
			if (e.row >= SHOW_KEYS && e.row < SHOW_KEYS+3 && e.col < 40) manual = 1;
			else if (keyboard()) continue;
			hidden = 0;
			keys(layer, hidden);
			continue;
		} else if (e.row >= KEY_TOP && e.row < KEY_TOP + 15) {
			draw_row(layer, (e.row - KEY_TOP)/3, e.col, e.key);
			if (!*e.key) continue;
			if (!strcmp(e.key, "[ABC]") || !strcmp(e.key, "[abc]") || !strcmp(e.key, "[123]")) {
				layer = e.key[1] == '1' ? 2 : (e.key[1] == 'A');
				keys(layer, hidden);
				continue;
			}
			if (!strcmp(e.key, "[spc]")) strcpy(e.key, " ");
		} else continue;
		if (!strcmp(e.key, "bs") || !strcmp(e.key, "[del]")) {
			if (n) buf[--n] = 0;
		} else if (!e.key[1] && e.key[0] >= ' ' && e.key[0] < 127) {
			if (n + 1 >= cap) ui_msg("  limit: %u chars", (unsigned)cap - 1);
			else { buf[n++] = e.key[0]; buf[n] = 0; }
			if (!physical && layer == 1 && e.key[0] != ' ') {
				layer = 0;
				keys(layer, hidden);
			}
		}
		field(buf, n, secret);
		if (physical && !hidden && !manual && keyboard()) {
			hidden = 1;
			keys(layer, hidden);
		}
	}
}
