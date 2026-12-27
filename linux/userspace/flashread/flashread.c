/* flashread: copy the memory-mapped SPI flash window to stdout, read-only.
 * The loader dumped this window with `d 0xbfc00000` (KSEG1 of physical
 * 0x1fc00000, 4 MiB); two such dumps match. The mapping is PROT_READ, so this
 * program can not issue flash commands or stores.
 * Usage: flashread [offset [length]] > file    (hex or decimal, default all)
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#define FLASH_PHYS 0x1fc00000ul
#define FLASH_SIZE 0x400000ul

int main(int argc, char **argv)
{
	unsigned long off = argc > 1 ? strtoul(argv[1], NULL, 0) : 0;
	unsigned long len = argc > 2 ? strtoul(argv[2], NULL, 0) : FLASH_SIZE - off;
	const unsigned char *flash;
	int fd;

	if (off > FLASH_SIZE || len > FLASH_SIZE - off) {
		fprintf(stderr, "flashread: range outside 0..0x%lx\n", FLASH_SIZE);
		return 2;
	}
	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		perror("flashread: /dev/mem");
		return 1;
	}
	flash = mmap(NULL, FLASH_SIZE, PROT_READ, MAP_SHARED, fd, FLASH_PHYS);
	if (flash == MAP_FAILED) {
		perror("flashread: mmap");
		return 1;
	}
	while (len) {
		ssize_t n = write(1, flash + off, len > 65536 ? 65536 : len);
		if (n <= 0) {
			perror("flashread: write");
			return 1;
		}
		off += n;
		len -= n;
	}
	return 0;
}
