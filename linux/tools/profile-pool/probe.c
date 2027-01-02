// SPDX-License-Identifier: GPL-2.0-only
/* Standalone lab probe. No shell, heap, configuration writes or network changes. */
#include <limits.h>
#include <sys/mman.h>
#include "watch-io.h"

enum metric { TOTAL, USED, LARGEST, FAIL, SYSTEM, FALLBACK, REFUSED, CONTIG, FREE_MIN, N };
struct sample { unsigned long v[N]; };
static const char *const keys[N] = {
	"total", "used", "largest_free", "alloc_fail", "system_alloc_fail",
	"fallback", "user_denied", "user_reserve_contig", "user_reserve_total"
};
enum { PAGE = 4096, CONTIG_MIN = 1200 * 1024, TOTAL_MIN = 2 * 1024 * 1024 };

static int parse(struct sample *s, char *buf)
{
	unsigned seen = 0;
	for (char *line = buf; *line;) {
		char *end = strchr(line, '\n');
		if (!end) return -1;
		*end = 0;
		for (int i = 0; i < N; i++) {
			size_t n = strlen(keys[i]);
			if (strncmp(line, keys[i], n) || line[n] != ' ') continue;
			char *p = line + n + 1;
			if ((seen & (1U << i)) || !*p) return -1;
			unsigned long value = 0;
			for (; *p; p++) {
				unsigned d = (unsigned)(*p - '0');
				if (d > 9 || value > (ULONG_MAX - d) / 10) return -1;
				value = 10 * value + d;
			}
			s->v[i] = value;
			seen |= 1U << i;
		}
		line = end + 1;
	}
	if (seen != (1U << N) - 1) return -1;
	unsigned long total = s->v[TOTAL], used = s->v[USED], largest = s->v[LARGEST];
	return !total || used > total || largest > total - used ||
		((total | used | largest) % PAGE) ? -1 : 0;
}

static int snapshot(struct sample *s)
{
	char buf[1024];
	int fd = open("/sys/kernel/board/nommu_pool", O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, sizeof(buf)-1);
	close(fd);
	if (n <= 0 || (size_t)n == sizeof(buf)-1) return -1;
	buf[n] = 0;
	return parse(s, buf);
}

static int emit(const char *phase, int step, const struct sample *s)
{
	const unsigned long *v = s->v;
	char buf[384];
	int n = format_text(buf, sizeof(buf),
		"pool %s %d total=%lu used=%lu largest_free=%lu alloc_fail=%lu "
		"system_alloc_fail=%lu fallback=%lu user_denied=%lu "
		"reserve_contig=%lu reserve_total=%lu\n",
		phase, step, v[TOTAL], v[USED], v[LARGEST], v[FAIL], v[SYSTEM],
		v[FALLBACK], v[REFUSED], v[CONTIG], v[FREE_MIN]);
	return n < 0 || (size_t)n >= sizeof(buf) ? -1 : write_all(1, buf);
}

/* Keep an extra 128 KiB over both local floors and the configured reserves.
 * Never force an allocation up to the governor boundary. sysfs is a sample,
 * so use an otherwise idle disposable guest for --exercise. */
static int room(const struct sample *s, unsigned long amount)
{
	const unsigned long *v = s->v;
	unsigned long total = v[FREE_MIN] > TOTAL_MIN ? v[FREE_MIN] : TOTAL_MIN;
	unsigned long run = v[CONTIG] > CONTIG_MIN ? v[CONTIG] : CONTIG_MIN;
	unsigned long available = v[TOTAL] - v[USED];
	return available >= total && available - total >= amount + 128 * 1024 &&
		v[LARGEST] >= run && v[LARGEST] - run >= amount + 128 * 1024;
}

static int clean(const struct sample *s)
{
	const unsigned long *v = s->v;
	return !v[FAIL] && !v[SYSTEM] && !v[FALLBACK] && !v[REFUSED];
}

static int exercise(const struct sample *base)
{
	/* Leave the two edge mappings alive while reusing a 120-page hole. */
	static const unsigned long sizes[] = {4095, 491520, 4097, 12289};
	static const int actions[] = {1, 2, 3, -2, 4, -1, -4, -3};
	void *ptr[4] = {MAP_FAILED, MAP_FAILED, MAP_FAILED, MAP_FAILED};
	unsigned long extra = 0;
	struct sample s;
	int step = 0;
	if (!clean(base) || !room(base, 123 * PAGE)) return -1;
	for (int round = 0; round < 10; round++) {
		for (unsigned a = 0; a < sizeof(actions)/sizeof(actions[0]); a++) {
			int action = actions[a];
			int i = (action < 0 ? -action : action) - 1;
			unsigned long len = sizes[i], bytes = (len + PAGE - 1) & ~(PAGE - 1UL);
			if (action > 0) {
				if (snapshot(&s) || !clean(&s) || !room(&s, bytes) ||
				    s.v[TOTAL] != base->v[TOTAL] || s.v[CONTIG] != base->v[CONTIG] ||
				    s.v[FREE_MIN] != base->v[FREE_MIN] ||
				    s.v[USED] != base->v[USED] + extra) goto fail;
				ptr[i] = mmap(NULL, len, PROT_READ | PROT_WRITE,
					      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
				if (ptr[i] == MAP_FAILED) goto fail;
				((volatile char *)ptr[i])[len-1] = 1;
				extra += bytes;
			} else {
				if (munmap(ptr[i], len)) goto fail;
				ptr[i] = MAP_FAILED;
				extra -= bytes;
			}
			if (snapshot(&s) || emit(action > 0 ? "map" : "unmap", ++step, &s) ||
			    !clean(&s) || s.v[TOTAL] != base->v[TOTAL] ||
			    s.v[CONTIG] != base->v[CONTIG] || s.v[FREE_MIN] != base->v[FREE_MIN] ||
			    s.v[USED] != base->v[USED] + extra || !room(&s, 0)) goto fail;
		}
		if (s.v[LARGEST] != base->v[LARGEST]) goto fail;
	}
	return emit("complete", step, &s);
fail:
	for (int i = 0; i < 4; i++)
		if (ptr[i] != MAP_FAILED) munmap(ptr[i], sizes[i]);
	return -1;
}

static int watch(const struct sample *base)
{
	if (!clean(base) || base->v[LARGEST] < CONTIG_MIN) return -1;
	struct sample s;
	for (int i = 1; i <= 1800; i++) {
		if (sleep(1) || snapshot(&s) || emit("watch", i, &s) ||
		    !clean(&s) || s.v[LARGEST] < CONTIG_MIN ||
		    s.v[TOTAL] != base->v[TOTAL] || s.v[CONTIG] != base->v[CONTIG] ||
		    s.v[FREE_MIN] != base->v[FREE_MIN]) return -1;
	}
	return emit("complete", 1800, &s);
}

static int run(int argc, char **argv)
{
	struct sample s;
	if (argc > 2 || (argc == 2 && strcmp(argv[1], "--watch") &&
			 strcmp(argv[1], "--exercise"))) return 2;
	/* A once job starts before the other services. Let them settle. */
	if (argc == 2 && !strcmp(argv[1], "--exercise") && sleep(8)) return 1;
	if (snapshot(&s) || emit("start", 0, &s)) return 1;
	if (argc == 1) return 0;
	if ((!strcmp(argv[1], "--watch") ? watch(&s) : exercise(&s))) {
		write_all(2, "pool: stopped, discard incomplete run\n");
		return 1;
	}
	return 0;
}


int main(int argc, char **argv)
{
	int rc = run(argc, argv);
	if (argc == 2 && !strcmp(argv[1], "--exercise"))
		write_all(1, "POOL_PROBE_END\n");
	return rc;
}
