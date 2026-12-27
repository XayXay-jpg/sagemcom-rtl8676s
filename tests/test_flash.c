/*
 * Host test of rtl8676_sf_core.c against the SPI controller/chip model. Builds
 * the real driver core (SF_TEST_MODEL routes register access to the model) and
 * exercises probe, read, erase (4 KiB and 64 KiB), unaligned program, verify,
 * protected-range rejection, controller hang and chip-busy timeouts, and BP
 * unprotect. Run in the VM: no device access.
 *
 * GPL-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "sfmodel.h"
#include "rtl8676_sf_core.h"

static struct sfmodel g_model;
static unsigned long g_clock_ms;

uint32_t sf_model_read(uint32_t paddr) { return sfm_read_reg(&g_model, paddr); }
void sf_model_write(uint32_t paddr, uint32_t val) { sfm_write_reg(&g_model, paddr, val); }
unsigned long sf_os_ms(void) { return g_clock_ms; }
void sf_os_sleep(unsigned int ms) { g_clock_ms += ms ? ms : 1; }
void sf_os_relax(void) { g_clock_ms += 0; }
void sf_os_udelay(unsigned int us) { (void)us; }

/* Leave the model as the memory-mapped read engine might: CS still asserted
 * in the middle of a READ that started at addr. */
static void leave_cs_asserted_mid_read(uint32_t addr)
{
	sfm_write_reg(&g_model, 0xb8001208u, (3u << 28) | (1u << 30) | (1u << 27));
	sfm_write_reg(&g_model, 0xb800120cu, (0x03u << 24) | addr);
	(void)sfm_read_reg(&g_model, 0xb800120cu);	/* 4 data bytes clocked */
}

static int fails;
#define CHECK(cond, msg) do { \
	if (cond) { printf("  ok   %s\n", msg); } \
	else { printf("  FAIL %s\n", msg); fails++; } } while (0)

static void chip_init(struct sf_chip *c)
{
	sfm_init(&g_model);
	memset(c, 0, sizeof(*c));
	c->sfcsr = (volatile u32 *)(uintptr_t)0xb8001208u;
	c->sfdr = (volatile u32 *)(uintptr_t)0xb800120cu;
	c->verify = 1;
}

int main(void)
{
	struct sf_chip c;
	u8 buf[1024], rb[1024];
	u32 done, fail;
	u8 sr;
	int r, i;

	printf("RTL8676 SPI flash core tests\n");

	/* 1. probe / id */
	chip_init(&c);
	r = sf_probe(&c);
	CHECK(r == 0 && c.jedec == M_JEDEC, "probe reads JEDEC C2 20 16");
	CHECK(c.size == 0x400000 && c.sector4k, "size 4 MiB, 4 KiB sectors");

	/* 2. read of erased chip returns 0xFF */
	r = sf_read(&c, 0x12345, rb, 64);
	for (i = 0; i < 64; i++) if (rb[i] != 0xff) break;
	CHECK(r == 0 && i == 64, "erased read is all 0xFF");

	/* 3. program within a page, read back */
	for (i = 0; i < 200; i++) buf[i] = (u8)(i * 7 + 1);
	r = sf_program(&c, 0x20010, buf, 200, &done);
	CHECK(r == 0 && done == 200, "program 200 bytes");
	r = sf_read(&c, 0x20010, rb, 200);
	CHECK(r == 0 && memcmp(rb, buf, 200) == 0, "read back matches");

	/* 4. unaligned, page-crossing program */
	for (i = 0; i < 600; i++) buf[i] = (u8)(255 - (i & 0xff));
	r = sf_program(&c, 0x300fe, buf, 600, &done);
	CHECK(r == 0 && done == 600, "program 600 bytes across 3 pages");
	r = sf_read(&c, 0x300fe, rb, 600);
	CHECK(r == 0 && memcmp(rb, buf, 600) == 0, "page-crossing read back matches");

	/* 5. 4 KiB sector erase restores 0xFF */
	r = sf_erase(&c, 0x20000, 0x1000, &fail);
	r |= sf_read(&c, 0x20010, rb, 200);
	for (i = 0; i < 200; i++) if (rb[i] != 0xff) break;
	CHECK(r == 0 && i == 200 && c.n_erase == 1, "4 KiB sector erase");

	/* 6. 64 KiB block erase over a 64 KiB-aligned span uses one BE */
	for (i = 0; i < 256; i++) buf[i] = (u8)i;
	sf_program(&c, 0x80000, buf, 256, &done);
	c.n_erase = 0;
	g_model.erases = 0;
	r = sf_erase(&c, 0x80000, 0x10000, &fail);
	CHECK(r == 0 && g_model.erases == 1, "64 KiB span is one block erase");

	/* 7. program only clears bits (needs erase first) */
	memset(buf, 0x0f, 16);
	sf_program(&c, 0x90000, buf, 16, &done);
	memset(buf, 0xf0, 16);
	sf_program(&c, 0x90000, buf, 16, &done);	/* 0x0f & 0xf0 = 0x00 */
	sf_read(&c, 0x90000, rb, 16);
	for (i = 0; i < 16; i++) if (rb[i] != 0x00) break;
	CHECK(i == 16, "program AND-only: 0x0f then 0xf0 => 0x00");

	/* 8. protected-range check (driver-level policy lives in the core) */
	c.lock_start[0] = 0; c.lock_end[0] = 0x10000; c.unlocked[0] = 0;
	c.lock_start[1] = c.size - 0x10000; c.lock_end[1] = c.size; c.unlocked[1] = 0;
	CHECK(sf_check_range(&c, 0x8000, 0x100, 1) == -EROFS, "write into boot rejected");
	CHECK(sf_check_range(&c, c.size - 0x10, 0x10, 1) == -EROFS, "write into config rejected");
	CHECK(sf_check_range(&c, 0x200000, 0x1000, 1) == 0, "write into data allowed");
	CHECK(sf_check_range(&c, 0, 0x10, 0) == 0, "read of boot allowed");
	c.unlocked[0] = 1;
	CHECK(sf_check_range(&c, 0x8000, 0x100, 1) == 0, "boot write allowed after unlock");
	CHECK(sf_check_range(&c, c.size, 0x10, 1) == -EINVAL, "write past end rejected");

	/* 9. controller hang -> -EIO, flagged, not an infinite loop */
	chip_init(&c);
	sf_probe(&c);
	g_model.ready_stall = SF_READY_SPIN + 10;
	r = sf_read_sr(&c, &sr);
	CHECK(r == -EIO && c.hw_fault, "hung controller returns -EIO");

	/* 10. chip busy forever -> WIP timeout */
	chip_init(&c);
	sf_probe(&c);
	g_model.stuck_wip = 1;		/* never clears WIP */
	g_clock_ms = 0;
	memset(buf, 0x55, 4);
	r = sf_program(&c, 0xa0000, buf, 4, &done);
	CHECK(r == -ETIMEDOUT, "stuck WIP returns -ETIMEDOUT");

	/* 11. BP unprotect clears protection, keeps QE */
	chip_init(&c);
	sf_probe(&c);
	g_model.status = 0x40 | 0x1c;	/* QE + BP0..2 set */
	r = sf_unprotect(&c);
	sf_read_sr(&c, &sr);
	CHECK(r == 0 && !(sr & SF_SR_BP) && (sr & SF_SR_QE), "BP cleared, QE kept");

	/* 12. BP latched by WP#/SRWD -> -EROFS */
	chip_init(&c);
	sf_probe(&c);
	g_model.status = 0x40 | 0x1c;
	g_model.bp_locked_pin = 1;
	r = sf_unprotect(&c);
	CHECK(r == -EROFS, "BP stuck (WP#) reports -EROFS");

	/* 13. CS reset (vendor spi_pio_init): two pulses, no command, no data */
	chip_init(&c);
	r = sf_cs_reset(&c);
	CHECK(r == 0 && g_model.cs_pulses == 2 && g_model.cmd == 0 &&
	      g_model.erases == 0 && g_model.programs == 0,
	      "CS reset: 2 pulses, no command reaches the chip");

	/* 14. CS left asserted mid-READ (e.g. flashread window) is recovered */
	chip_init(&c);
	memcpy(g_model.mem + 0x1000, "\x11\x22\x33\x44", 4);
	leave_cs_asserted_mid_read(0x1000);
	r = sf_probe(&c);
	CHECK(r == 0 && c.jedec == M_JEDEC, "probe after CS left asserted reads the right ID");
	leave_cs_asserted_mid_read(0);
	r = sf_read(&c, 0x1000, rb, 4);
	CHECK(r == 0 && memcmp(rb, "\x11\x22\x33\x44", 4) == 0,
	      "read after CS left asserted returns the right data");
	leave_cs_asserted_mid_read(0);
	memset(buf, 0x5a, 8);
	r = sf_program(&c, 0x2000, buf, 8, &done);
	sf_read(&c, 0x2000, rb, 8);
	CHECK(r == 0 && done == 8 && memcmp(rb, buf, 8) == 0,
	      "program after CS left asserted lands at the right address");
	leave_cs_asserted_mid_read(0);
	r = sf_erase(&c, 0x2000, 0x1000, &fail);
	sf_read(&c, 0x2000, rb, 8);
	CHECK(r == 0 && rb[0] == 0xff && rb[7] == 0xff &&
	      g_model.mem[0x1000] == 0x11,
	      "erase after CS left asserted hits only the requested sector");

	/* 15. verify reads after program do not add CS reset pulses */
	chip_init(&c);
	sf_probe(&c);
	g_model.cs_pulses = 0;
	memset(buf, 0x33, 256);
	sf_program(&c, 0x30000, buf, 256, &done);
	/* reset 2 + WREN 1 + PP 1 + RDSR polls + verify READ 1 */
	CHECK(g_model.cs_pulses >= 5 && g_model.cs_pulses <= 8,
	      "program uses one CS reset, verify read adds no extra reset");

	printf(fails ? "\n%d FAILED\n" : "\nALL PASSED\n", fails);
	return fails ? 1 : 0;
}
