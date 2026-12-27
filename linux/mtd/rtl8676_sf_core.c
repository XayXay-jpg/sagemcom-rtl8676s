/*
 * RTL8676 SPI flash controller protocol core: ID, status, read, page program,
 * sector/block erase, software protection. No locking and no partition policy
 * here; the MTD driver (rtl8676_sf.c) adds the mutex, the partitions and the
 * default boot/config write-protection. Self-contained so the VM can build it
 * for host and Unicorn tests.
 *
 * GPL-2.0
 */
#include "rtl8676_sf_core.h"

static int sf_wait_ready(struct sf_chip *c)
{
	u32 spin = SF_READY_SPIN;
	while (!(SFCSR_RD(c) & SF_READY)) {
		if (--spin == 0) {
			c->hw_fault = 1;
			c->n_errors++;
			return -EIO;
		}
		sf_os_relax();
	}
	return 0;
}

/* One SFDR access: write transfers data_in, read returns *out. */
static int sf_xfer(struct sf_chip *c, u32 csr, u32 data, u32 *out)
{
	int r = sf_wait_ready(c);
	if (r)
		return r;
	SFCSR_WR(c, csr);
	if (out)
		*out = SFDR_RD(c);
	else
		SFDR_WR(c, data);
	return 0;
}

static void sf_deselect(struct sf_chip *c)
{
	if (SFCSR_RD(c) & SF_READY)
		SFCSR_WR(c, SF_LEN(1) | SF_CS_NONE | SF_READY);
}

/*
 * A SPI NOR chip starts a command on the CS falling edge and ends it on the
 * rising edge. If CS was left asserted (memory-mapped reads through the
 * 0xBFC00000 window, e.g. flashread, or an interrupted transfer), our opcode
 * would be taken as data of the old command. Pulse CS twice without clocking
 * any data, as the vendor kernel (spi_pio_init) and the TBS loader do before
 * probing, erasing and programming. No command reaches the chip.
 */
int sf_cs_reset(struct sf_chip *c)
{
	int i, r;

	for (i = 0; i < 2; i++) {
		r = sf_wait_ready(c);
		if (r)
			return r;
		SFCSR_WR(c, SF_LEN(4) | SF_CS_CHIP0 | SF_READY);
		r = sf_wait_ready(c);
		if (r)
			return r;
		sf_os_udelay(1);
		SFCSR_WR(c, SF_LEN(4) | SF_CS_NONE | SF_READY);
	}
	return sf_wait_ready(c);
}

/* Send a one-byte opcode with its own chip-select pulse (WREN, etc). */
static int sf_cmd1(struct sf_chip *c, u8 op)
{
	int r = sf_xfer(c, SF_LEN(1) | SF_CS_CHIP0 | SF_READY, (u32)op << 24, NULL);
	if (r)
		return r;
	sf_deselect(c);
	return 0;
}

int sf_read_sr(struct sf_chip *c, u8 *sr)
{
	u32 v;
	int r;

	r = sf_wait_ready(c);
	if (r)
		return r;
	SFCSR_WR(c, SF_LEN(1) | SF_CS_CHIP0 | SF_READY);
	SFDR_WR(c, (u32)SF_CMD_RDSR << 24);
	r = sf_xfer(c, SF_LEN(1) | SF_CS_CHIP0 | SF_READY, 0, &v);
	if (r)
		return r;
	sf_deselect(c);
	*sr = (u8)(v >> 24);
	return 0;
}

static int sf_wait_wip(struct sf_chip *c, unsigned int tmo_ms)
{
	unsigned long start = sf_os_ms();
	u8 sr;

	for (;;) {
		int r = sf_read_sr(c, &sr);
		if (r)
			return r;
		if (!(sr & SF_SR_WIP))
			return 0;
		if (sf_os_ms() - start > tmo_ms) {
			c->n_errors++;
			return -ETIMEDOUT;
		}
		sf_os_sleep(1);
	}
}

int sf_probe(struct sf_chip *c)
{
	u32 v;
	int r;

	r = sf_cs_reset(c);
	if (r)
		return r;
	SFCSR_WR(c, SF_LEN(1) | SF_CS_CHIP0 | SF_READY);
	SFDR_WR(c, (u32)SF_CMD_RDID << 24);
	/* three ID bytes land in the top 24 bits of the next 4-byte read */
	r = sf_xfer(c, SF_LEN(4) | SF_CS_CHIP0 | SF_READY, 0, &v);
	if (r)
		return r;
	sf_deselect(c);
	c->jedec = (v >> 8) & 0x00ffffff;
	c->name = sf_lookup_name(c->jedec, &c->size, &c->sector4k);
	if (!c->name) {
		c->name = "unknown";
		if (!c->size)
			c->size = 0x400000;	/* dumped board size */
		c->sector4k = 0;
		return -ENODEV;
	}
	return 0;
}

/* READ without the CS reset: for read-back right after our own commands. */
static int sf_read_nr(struct sf_chip *c, u32 addr, u8 *buf, u32 len)
{
	u32 i = 0;
	int r;

	if (!len)
		return 0;
	r = sf_wait_ready(c);
	if (r)
		return r;
	SFCSR_WR(c, SF_LEN(4) | SF_CS_CHIP0 | SF_READY);
	SFDR_WR(c, ((u32)SF_CMD_READ << 24) | (addr & 0x00ffffff));
	while (i < len) {
		u32 word;
		u32 n = len - i;
		if (n > 4)
			n = 4;
		r = sf_xfer(c, SF_LEN(4) | SF_CS_CHIP0 | SF_READY, 0, &word);
		if (r) {
			sf_deselect(c);
			return r;
		}
		switch (n) {	/* MSB first in the word */
		case 4: buf[i + 3] = (u8)word;			/* fallthrough */
		case 3: buf[i + 2] = (u8)(word >> 8);		/* fallthrough */
		case 2: buf[i + 1] = (u8)(word >> 16);		/* fallthrough */
		default: buf[i] = (u8)(word >> 24);
		}
		i += n;
	}
	sf_deselect(c);
	return 0;
}

int sf_read(struct sf_chip *c, u32 addr, u8 *buf, u32 len)
{
	int r;

	if (!len)
		return 0;
	r = sf_cs_reset(c);
	if (r)
		return r;
	return sf_read_nr(c, addr, buf, len);
}

/* Program up to one page (<=256 bytes), all within one page boundary. */
static int sf_program_page(struct sf_chip *c, u32 addr, const u8 *buf, u32 len)
{
	u32 i;
	int r;

	r = sf_cmd1(c, SF_CMD_WREN);
	if (r)
		return r;
	r = sf_wait_ready(c);
	if (r)
		return r;
	SFCSR_WR(c, SF_LEN(4) | SF_CS_CHIP0 | SF_READY);
	SFDR_WR(c, ((u32)SF_CMD_PP << 24) | (addr & 0x00ffffff));
	for (i = 0; i < len; i += 4) {
		u32 n = len - i;
		u32 word = 0;
		if (n > 4)
			n = 4;
		switch (n) {	/* pack MSB first */
		case 4: word |= (u32)buf[i + 3];		/* fallthrough */
		case 3: word |= (u32)buf[i + 2] << 8;		/* fallthrough */
		case 2: word |= (u32)buf[i + 1] << 16;		/* fallthrough */
		default: word |= (u32)buf[i] << 24;
		}
		r = sf_wait_ready(c);
		if (r)
			return r;
		SFCSR_WR(c, SF_LEN(n) | SF_CS_CHIP0 | SF_READY);
		SFDR_WR(c, word);
	}
	sf_deselect(c);
	return sf_wait_wip(c, SF_TMO_PP);
}

int sf_program(struct sf_chip *c, u32 addr, const u8 *buf, u32 len, u32 *done)
{
	u32 off = 0;
	int r;

	if (done)
		*done = 0;
	r = sf_cs_reset(c);
	if (r)
		return r;
	while (off < len) {
		u32 page_left = SF_PAGE - ((addr + off) & (SF_PAGE - 1));
		u32 chunk = len - off;
		if (chunk > page_left)
			chunk = page_left;
		r = sf_program_page(c, addr + off, buf + off, chunk);
		if (r)
			return r;
		if (c->verify) {
			u32 j;
			u8 rb[SF_PAGE];
			r = sf_read_nr(c, addr + off, rb, chunk);
			if (r)
				return r;
			for (j = 0; j < chunk; j++) {
				if (rb[j] != buf[off + j]) {
					c->n_errors++;
					return -EIO;
				}
			}
		}
		off += chunk;
		c->n_program++;
		if (done)
			*done = off;
	}
	return 0;
}

static int sf_erase_one(struct sf_chip *c, u32 addr, u8 op, unsigned int tmo)
{
	int r = sf_cmd1(c, SF_CMD_WREN);
	if (r)
		return r;
	r = sf_wait_ready(c);
	if (r)
		return r;
	SFCSR_WR(c, SF_LEN(4) | SF_CS_CHIP0 | SF_READY);
	SFDR_WR(c, ((u32)op << 24) | (addr & 0x00ffffff));
	sf_deselect(c);
	r = sf_wait_wip(c, tmo);
	if (r)
		return r;
	if (c->verify) {
		u32 n = (op == SF_CMD_BE64K) ? SF_BLOCK : SF_SECTOR;
		u32 i;
		u8 rb[256];
		for (i = 0; i < n; i += sizeof(rb)) {
			u32 k;
			r = sf_read_nr(c, addr + i, rb, sizeof(rb));
			if (r)
				return r;
			for (k = 0; k < sizeof(rb); k++) {
				if (rb[k] != 0xff) {
					c->n_errors++;
					return -EIO;
				}
			}
		}
	}
	c->n_erase++;
	return 0;
}

int sf_erase(struct sf_chip *c, u32 addr, u32 len, u32 *fail_addr)
{
	u32 end = addr + len;
	int r;

	if (fail_addr)
		*fail_addr = addr;
	r = sf_cs_reset(c);
	if (r)
		return r;
	/* Caller guarantees 4 KiB alignment of addr and len. */
	while (addr < end) {
		if (fail_addr)
			*fail_addr = addr;
		if ((addr & (SF_BLOCK - 1)) == 0 && end - addr >= SF_BLOCK) {
			r = sf_erase_one(c, addr, SF_CMD_BE64K, SF_TMO_BE64K);
			if (r)
				return r;
			addr += SF_BLOCK;
		} else if (c->sector4k) {
			r = sf_erase_one(c, addr, SF_CMD_SE4K, SF_TMO_SE4K);
			if (r)
				return r;
			addr += SF_SECTOR;
		} else {
			c->n_errors++;
			return -EINVAL;	/* 64 KiB alignment required */
		}
	}
	return 0;
}

int sf_unprotect(struct sf_chip *c)
{
	u8 sr;
	int r = sf_cs_reset(c);
	if (r)
		return r;
	r = sf_read_sr(c, &sr);
	if (r)
		return r;
	if (!(sr & SF_SR_BP))
		return 0;
	r = sf_cmd1(c, SF_CMD_WREN);
	if (r)
		return r;
	r = sf_wait_ready(c);
	if (r)
		return r;
	/* WRSR (0x01) then one data byte: BP cleared, keep QE. */
	SFCSR_WR(c, SF_LEN(1) | SF_CS_CHIP0 | SF_READY);
	SFDR_WR(c, (u32)SF_CMD_WRSR << 24);
	r = sf_xfer(c, SF_LEN(1) | SF_CS_CHIP0 | SF_READY,
		    (u32)(sr & SF_SR_QE) << 24, NULL);
	if (r)
		return r;
	sf_deselect(c);
	r = sf_wait_wip(c, SF_TMO_WRSR);
	if (r)
		return r;
	r = sf_read_sr(c, &sr);
	if (r)
		return r;
	if (sr & SF_SR_BP)
		return -EROFS;	/* WP# asserted or SRWD latched */
	c->bp_cleared++;
	return 0;
}

int sf_check_range(struct sf_chip *c, u32 addr, u32 len, int modify)
{
	u32 end;
	int i;

	if (len == 0)
		return 0;
	if (addr >= c->size || len > c->size - addr)
		return -EINVAL;
	if (!modify)
		return 0;
	end = addr + len;
	for (i = 0; i < 2; i++) {
		if (c->lock_end[i] <= c->lock_start[i])
			continue;
		if (c->unlocked[i])
			continue;
		if (addr < c->lock_end[i] && end > c->lock_start[i])
			return -EROFS;
	}
	return 0;
}
