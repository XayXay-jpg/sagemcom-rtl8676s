/*
 * Erase an MTD device, or a range of it, via MEMERASE. Router port.
 *
 *     mtderase /dev/mtdN                     whole device
 *     mtderase /dev/mtdN OFFSET LENGTH       range only
 *
 * OFFSET/LENGTH: decimal, 0x hex, optional k/m suffix (64k, 0x10000, 1m);
 * both must be multiples of the erase size. Aligned 64 KiB pieces go to the
 * driver as one request, so rtl8676-sf erases them with one block command.
 * The boot/config ranges of the chip stay refused by the driver unless they
 * were unlocked on purpose (/sys/module/rtl8676_sf/parameters/unlock_*).
 *
 * GPL-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <sys/ioctl.h>

/* include/mtd/mtd-abi.h of Linux 2.6.30, inlined so this builds without
 * kernel headers; the struct size is part of the ioctl numbers. */
struct mtd_info_user {
	unsigned char type;
	unsigned int flags;
	unsigned int size;
	unsigned int erasesize;
	unsigned int writesize;
	unsigned int oobsize;
	unsigned int ecctype;
	unsigned int eccsize;
};
struct erase_info_user {
	unsigned int start;
	unsigned int length;
};
#define MEMGETINFO _IOR('M', 1, struct mtd_info_user)
#define MEMERASE   _IOW('M', 2, struct erase_info_user)

#define BLOCK64K 0x10000u

static int parse_size(const char *s, unsigned int *out)
{
	char *end;
	unsigned long v;

	errno = 0;
	v = strtoul(s, &end, 0);
	if (errno || end == s)
		return -1;
	if (*end == 'k' || *end == 'K') {
		v *= 1024;
		end++;
	} else if (*end == 'm' || *end == 'M') {
		v *= 1024 * 1024;
		end++;
	}
	if (*end || v > 0xffffffffUL)
		return -1;
	*out = (unsigned int)v;
	return 0;
}

int main(int argc, char **argv)
{
	struct mtd_info_user info;
	struct erase_info_user er;
	unsigned int start, length, off, end;
	int fd;

	if (argc != 2 && argc != 4) {
		fprintf(stderr, "usage: %s /dev/mtdN [OFFSET LENGTH]\n", argv[0]);
		return 2;
	}
	fd = open(argv[1], O_RDWR);
	if (fd < 0) {
		perror(argv[1]);
		return 1;
	}
	if (ioctl(fd, MEMGETINFO, &info) != 0) {
		perror("MEMGETINFO");
		close(fd);
		return 1;
	}
	if (!info.erasesize) {
		fprintf(stderr, "%s: erase size 0\n", argv[1]);
		close(fd);
		return 1;
	}
	start = 0;
	length = info.size;
	if (argc == 4) {
		if (parse_size(argv[2], &start) || parse_size(argv[3], &length)) {
			fprintf(stderr, "bad OFFSET or LENGTH\n");
			close(fd);
			return 2;
		}
		if (!length || start % info.erasesize || length % info.erasesize) {
			fprintf(stderr, "OFFSET and LENGTH must be non-zero multiples of %#x\n",
				info.erasesize);
			close(fd);
			return 2;
		}
		if (start > info.size || length > info.size - start) {
			fprintf(stderr, "range %#x+%#x is outside %s (%#x bytes)\n",
				start, length, argv[1], info.size);
			close(fd);
			return 2;
		}
	}
	end = start + length;
	printf("%s: %u KiB, erase %u KiB; erasing %#x..%#x (%u KiB)\n", argv[1],
	       info.size >> 10, info.erasesize >> 10, start, end - 1, length >> 10);
	for (off = start; off < end; off += er.length) {
		er.start = off;
		er.length = info.erasesize;
		if (BLOCK64K % info.erasesize == 0 && off % BLOCK64K == 0 &&
		    end - off >= BLOCK64K)
			er.length = BLOCK64K;
		if (ioctl(fd, MEMERASE, &er) != 0) {
			fprintf(stderr, "\nerase at %#x: %s\n", off, strerror(errno));
			close(fd);
			return 1;
		}
		putchar('.');
		fflush(stdout);
	}
	putchar('\n');
	close(fd);
	return 0;
}
