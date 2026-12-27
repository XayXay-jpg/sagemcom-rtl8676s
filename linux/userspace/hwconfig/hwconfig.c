/*
 * Read the factory HW config of the F@st 2304 ER (Flash 0x4000, 8 KiB) and
 * print it, one field of it, or the LAN MAC. Read-only. Router port.
 *
 *     hwconfig                 whole XML
 *     hwconfig KEY             value of <V N="KEY" V="..."/>
 *     hwconfig -m              ELAN_MAC_ADDR as aa:bb:cc:dd:ee:ff (exit 1 if
 *                              missing or not a usable unicast address)
 *     hwconfig -d DEV -o OFF   other device/offset (default /dev/mtd0, 0x4000;
 *                              the SW config copies are at 0x3f0000/0x3f8000)
 *
 * Format (from the dump; matches the stock log "preLen:394, unPreLen:901"):
 * 4-byte big-endian compressed length, 4 more header bytes, then Okumura LZSS
 * (N=4096, F=18, THRESHOLD=2, flag byte LSB first, 1 = literal) producing
 * "<Config_Information_File_8671>" XML.
 *
 * GPL-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>

#define AREA	32768		/* HW config 8 KiB, SW config copies 32 KiB */
#define LZ_N	4096
#define LZ_F	18
#define LZ_T	2
#define OUT_MAX	65536

static int lzss(const unsigned char *src, int len, unsigned char *out, int max)
{
	unsigned char buf[LZ_N];
	int r = LZ_N - LZ_F, i = 0, o = 0;
	unsigned int flags = 0;

	memset(buf, ' ', sizeof(buf));
	while (i < len) {
		flags >>= 1;
		if (!(flags & 0x100)) {
			flags = src[i++] | 0xff00;
			if (i >= len)
				break;
		}
		if (flags & 1) {
			if (o >= max)
				return -1;
			out[o++] = buf[r] = src[i++];
			r = (r + 1) & (LZ_N - 1);
		} else {
			int pos, n, k;
			if (i + 1 >= len)
				break;
			pos = src[i] | ((src[i + 1] & 0xf0) << 4);
			n = (src[i + 1] & 0x0f) + LZ_T;
			i += 2;
			for (k = 0; k <= n; k++) {
				if (o >= max)
					return -1;
				out[o++] = buf[r] = buf[(pos + k) & (LZ_N - 1)];
				r = (r + 1) & (LZ_N - 1);
			}
		}
	}
	return o;
}

/* Value of <V N="key" V="value"/>, copied into val; 0 on success. */
static int field(const char *xml, const char *key, char *val, size_t max)
{
	char pat[128];
	const char *p, *e;

	if (snprintf(pat, sizeof(pat), "N=\"%s\" V=\"", key) >= (int)sizeof(pat))
		return -1;
	p = strstr(xml, pat);
	if (!p)
		return -1;
	p += strlen(pat);
	e = strchr(p, '"');
	if (!e || (size_t)(e - p) >= max)
		return -1;
	memcpy(val, p, e - p);
	val[e - p] = 0;
	return 0;
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/mtd0", *key = NULL;
	unsigned long off = 0x4000;
	static unsigned char area[AREA];
	static unsigned char xml[OUT_MAX + 1];
	int mac = 0, fd, clen, n, i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-m"))
			mac = 1;
		else if (!strcmp(argv[i], "-d") && i + 1 < argc)
			dev = argv[++i];
		else if (!strcmp(argv[i], "-o") && i + 1 < argc)
			off = strtoul(argv[++i], NULL, 0);
		else if (argv[i][0] == '-') {
			fprintf(stderr, "usage: %s [-d DEV] [-o OFFSET] [-m | KEY]\n", argv[0]);
			return 2;
		} else
			key = argv[i];
	}
	fd = open(dev, O_RDONLY);
	if (fd < 0 || lseek(fd, (off_t)off, SEEK_SET) == (off_t)-1) {
		perror(dev);
		return 1;
	}
	n = read(fd, area, AREA);
	close(fd);
	if (n < 8) {
		fprintf(stderr, "hwconfig: short read at %#lx\n", off);
		return 1;
	}
	clen = (area[0] << 24) | (area[1] << 16) | (area[2] << 8) | area[3];
	if (clen <= 0 || clen > n - 8) {
		fprintf(stderr, "hwconfig: no config at %#lx (length %#x)\n", off, clen);
		return 1;
	}
	n = lzss(area + 8, clen, xml, OUT_MAX);
	if (n <= 0 || strncmp((char *)xml, "<Config_Information_File", 24)) {
		fprintf(stderr, "hwconfig: config at %#lx does not decode\n", off);
		return 1;
	}
	xml[n] = 0;

	if (mac) {
		char v[64], hex[13];
		int k = 0;
		if (field((char *)xml, "ELAN_MAC_ADDR", v, sizeof(v)))
			return 1;
		for (i = 0; v[i] && k < 12; i++)
			if (isxdigit((unsigned char)v[i]))
				hex[k++] = tolower((unsigned char)v[i]);
			else if (v[i] != ':' && v[i] != '-')
				return 1;
		hex[k] = 0;
		/* 12 hex digits, unicast (bit 0 of the first byte clear), not all zero */
		if (k != 12 || v[i] || strspn(hex, "0") == 12 ||
		    (strtoul((char[]){hex[0], hex[1], 0}, NULL, 16) & 1))
			return 1;
		printf("%.2s:%.2s:%.2s:%.2s:%.2s:%.2s\n", hex, hex + 2, hex + 4, hex + 6, hex + 8, hex + 10);
		return 0;
	}
	if (key) {
		char v[512];
		if (field((char *)xml, key, v, sizeof(v))) {
			fprintf(stderr, "hwconfig: no field %s\n", key);
			return 1;
		}
		puts(v);
		return 0;
	}
	fwrite(xml, 1, n, stdout);
	return 0;
}
