// SPDX-License-Identifier: GPL-2.0-only
/* Bounded, per-console editing. Never read ahead into the next command's stdin. */
#include "shell.h"
#ifdef M5_RV32
#include "rv.h"
#else
#include <errno.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#endif

#define HISTORY 4
static char history[HISTORY][LINE_MAX_SH + 1];
static unsigned int entries, next;

struct editor {
	char *line;
	const char *prompt;
	unsigned int pos, length, width, room;
};

static unsigned int left(const char *s, unsigned int p)
{
	if (p) {
		--p;
		while (p && (s[p] & 0xc0) == 0x80) --p;
	}
	return p;
}

static unsigned int right(const char *s, unsigned int p)
{
	if (s[p]) {
		++p;
		while ((s[p] & 0xc0) == 0x80) ++p;
	}
	return p;
}

/* Reserve two columns per non-ASCII character. Let the terminal position the
 * cursor (DECSC/DECRC) instead of assuming a particular Japanese font. */
static unsigned int cells(unsigned char c)
{
	return c < 128 ? 1 : (c & 0xc0) == 0x80 ? 0 : 2;
}

static void redraw(struct editor *e)
{
	char *s = e->line;
	unsigned int first = e->pos, last = e->pos, used = 0;
	while (first) {
		unsigned int p = left(s, first);
		if (used + cells(s[p]) > e->width * 3 / 4) break;
		used += cells(s[p]);
		first = p;
	}
	e->room = e->width - used;
	while (s[last] && used + cells(s[last]) <= e->width) {
		used += cells(s[last]);
		last = right(s, last);
	}
	emit(1, "\r");
	emit(1, e->prompt);
	char saved = s[e->pos];
	s[e->pos] = 0;
	emit(1, s + first);
	s[e->pos] = saved;
	if (e->pos != last) {
		saved = s[last];
		s[last] = 0;
		emit(1, "\0337");
		emit(1, s + e->pos);
		emit(1, "\033[K\0338");
		s[last] = saved;
	} else emit(1, "\033[K");
}

static void recall(struct editor *e, char *draft, unsigned int *depth, int older)
{
	if (older) {
		if (*depth == entries) return;
		if (!*depth) strcpy(draft, e->line);
		++*depth;
	} else {
		if (!*depth) return;
		--*depth;
	}
	strcpy(e->line, *depth ? history[(next + HISTORY - *depth) % HISTORY] : draft);
	e->length = e->pos = strlen(e->line);
}

static void save_history(const char *line)
{
	if (!line[0] || line[0] == ' ' ||
	    (entries && !strcmp(history[(next + HISTORY - 1) % HISTORY], line))) return;
	strcpy(history[next], line);
	next = (next + 1) % HISTORY;
	if (entries < HISTORY) ++entries;
}

struct match {
	const char *prefix, *dir;
	unsigned int size;
	int found, many;
	char common[LINE_MAX_SH + 1];
};

/* Only complete literal tokens. A directory entry must never add shell syntax. */
static int literal(const char *s)
{
	for (; *s; ++s) {
		unsigned char c = *s;
		if (c < 128 && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
		    !(c >= '0' && c <= '9') && !strchr("._/-+%:@,", c)) return 0;
	}
	return 1;
}

static int candidate(const char *name, void *data)
{
	struct match *m = data;
	if (strncmp(name, m->prefix, m->size) || (*name == '.' && !m->size) ||
	    !literal(name) || strlen(name) > LINE_MAX_SH) return 0;
	if (m->dir) {
		char file[LINE_MAX_SH + 1];
		size_t n = strlen(m->dir);
		if (n + 1 + strlen(name) > LINE_MAX_SH) return 0;
		memcpy(file, m->dir, n);
		file[n] = '/';
		strcpy(file + n + 1, name);
		int mode = sh_mode(file);
		if (!S_ISREG(mode) || !(mode & 0111)) return 0;
	}
	if (!m->found) {
		strcpy(m->common, name);
		m->found = 1;
	} else if (strcmp(m->common, name)) {
		unsigned int n = m->size;
		while (name[n] && name[n] == m->common[n]) ++n;
		while (n > m->size && (name[n] & 0xc0) == 0x80) --n;
		m->common[n] = 0;
		m->many = 1;
	}
	return m->many && !m->common[m->size];
}

static void complete(struct editor *e)
{
	if (e->pos != e->length) return;
	char dir[LINE_MAX_SH + 1];
	char *word = e->line + e->pos;
	while (word != e->line && !strchr(" |<>", word[-1])) --word;
	if (!*word || !literal(word)) return;
	char *part = e->line + e->pos;
	while (part > word && part[-1] != '/') --part;
	struct match m = { .prefix = part, .size = strlen(part) };
	char *prev = word;
	while (prev > e->line && prev[-1] == ' ') --prev;
	int command = part == word && (prev == e->line || prev[-1] == '|');
	if (command) {
		for (unsigned int j = 0; builtins[j]; ++j)
			if (candidate(builtins[j], &m)) return;
		const char *p = sh_getenv("PATH");
		if (!p) p = "/bin:/usr/bin";
		while (p) {
			const char *end = strchr(p, ':');
			size_t n = end ? (size_t)(end - p) : strlen(p);
			if (n <= LINE_MAX_SH) {
				memcpy(dir, p, n);
				dir[n] = 0;
				m.dir = n ? dir : ".";
				sh_each(m.dir, candidate, &m);
				if (m.many && !m.common[m.size]) break;
			}
			p = end ? end + 1 : NULL;
		}
	} else {
		size_t n = part - word;
		memcpy(dir, word, n);
		dir[n] = 0;
		sh_each(n ? dir : ".", candidate, &m);
	}
	if (!m.found) return;
	unsigned int len = (part - e->line) + strlen(m.common);
	if (len > LINE_MAX_SH) return;
	strcpy(part, m.common);
	if (!m.many && len < LINE_MAX_SH) {
		e->line[len++] = !command && S_ISDIR(sh_mode(word)) ? '/' : ' ';
		e->line[len] = 0;
	}
	e->length = e->pos = len;
}

static void erase(struct editor *e, unsigned int a, unsigned int b)
{
	memmove(e->line + a, e->line + b, e->length - b + 1);
	e->length -= b - a;
	e->pos = a;
}

static int get_line(struct editor *e, int tty)
{
	char draft[LINE_MAX_SH + 1];
	unsigned int depth = 0;
	int esc = -1, rejected = 0;
	for (;;) {
		unsigned char c;
		ssize_t n = read(0, &c, 1);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) return -1;
		if (!n || c == '\n' || c == '\r') {
			if (tty && n) emit(1, "\n");
			if (rejected) return -3;
			if (!n && (tty || !e->length)) return -1;
			if (tty) save_history(e->line);
			return e->length;
		}
		if (tty && c == 3) {
			emit(1, "^C\n");
			return -2;
		}
		if (rejected) continue;
		if (!tty) {
			if (!c || e->length == LINE_MAX_SH) rejected = 1;
			else {
				e->line[e->length++] = c;
				e->line[e->length] = 0;
			}
			continue;
		}
		if (c == 27) { esc = -2; continue; }
		if (esc == -2) {
			esc = (c == '[' || c == 'O') ? 0 : -1;
			continue;
		}
		if (esc >= 0) {
			if (c >= '0' && c <= '9') {
				esc = esc > 100 ? 1000 : esc * 10 + c - '0';
				continue;
			}
			if (c >= 0x20 && c < 0x40) continue;
			int arg = esc;
			esc = -1;
			if (c == 'A') c = 16;
			else if (c == 'B') c = 14;
			else if (c == 'C') c = 6;
			else if (c == 'D') c = 2;
			else if (c == 'H' || (c == '~' && arg == 1)) c = 1;
			else if (c == 'F' || (c == '~' && arg == 4)) c = 5;
			else if (c == '~' && arg == 3 && e->length) c = 4;
			else continue;
		}
		switch (c) {
		case 1: e->pos = 0; break;
		case 5: e->pos = e->length; break;
		case 2: e->pos = left(e->line, e->pos); break;
		case 6: e->pos = right(e->line, e->pos); break;
		case 16: case 14: recall(e, draft, &depth, c == 16); break;
		case 8: case 127: erase(e, left(e->line, e->pos), e->pos); break;
		case 4:
			if (!e->length) { emit(1, "\n"); return -1; }
			erase(e, e->pos, right(e->line, e->pos));
			break;
		case 21: erase(e, 0, e->pos); break;
		case 11: erase(e, e->pos, e->length); break;
		case '\t': complete(e); break;
		default:
			if (c < 32 || e->length == LINE_MAX_SH) {
				/* An oversized paste must never run as a shorter command. */
				rejected = 1;
				emit(1, "\a");
				continue;
			}
			if (e->pos != e->length)
				memmove(e->line + e->pos + 1, e->line + e->pos, e->length - e->pos);
			e->line[e->pos++] = c;
			e->line[++e->length] = 0;
			if (e->length == e->pos && cells(c) <= e->room) {
				emit(1, e->line + e->pos - 1);
				e->room -= cells(c);
				continue;
			}
		}
		redraw(e);
	}
}

static int settings(struct termios *t)
{
	int rc;
	do rc = ioctl(0, TCSETS, t); while (rc < 0 && errno == EINTR);
	return rc;
}

int edit_line(char *line, const char *prompt)
{
	struct editor e = { .line = line, .prompt = prompt };
	struct termios old = {0};
	int tty = ioctl(0, TCGETS, &old) == 0;
	*line = 0;
	if (tty) {
		struct termios t = old;
		t.c_lflag &= ~(ICANON | ECHO | ECHONL | ISIG | IEXTEN);
		t.c_iflag &= ~(IXON | ISTRIP | INLCR | IGNCR);
		t.c_iflag |= ICRNL;
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
		if (settings(&t) < 0) return -1;
		struct winsize ws;
		e.width = ioctl(0, TIOCGWINSZ, &ws) == 0 && ws.ws_col > strlen(prompt) + 8
		          ? ws.ws_col - strlen(prompt) - 1 : 76;
		e.room = e.width;
		emit(1, prompt);
	}
	int rc = get_line(&e, tty);
	if (tty && settings(&old) < 0) rc = -1;
	if (rc < 0) *line = 0;
	return rc;
}
