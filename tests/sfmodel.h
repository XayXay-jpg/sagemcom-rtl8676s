/*
 * Behavioural model of the RTL8676 SPI flash controller plus a Macronix-style
 * SPI NOR chip, for host and Unicorn tests of rtl8676_sf_core.c. It exposes
 * the two 32-bit registers SFCSR and SFDR and mimics the chip: RDID, RDSR,
 * WRSR, WREN/WRDI (WEL), READ, PP (clears bits within one page), SE (4 KiB),
 * BE (64 KiB), WIP timing and BP write-protection.
 *
 * The controller drives SPI through SFCSR (CS in bits 31:30, LEN=n-1 in 29:28,
 * READY bit 27) and SFDR (one access = LEN bytes, MSB first). CS is asserted
 * while bit 30 is 0; the first SFDR byte after assertion is the opcode.
 *
 * GPL-2.0
 */
#ifndef SFMODEL_H
#define SFMODEL_H

#include <stdint.h>
#include <string.h>

#define M_SIZE   0x400000u
#define M_PAGE   256u
#define M_JEDEC  0xc22016u	/* KH25L3233F */

struct sfmodel {
	uint8_t mem[M_SIZE];
	uint32_t sfcsr;
	uint32_t sfdr_latch;	/* last value read back from SFDR */
	int selected;		/* CS asserted now */
	int need_opcode;	/* next byte is a fresh command opcode */
	uint8_t cmd;
	int phase;		/* data bytes seen in the current command */
	uint32_t addr;
	uint8_t status;		/* b0 WIP, b1 WEL, b2-5 BP, b6 QE */
	uint32_t id_shift;
	uint32_t pp_base;
	int busy_reads;		/* RDSR reads still reporting WIP */
	int stuck_wip;		/* chip never finishes: WIP stays set */
	int ready_stall;	/* SFCSR READY reads to withhold (hung ctrl) */
	int bp_locked_pin;	/* WP#/SRWD: WRSR cannot clear BP */
	uint32_t erases, programs;
	uint32_t cs_pulses;	/* CS falling edges seen */
};

static void sfm_init(struct sfmodel *m)
{
	memset(m, 0, sizeof(*m));
	memset(m->mem, 0xff, sizeof(m->mem));
	m->sfcsr = (1u << 27);		/* READY, CS released */
	m->status = 0x40;		/* QE set */
	m->need_opcode = 1;
}

static void sfm_opcode(struct sfmodel *m, uint8_t b)
{
	m->cmd = b;
	m->phase = 0;
	m->addr = 0;
	switch (b) {
	case 0x9f: m->id_shift = M_JEDEC; break;
	case 0x06: m->status |= 0x02; break;		/* WREN */
	case 0x04: m->status &= ~0x02; break;		/* WRDI */
	default: break;
	}
}

static uint8_t sfm_data(struct sfmodel *m, uint8_t b)
{
	uint8_t out = 0xff;
	m->phase++;
	switch (m->cmd) {
	case 0x9f:
		out = (uint8_t)(m->id_shift >> 16);
		m->id_shift <<= 8;
		break;
	case 0x05:
		out = m->status;
		if (m->stuck_wip) {
			out |= 0x01;
		} else if (m->busy_reads > 0) {
			out |= 0x01;
			if (--m->busy_reads == 0)
				m->status &= ~0x03;	/* finish: WIP,WEL off */
		}
		break;
	case 0x01:
		if (m->phase == 1 && (m->status & 0x02)) {
			uint8_t keep = m->bp_locked_pin ? (m->status & 0x3c) : 0;
			m->status = (m->status & 0xc0) | (b & 0x3c) | keep;
			m->status &= ~0x02;
		}
		break;
	case 0x03:
		if (m->phase <= 3) {
			m->addr = (m->addr << 8) | b;
		} else {
			out = m->mem[m->addr & (M_SIZE - 1)];
			m->addr++;
		}
		break;
	case 0x02:
		if (m->phase <= 3) {
			m->addr = (m->addr << 8) | b;
			if (m->phase == 3)
				m->pp_base = m->addr & ~(M_PAGE - 1);
		} else if (m->status & 0x02) {
			uint32_t off = m->pp_base | (m->addr & (M_PAGE - 1));
			m->mem[off & (M_SIZE - 1)] &= b;	/* program: 1->0 */
			m->addr = m->pp_base | ((m->addr + 1) & (M_PAGE - 1));
		}
		break;
	case 0x20:
	case 0xd8:
		if (m->phase <= 3) {
			m->addr = (m->addr << 8) | b;
			if (m->phase == 3 && (m->status & 0x02) &&
			    !(m->status & 0x3c)) {
				uint32_t sz = (m->cmd == 0xd8) ? 0x10000u : 0x1000u;
				uint32_t base = m->addr & ~(sz - 1);
				memset(m->mem + (base & (M_SIZE - 1)), 0xff, sz);
				m->erases++;
			}
		}
		break;
	default:
		break;
	}
	return out;
}

/* CS field (bits 31:30): 0 CS0&CS1, 1 CS0, 2 CS1, 3 none. The driver uses 1
 * to select the chip and 3 to release it. */
static void sfm_update_cs(struct sfmodel *m, uint32_t csr)
{
	int sel = ((csr >> 30) & 3) != 3;
	if (sel && !m->selected) {
		/* Falling edge: the chip forgets any previous command. */
		m->need_opcode = 1;
		m->cmd = 0;
		m->phase = 0;
		m->cs_pulses++;
	} else if (!sel && m->selected) {
		/* CS released: a PP/SE/BE now actually starts, if its address
		 * was complete and WEL was set. */
		if ((m->cmd == 0x02 || m->cmd == 0x20 || m->cmd == 0xd8) &&
		    m->phase >= 3 && (m->status & 0x02)) {
			if (m->cmd == 0x02) {
				m->programs++;
			}
			m->status |= 0x01;	/* WIP */
			m->busy_reads = 2;
			/* erase already applied to mem at address phase */
		}
		m->need_opcode = 1;
	}
	m->selected = sel;
}

/* Memory-mapped register write from the driver. */
static void sfm_write_reg(struct sfmodel *m, uint32_t paddr, uint32_t val)
{
	if (paddr == 0xb8001208) {		/* SFCSR */
		sfm_update_cs(m, val);
		m->sfcsr = val | (1u << 27);	/* controller reports READY */
		if (m->ready_stall > 0) {
			m->sfcsr &= ~(1u << 27);
			m->ready_stall--;
		}
	} else if (paddr == 0xb800120c) {	/* SFDR write = transfer */
		int n = (int)((m->sfcsr >> 28) & 3) + 1;
		int i;
		if (m->selected) {
			for (i = 0; i < n; i++) {
				uint8_t b = (uint8_t)(val >> (24 - 8 * i));
				if (m->need_opcode) {
					sfm_opcode(m, b);
					m->need_opcode = 0;
				} else {
					sfm_data(m, b);
				}
			}
		}
	}
}

/* Memory-mapped register read from the driver. */
static uint32_t sfm_read_reg(struct sfmodel *m, uint32_t paddr)
{
	if (paddr == 0xb8001208) {		/* SFCSR: READY unless stalled */
		uint32_t v = m->sfcsr;
		if (m->ready_stall > 0) {
			v &= ~(1u << 27);
			m->ready_stall--;
		} else {
			v |= (1u << 27);
		}
		return v;
	}
	if (paddr == 0xb800120c) {		/* SFDR read = transfer in */
		int n = (int)((m->sfcsr >> 28) & 3) + 1;
		uint32_t out = 0;
		int i;
		for (i = 0; i < n; i++) {
			uint8_t r = 0xff;
			if (m->selected && !m->need_opcode)
				r = sfm_data(m, 0xff);
			out = (out << 8) | r;
		}
		return out << (8 * (4 - n));
	}
	return 0;
}

#endif
