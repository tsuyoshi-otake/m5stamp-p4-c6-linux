#define _GNU_SOURCE
/*
 * Stage a verified boot image in PSRAM for boot-shim's A/B commit, then ask
 * the kernel to do that commit now (/sys/kernel/board/boot_commit, patch
 * 0072).  The request's commit word is written last, so an interrupted
 * staging operation is ignored by firmware.  If the kernel cannot write
 * flash, the request stays and boot-shim commits it at the next reboot.
 *
 * Exit status: 0 written to flash, 2 staged for the next reboot only,
 * 1 not staged.
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define PSRAM_REQUEST_PHYS UINT32_C(0x499bf000)
#define PSRAM_IMAGE_PHYS   UINT32_C(0x499c0000)
#define IMAGE_BYTES        UINT32_C(0x00040000)
#define REQUEST_MAGIC      UINT32_C(0x45534243) /* "ESBC" */
#define REQUEST_VERSION    UINT32_C(1)
#define REQUEST_COMMIT     UINT32_C(0x434f4d4d) /* "COMM" */
#define FLASH_COMMIT       "/sys/kernel/board/boot_commit"
#define EXIT_STAGED_ONLY             2

struct commit_request {
	uint32_t magic;
	uint32_t version;
	uint32_t image_bytes;
	uint32_t image_crc32;
	uint32_t commit;
} __attribute__((packed));

_Static_assert(sizeof(struct commit_request) == 20,
	"commit request layout changed");

static uint32_t crc32_ieee_update(uint32_t crc, const uint8_t *buf, size_t len)
{
	while (len-- != 0) {
		unsigned int bit;
		crc ^= *buf++;
		for (bit = 0; bit < 8; ++bit)
			crc = (crc >> 1) ^ ((crc & 1U) ? UINT32_C(0xedb88320) : 0U);
	}
	return crc;
}

static uint32_t crc32_ieee(const uint8_t *buf, size_t len)
{
	return ~crc32_ieee_update(UINT32_MAX, buf, len);
}

static int read_exact(int fd, uint8_t *dst, size_t len)
{
	while (len != 0) {
		ssize_t got = read(fd, dst, len);
		if (got < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (got == 0) {
			errno = EIO;
			return -1;
		}
		dst += (size_t)got;
		len -= (size_t)got;
	}
	return 0;
}

static void *map_physical(int memfd, uint32_t phys, size_t length)
{
	void *mapped = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED,
				    memfd, (off_t)phys);
	return mapped == MAP_FAILED ? NULL : mapped;
}

static int stage_image(int imagefd, volatile uint8_t *psram, uint32_t *crc_out)
{
	uint8_t buffer[4096];
	size_t remaining = IMAGE_BYTES;
	size_t offset = 0;
	uint32_t crc = UINT32_MAX;

	while (remaining != 0) {
		size_t chunk = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
		if (read_exact(imagefd, buffer, chunk) != 0)
			return -1;
		crc = crc32_ieee_update(crc, buffer, chunk);
		for (size_t i = 0; i < chunk; ++i)
			psram[offset + i] = buffer[i];
		offset += chunk;
		remaining -= chunk;
	}
	*crc_out = ~crc;
	return 0;
}

static uint32_t crc32_volatile(const volatile uint8_t *buf, size_t len)
{
	uint32_t crc = UINT32_MAX;
	while (len-- != 0) {
		unsigned int bit;
		crc ^= *buf++;
		for (bit = 0; bit < 8; ++bit)
			crc = (crc >> 1) ^ ((crc & 1U) ? UINT32_C(0xedb88320) : 0U);
	}
	return ~crc;
}

static void publish_request(volatile struct commit_request *request,
				    uint32_t crc)
{
	/* Metadata must be visible before the final commit store. */
	request->magic = REQUEST_MAGIC;
	request->version = REQUEST_VERSION;
	request->image_bytes = IMAGE_BYTES;
	request->image_crc32 = crc;
	__sync_synchronize();
	request->commit = REQUEST_COMMIT;
	__sync_synchronize();
}

/* The kernel writes the staged image to the inactive slot and switches. */
static int commit_to_flash(void)
{
	int fd = open(FLASH_COMMIT, O_WRONLY | O_CLOEXEC);
	ssize_t written;
	int err;

	if (fd < 0)
		return -1;
	written = write(fd, "1", 1);
	err = errno;
	close(fd);
	if (written != 1) {
		errno = written < 0 ? err : EIO;
		return -1;
	}
	return 0;
}

/* Only the 256 KiB FAT12 layout produced by our image builder. Never
 * interpret an unknown BPB as a damaged version of this layout. */
enum { CLUSTER_BYTES = 2048, DATA_START = 7 * 512,
       CLUSTER_END = 2 + (IMAGE_BYTES - DATA_START) / CLUSTER_BYTES };

static unsigned next_cluster(const uint8_t *fat, unsigned c)
{
	unsigned i = c + c / 2;
	return ((fat[i] | (unsigned)fat[i+1] << 8) >> ((c & 1) * 4)) & 0xfff;
}

/* Walk directories iteratively. Each data cluster has exactly one owner
 * and each subdirectory contributes at most one item to the work list. */
static int check_fat(int fd, int repair)
{
	static const uint8_t geometry[] = {
		0, 2, 4, 1, 0, 2, 64, 0, 0, 2, 0xf8, 1, 0
	};
	uint8_t meta[1536], buf[CLUSTER_BYTES], seen[CLUSTER_END] = {0};
	unsigned char dirs[CLUSTER_END] = {0};
	const uint8_t *fat = meta + 512;
	unsigned count = 1;
	if (pread(fd, meta, sizeof(meta), 0) != sizeof(meta))
		return 3;
	if (memcmp(meta + 11, geometry, sizeof(geometry)) ||
	    meta[510] != 0x55 || meta[511] != 0xaa ||
	    memcmp(fat, "\xf8\xff\xff", 3) || memcmp(fat, meta + 1024, 512))
		return 2;

	for (unsigned j = 0; j < count; ++j) {
		unsigned block = dirs[j];
		do {
			off_t pos = block ? DATA_START + (block - 2) * CLUSTER_BYTES : 1536;
			if (pread(fd, buf, sizeof(buf), pos) != sizeof(buf))
				return 3;
			for (unsigned i = 0; i < sizeof(buf); i += 32) {
				const uint8_t *e = buf + i;
				if (!e[0])
					goto dir_done;
				if (e[0] == 0xe5 || (e[11] & 8) ||
				    !memcmp(e, ".          ", 11) || !memcmp(e, "..         ", 11))
					continue;
				unsigned c = e[26] | e[27] << 8;
				uint32_t size = e[28] | e[29] << 8 | e[30] << 16 | (uint32_t)e[31] << 24;
				unsigned length = 0;
				if (!c && !size && !(e[11] & 16))
					continue;
				if (c < 2 || c >= CLUSTER_END || e[20] || e[21])
					return 2;
				if (e[11] & 16) {
					if (count >= CLUSTER_END || size)
						return 2;
					dirs[count++] = c;
				}
				while (c < 0xff8) {
					if (c < 2 || c >= CLUSTER_END || seen[c])
						return 2;
					seen[c] = 1;
					++length;
					c = next_cluster(fat, c);
				}
				if (!(e[11] & 16) && (!size || (size-1)/CLUSTER_BYTES + 1 != length))
					return 2;
			}
			if (!block)
				break;
			block = next_cluster(fat, block);
		} while (block < 0xff8);
dir_done:
		;
	}
	for (unsigned c = 2; c < CLUSTER_END; ++c)
		if (!seen[c] && next_cluster(fat, c))
			return 2;
	if (meta[37] & 1) {
		if (!repair)
			return 2;
		/* Only an unmounted private working copy, never a flash slot. */
		meta[37] &= ~1u;
		if (pwrite(fd, meta + 37, 1, 37) != 1 || fsync(fd))
			return 3;
		fprintf(stderr, "ES_BOOT_FAT recovered validated FAT12 working copy\n");
	}
	return 0;
}

static int check_working_copy(const char *path)
{
	struct stat st;
	int fd = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	int rc = 3;
	if (fd < 0)
		return rc;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size == IMAGE_BYTES &&
	    st.st_nlink == 1 && !flock(fd, LOCK_EX | LOCK_NB))
		rc = check_fat(fd, 1);
	return close(fd) ? 3 : rc;
}

int main(int argc, char **argv)
{
	const char *mem_path = "/dev/mem";
	struct stat st;
	int imagefd = -1;
	int memfd = -1;
	void *image_map = NULL;
	void *request_map = NULL;
	uint32_t expected_crc;
	int rc = EXIT_FAILURE;

	if (argc == 3 && !strcmp(argv[1], "--check-fat"))
		return check_working_copy(argv[2]);
	if (argc == 2 && strcmp(argv[1], "--self-test") == 0) {
		static const uint8_t test_data[] = "123456789";
		if (crc32_ieee(test_data, sizeof(test_data) - 1) != UINT32_C(0xcbf43926)) {
			fprintf(stderr, "boot commit: CRC32 self-test failed\n");
			return EXIT_FAILURE;
		}
		return EXIT_SUCCESS;
	}
	int cancel = argc == 3 && !strcmp(argv[1], "--cancel");
	int query = argc == 2 && !strcmp(argv[1], "--pending");
	if (!cancel && argc != 2) {
		fprintf(stderr, "Usage: %s <validated-256KiB-boot.img>\n", argv[0]);
		return EXIT_FAILURE;
	}
	/* Serialize the comparison with staging, including other callers. */
	int lockfd = open("/run/.boot-commit.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lockfd < 0 || flock(lockfd, LOCK_EX) < 0)
		return EXIT_FAILURE;
	if (query || cancel)
		goto map_request;
	imagefd = open(argv[1], O_RDONLY | O_CLOEXEC);
	if (imagefd < 0) {
		fprintf(stderr, "boot commit: cannot open %s: %s\n", argv[1], strerror(errno));
		goto out;
	}
	if (fstat(imagefd, &st) != 0) {
		fprintf(stderr, "boot commit: cannot stat %s: %s\n", argv[1], strerror(errno));
		goto out;
	}
	if (!S_ISREG(st.st_mode) || st.st_size != (off_t)IMAGE_BYTES) {
		fprintf(stderr, "boot commit: input must be a regular %u-byte image\n",
			IMAGE_BYTES);
		goto out;
	}
map_request:
	memfd = open(mem_path, O_RDWR | O_SYNC | O_CLOEXEC);
	if (memfd < 0) {
		fprintf(stderr, "boot commit: cannot open %s: %s\n", mem_path, strerror(errno));
		goto out;
	}
	image_map = map_physical(memfd, PSRAM_IMAGE_PHYS, IMAGE_BYTES);
	request_map = map_physical(memfd, PSRAM_REQUEST_PHYS,
				   sizeof(struct commit_request));
	if (image_map == NULL || request_map == NULL) {
		fprintf(stderr, "boot commit: cannot map PSRAM staging area: %s\n", strerror(errno));
		goto out;
	}
	if (query || cancel) {
		volatile struct commit_request *r = request_map;
		if (r->commit != REQUEST_COMMIT) {
			if (query) puts("none");
			rc = EXIT_SUCCESS;
			goto out;
		}
		if (r->magic != REQUEST_MAGIC || r->version != REQUEST_VERSION ||
		    r->image_bytes != IMAGE_BYTES)
			goto out;
		char crc[9];
		snprintf(crc, sizeof(crc), "%08" PRIx32, r->image_crc32);
		if (query) {
			puts(crc);
		} else {
			if (strcmp(crc, argv[2])) goto out;
			r->commit = 0;
			__sync_synchronize();
			if (r->commit != 0) goto out;
		}
		rc = EXIT_SUCCESS;
		goto out;
	}
	/* Invalidate a prior request before changing any image byte. */
	((volatile struct commit_request *)request_map)->commit = 0;
	__sync_synchronize();
	if (((volatile struct commit_request *)request_map)->commit != 0) {
		fprintf(stderr, "boot commit: could not clear prior request\n");
		goto out;
	}
	if (stage_image(imagefd, image_map, &expected_crc) != 0 ||
	    crc32_volatile(image_map, IMAGE_BYTES) != expected_crc) {
		fprintf(stderr, "boot commit: PSRAM image readback CRC failed\n");
		goto out;
	}
	publish_request(request_map, expected_crc);
	if (((volatile struct commit_request *)request_map)->magic != REQUEST_MAGIC ||
	    ((volatile struct commit_request *)request_map)->version != REQUEST_VERSION ||
	    ((volatile struct commit_request *)request_map)->image_bytes != IMAGE_BYTES ||
	    ((volatile struct commit_request *)request_map)->image_crc32 != expected_crc ||
	    ((volatile struct commit_request *)request_map)->commit != REQUEST_COMMIT) {
		fprintf(stderr, "boot commit: request readback failed\n");
		goto out;
	}
	fprintf(stderr, "boot commit: staged %u bytes, crc32=%08" PRIx32 "\n",
		IMAGE_BYTES, expected_crc);
	if (commit_to_flash() == 0) {
		fprintf(stderr, "boot commit: written to flash\n");
		rc = EXIT_SUCCESS;
	} else {
		fprintf(stderr, "boot commit: flash write unavailable (%s); "
			"saved at the next reboot\n", strerror(errno));
		rc = EXIT_STAGED_ONLY;
	}
out:
	if (request_map != NULL)
		munmap(request_map, sizeof(struct commit_request));
	if (image_map != NULL)
		munmap(image_map, IMAGE_BYTES);
	if (memfd >= 0)
		close(memfd);
	if (imagefd >= 0)
		close(imagefd);
	return rc;
}
