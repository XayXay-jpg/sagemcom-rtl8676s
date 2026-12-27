/*
 * RTL8676 SPI flash controller (SFCSR/SFDR PIO) protocol core.
 *
 * Shared by the kernel MTD driver (rtl8676_sf.c) and the VM tests: the same
 * file is built into the kernel, into a host test against a C chip model and
 * into a MIPS test object run under Unicorn. Register sequences follow the
 * vendor kernel objects, the TBS loader source and the VERIWAVE loader.
 *
 * GPL-2.0
 */
#ifndef RTL8676_SF_CORE_H
#define RTL8676_SF_CORE_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/errno.h>
#else
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
typedef uint8_t u8;
typedef uint32_t u32;
#endif

/* SFCSR fields */
#define SF_CS_CHIP0	(1u << 30)
#define SF_CS_NONE	(3u << 30)
#define SF_LEN(n)	((u32)((n) - 1) << 28)	/* 1..4 bytes per SFDR access */
#define SF_READY	(1u << 27)

/* SPI NOR commands */
#define SF_CMD_WRSR	0x01
#define SF_CMD_PP	0x02
#define SF_CMD_READ	0x03
#define SF_CMD_RDSR	0x05
#define SF_CMD_WREN	0x06
#define SF_CMD_SE4K	0x20
#define SF_CMD_RDID	0x9f
#define SF_CMD_BE64K	0xd8

#define SF_SR_WIP	0x01
#define SF_SR_WEL	0x02
#define SF_SR_BP	0x3c	/* BP0..BP3 */
#define SF_SR_QE	0x40	/* kept when protection is cleared */

#define SF_PAGE		256u
#define SF_SECTOR	0x1000u
#define SF_BLOCK	0x10000u
#define SF_MAX_SIZE	0x1000000u	/* 24-bit addressing */

/* Timeouts (ms), generous against KH25L3233F/MX25L3233F maxima. */
#define SF_TMO_PP	50
#define SF_TMO_WRSR	100
#define SF_TMO_SE4K	1000
#define SF_TMO_BE64K	4000

/* Polls of the controller READY bit before the controller counts as hung. */
#define SF_READY_SPIN	2000000u

struct sf_chip {
	volatile u32 *sfcsr;
	volatile u32 *sfdr;
	u32 jedec;		/* 24-bit RDID */
	u32 size;
	int sector4k;		/* chip supports 0x20 */
	const char *name;
	int verify;		/* read back after program/erase */
	int hw_fault;		/* controller READY timeout seen */
	/* Protected [start, end) ranges and whether each is unlocked. */
	u32 lock_start[2], lock_end[2];
	int unlocked[2];
	/* statistics */
	u32 n_erase, n_program, n_errors;
	u32 bp_cleared;
};

/* Register access. The kernel path is a plain volatile dereference; the VM
 * test path (SF_TEST_MODEL) routes the physical address to the chip model. */
#ifdef SF_TEST_MODEL
#include <stdint.h>
uint32_t sf_model_read(uint32_t paddr);
void sf_model_write(uint32_t paddr, uint32_t val);
#define SFCSR_RD(c)     sf_model_read((uint32_t)(uintptr_t)(c)->sfcsr)
#define SFCSR_WR(c, v)  sf_model_write((uint32_t)(uintptr_t)(c)->sfcsr, (v))
#define SFDR_RD(c)      sf_model_read((uint32_t)(uintptr_t)(c)->sfdr)
#define SFDR_WR(c, v)   sf_model_write((uint32_t)(uintptr_t)(c)->sfdr, (v))
#else
#define SFCSR_RD(c)     (*(c)->sfcsr)
#define SFCSR_WR(c, v)  (*(c)->sfcsr = (v))
#define SFDR_RD(c)      (*(c)->sfdr)
#define SFDR_WR(c, v)   (*(c)->sfdr = (v))
#endif

/* Environment, implemented by the kernel glue or by the test harness. */
unsigned long sf_os_ms(void);		/* monotonic milliseconds */
void sf_os_sleep(unsigned int ms);	/* may sleep; 0 = just yield */
void sf_os_relax(void);			/* short busy-wait pause */
void sf_os_udelay(unsigned int us);	/* busy-wait delay */

/* Two chip-select pulses with no data (vendor spi_pio_init): ends whatever
 * the controller or the chip was in the middle of before a new command. */
int sf_cs_reset(struct sf_chip *c);
int sf_probe(struct sf_chip *c);
int sf_read_sr(struct sf_chip *c, u8 *sr);
int sf_read(struct sf_chip *c, u32 addr, u8 *buf, u32 len);
/* Program; *done gets the bytes written and verified. */
int sf_program(struct sf_chip *c, u32 addr, const u8 *buf, u32 len, u32 *done);
/* Erase [addr, addr+len): 64 KiB blocks where aligned, else 4 KiB sectors.
 * *fail_addr gets the failing sector start on error. */
int sf_erase(struct sf_chip *c, u32 addr, u32 len, u32 *fail_addr);
/* -EROFS if [addr, addr+len) touches a locked range, -EINVAL if outside. */
int sf_check_range(struct sf_chip *c, u32 addr, u32 len, int modify);
/* Clear BP bits (keeps QE); -EROFS if they stay set (WP# pin / SRWD). */
int sf_unprotect(struct sf_chip *c);
const char *sf_lookup_name(u32 jedec, u32 *size, int *sector4k);

#endif
