/*
 * JEDEC id table for the RTL8676 SPI flash driver. Kept as C so the host and
 * Unicorn tests link the exact table the kernel uses. The board chip is the
 * Macronix-compatible KH25L3233F (ID C2 20 16); the rest are common 2-16 MiB
 * SPI NOR parts with 4 KiB sectors so a replacement board still works.
 *
 * GPL-2.0
 */
#include "rtl8676_sf_core.h"

struct sf_id {
	u32 jedec;	/* 24-bit RDID: mfr, type, capacity */
	u32 size;
	int sector4k;
	const char *name;
};

static const struct sf_id sf_ids[] = {
	{ 0xc22016, 0x400000, 1, "MX25L3233F/KH25L3233F" },
	{ 0xc22015, 0x200000, 1, "MX25L1606E" },
	{ 0xc22017, 0x800000, 1, "MX25L6406E" },
	{ 0xc22018, 0x1000000, 1, "MX25L12835F" },
	{ 0xef4016, 0x400000, 1, "W25Q32" },
	{ 0xef4015, 0x200000, 1, "W25Q16" },
	{ 0xef4017, 0x800000, 1, "W25Q64" },
	{ 0xef4018, 0x1000000, 1, "W25Q128" },
	{ 0x012016, 0x400000, 1, "S25FL032P" },
	{ 0x202016, 0x400000, 1, "M25P32/N25Q032" },
	{ 0x1c3016, 0x400000, 1, "EN25Q32" },
	{ 0xbf254a, 0x400000, 1, "SST25VF032B" },
	{ 0x000000, 0, 0, 0 },
};

const char *sf_lookup_name(u32 jedec, u32 *size, int *sector4k)
{
	const struct sf_id *p;

	for (p = sf_ids; p->jedec; p++) {
		if (p->jedec == jedec) {
			if (size)
				*size = p->size;
			if (sector4k)
				*sector4k = p->sector4k;
			return p->name;
		}
	}
	return 0;
}
