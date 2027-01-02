// SPDX-License-Identifier: GPL-2.0-only
/* Linux VT palette. The same RGB values are used at boot by textcolor.sh. */
#include "config.h"
#include "ui.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct colors {
	const char *name;
	unsigned normal, bright, dim, background;
};

static const struct colors presets[] = {
	{"green",  0x2bd62b, 0x47ff47, 0x177317, 0},
	{"amber",  0xd67200, 0xff941a, 0x733d00, 0},
	{"orange", 0xd65400, 0xff741a, 0x732d00, 0},
	{"cyan",   0x2bbcd6, 0x47e3ff, 0x176573, 0},
	{"blue",   0x598bd6, 0x79aeff, 0x304a73, 0},
	{"pink",   0xd65ca7, 0xff7ccd, 0x73325a, 0},
	{"red",    0xd63636, 0xff5353, 0x731d1d, 0},
	{"lcd",    0x11100d, 0x090907, 0x2d271b, 0x4e422c}
};

static const struct colors *current;
static unsigned margin;
static int enabled;

int ui_mono(void) { return current != NULL; }

static const struct colors *preset(const char *name)
{
	if (enabled && name)
		for (size_t i = 0; i < sizeof(presets)/sizeof(*presets); ++i)
			if (!strcmp(name, presets[i].name)) return &presets[i];
	return NULL;
}

static unsigned rgb(int i)
{
	if (!i) return current->background;
	if (i == 8) return current->dim;
	return i < 8 ? current->normal : current->bright;
}

static void set_mono(void)
{
	for (int i = 0; i < 16; ++i) printf("\033]P%X%06x", (unsigned)i, rgb(i));
}

static int write_line(const char *path, const char *value)
{
	int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t n = strlen(value);
	ssize_t written = write(fd, value, n);
	close(fd);
	return written == (ssize_t)n ? 0 : -1;
}

/* A truecolor panel keeps old pixels in the margin until a full repaint. */
static void redraw(void)
{
	const char *path = cfg_env("M5CFG_FBCON_ROTATE", "/sys/class/graphics/fbcon/rotate");
	char buf[8];
	fflush(stdout);
	if (!ui_read_attr(path, buf, sizeof(buf)) && buf[0] >= '0' && buf[0] <= '3' && !buf[1]) {
		buf[1] = '\n';
		buf[2] = 0;
		if (!write_line(path, buf)) return;
	}
	fputs("\033[?5h\033[?5l", stdout);
}

/* ESC ] R restores these defaults. Update them before resetting the VT. */
static void defaults(void)
{
	static const char *const names[] = {"red", "grn", "blu"};
	static const char *const stock[] = {
		"0,170,0,170,0,170,0,170,85,255,85,255,85,255,85,255",
		"0,0,170,85,0,0,170,170,85,85,255,255,85,85,255,255",
		"0,0,0,0,170,170,170,170,85,85,85,85,255,255,255,255"
	};
	const char *dir = cfg_env("M5CFG_VT_PARAMS", "/sys/module/vt/parameters");
	char path[3][256];
	for (int j = 0; j < 3; j++) {
		if (snprintf(path[j], sizeof(path[j]), "%s/default_%s", dir, names[j])
		    >= (int)sizeof(path[j]) || access(path[j], W_OK)) return;
	}
	for (int j = 0; j < 3; ++j) {
		char old[80], out[80] = "";
		if (current) {
			for (int i = 0; i < 16; ++i) {
				unsigned byte = (rgb(i) >> (16-j*8)) & 255;
				size_t n = strlen(out);
				snprintf(out+n, sizeof(out)-n, "%s%u", i ? "," : "", byte);
			}
		} else strcpy(out, stock[j]);
		if (ui_read_attr(path[j], old, sizeof(old)) || strcmp(out, old)) {
			strcat(out, "\n");
			write_line(path[j], out);
		}
	}
}

void ui_palette(const char *name)
{
	if (!ui_touch()) return;
	current = preset(name);
	unsigned bg = current ? current->background : 0x2e3440;
	if (current) set_mono();
	else fputs("\033]P02e3440\033]P1bf616a\033]P2a3be8c\033]P381a1c1"
	           "\033]P43b4252\033]P55e81ac\033]P688c0d0\033]P7e5e9f0", stdout);
	if (bg == margin || (!margin && !current)) return;
	margin = bg;
	fputs("\033[0m\033[2J", stdout);
	redraw();
}

void ui_colors_begin(void)
{
	enabled = cfg_present("text_color");
	cfg_refresh();
	const char *name = cfg_get("text_color", "");
	current = preset(name);
	margin = current ? current->background : 0;
	ui_palette(name);
}

void ui_colors_end(void)
{
	if (enabled && M5_TAB5) defaults();
	fputs("\033]R", stdout);
	if (current) set_mono();
	if (margin != (current ? current->background : 0)) redraw();
}
