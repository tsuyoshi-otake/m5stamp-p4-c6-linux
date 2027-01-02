/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef M5_CONFIG_UI_H
#define M5_CONFIG_UI_H
#include <stddef.h>
int ui_init(void);
void ui_cleanup(void);
int ui_touch(void);
void ui_clear(void);
void ui_say(const char *fmt, ...);
void ui_item(const char *id, const char *fmt, ...);
void ui_msg(const char *fmt, ...);
void ui_message_area(void);
void ui_pause(void);
int ui_kbdump(void);
void ui_page(const char *path);
void ui_palette(const char *preset);
void ui_preview(void (*fn)(int value, int restoring));
int ui_confirm(const char *question);
/* Return zero on success (empty string on cancel), -1 on failure or EOF.
 * The caller supplies a terminated initial value to ui_ask() for touch. */
int ui_ask(const char *prompt, char *buf, size_t cap, int secret);
int ui_pick(char *buf, size_t cap);
int ui_choose(const char *title, const char *items, char *buf, size_t cap);
int ui_choice_index(void);
int ui_adjust(const char *title, int value, int min, int max, int step, char *buf, size_t cap);
int ui_stopped(void);

/* Internal panel primitives shared by the text field and menu. Coordinates
 * from m5-key are zero-based. The visible panel is 80 columns by 22 rows. */
enum { UI_TOP = 3, UI_MSG = 18, UI_NAV = 19 };
struct ui_event { int row, col; char key[8]; };
int ui_event_read(struct ui_event *event);
void ui_box(int row, int col, int width, const char *label, int flash);
void ui_flash(void);
int ui_text(const char *prompt, char *buf, size_t cap, int secret);
int ui_read_attr(const char *path, char *buf, size_t cap);
void ui_colors_begin(void);
void ui_colors_end(void);
int ui_mono(void);
#endif
