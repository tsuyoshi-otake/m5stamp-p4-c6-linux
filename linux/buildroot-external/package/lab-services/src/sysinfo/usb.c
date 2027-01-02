// SPDX-License-Identifier: GPL-2.0-only
/* Read the same legacy g_mass_storage attributes as usb-lun state.
 * No writes to sysfs and no attempt to reattach an ejected drive. */
#include "info.h"

#define UDC P("/sys/class/udc")
#define IMAGE "/tmp/boot.img"

/* Three NAME_MAX components, including room for each leading slash. */
#define PATH_CAP (sizeof(UDC "/device/udc/gadget/forced_eject") + 3 * 256)
_Static_assert(2 * PATH_CAP <= sizeof(scratch), "USB paths exceed shared buffer");
struct scan {
	char *path, *match;
	size_t end;
	unsigned level;
};

static int attribute(char *base, size_t end, const char *attr)
{
	memcpy(base + end, attr, len(attr) + 1);
	return regular(base);
}

/* UDC / * / device/udc / * / gadget / lun* / file. Stop on ambiguity.
 * Restore the caller's path after each entry, including failed probes. */
static int visit(const char *name, void *opaque)
{
	struct scan *s = opaque;
	unsigned level = s->level;
	if (level == 2 && (name[0] != 'l' || name[1] != 'u' || name[2] != 'n')) return 0;
	size_t n = len(name), pos = s->end;
	if (n > 255) return -1;
	char *path = s->path;
	path[pos] = '/';
	memcpy(path + pos + 1, name, n);
	size_t end = pos + 1 + n;
	int rc = 0;
	if (level < 2) {
		const char *suffix = level ? "/gadget" : "/device/udc";
		size_t k = len(suffix);
		memcpy(path + end, suffix, k + 1);
		if (dir_ok(path)) {
			s->level = level + 1;
			s->end = end + k;
			rc = entries(path, visit, s);
			s->level = level;
			s->end = pos;
		}
	} else if (attribute(path, end, "/forced_eject") &&
		   attribute(path, end, "/ro") && attribute(path, end, "/file")) {
		if (*s->match) rc = 1;
		else memcpy(s->match, path, end + sizeof("/file"));
	}
	path[pos] = 0;
	return rc;
}

/* Only the first line matters. One byte beyond IMAGE distinguishes an
 * exact, unterminated match from a longer name sharing its prefix. */
static const char *backing(int fd)
{
	char line[sizeof(IMAGE)];
	size_t n = 0;
	while (n < sizeof(line)) {
		int count = read_fd(fd, line + n, sizeof(line) - n);
		if (count < 0) return NULL;
		if (!count) break;
		while (count--) {
			if (line[n] == '\n') goto done;
			n++;
		}
	}
done:
	if (!n) return "device-owned\n";
	if (n == sizeof(IMAGE) - 1 && !memcmp(line, IMAGE, n)) return "host-owned\n";
	return NULL;
}

void usb(void)
{
	struct scan s = { (char *)scratch, (char *)scratch + PATH_CAP, sizeof(UDC) - 1, 0 };
	memcpy(s.path, UDC, sizeof(UDC));
	s.match[0] = 0;
	const char *state = NULL;
	if (!entries(s.path, visit, &s) && *s.match) {
		int fd = open_read(s.match);
		if (fd >= 0) {
			state = backing(fd);
			if (close_fd(fd)) state = NULL;
		}
	}
	out(state ? state : "unavailable\n");
}
