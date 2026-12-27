/*
 * MTD driver for the RTL8676 SPI flash controller (F@st 2304 ER / RTL8676S).
 *
 * Own driver, written from the vendor-object analysis
 * on top of the mainline MTD
 * core and JFFS2, because the vendor MTD chips/maps are binary-only (.lib).
 *
 * Capabilities the vendor driver lacks: a mutex around every transaction,
 * real timeouts (no hung-forever loops), error returns that propagate, 4 KiB
 * sectors as well as 64 KiB blocks, read-back verification, software BP
 * unprotect, a whole-chip mtd and command-line partitions.
 *
 * Deliberate, non-intrusive guard: the boot (first 64 KiB, loader + HW config
 * with MAC and Wi-Fi calibration) and config (last 64 KiB) ranges are
 * read-only by default, enforced here rather than only by the partition table,
 * because without an external programmer an erased loader bricks the board.
 * Leave both protection flags at their defaults.
 * Probing and reading never write the chip (BP bits are cleared lazily).
 *
 * Devices: mtd0 = whole chip, then the partitions, by default (cmdlinepart):
 *     mtdparts=rtl8676-sf:64k(boot)ro,1984k(firmware),1984k(data),64k(config)ro
 *
 * GPL-2.0
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/sched.h>
#include <linux/io.h>
#include <asm/addrspace.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/partitions.h>

#include "rtl8676_sf_core.h"

#define DRV "rtl8676-sf"

/*
 * Controller register addresses (KSEG1) chosen per chip id by chip_detect() in
 * arch/rlx/bsp/prom.c, as the vendor driver uses them: 0xb8001208/0c on
 * 0412/6239 and, with sagemcom-rtl8676s-core.patch, on our 6333; older 8672
 * parts have them 4 bytes lower. 0 = unknown chip, then we refuse to touch it.
 */
extern unsigned int SFCSR, SFDR;

static int unlock_boot;
static int unlock_config;
module_param(unlock_boot, int, 0644);
MODULE_PARM_DESC(unlock_boot, "Allow writing the boot/HW-config region (first 64 KiB)");
module_param(unlock_config, int, 0644);
MODULE_PARM_DESC(unlock_config, "Allow writing the factory config region (last 64 KiB)");

static int verify = 1;
module_param(verify, int, 0644);
MODULE_PARM_DESC(verify, "Read back and verify after every program/erase");


struct rtl8676_sf {
	struct mtd_info mtd;
	struct sf_chip chip;
	struct mutex lock;
	int bp_done;	/* BP bits checked/cleared before the first modification */
};

static struct rtl8676_sf *the_dev;

/* --- environment hooks used by the protocol core --- */
unsigned long sf_os_ms(void)
{
	return jiffies_to_msecs(jiffies);
}

void sf_os_sleep(unsigned int ms)
{
	if (ms)
		msleep(ms);
	else
		cond_resched();
}

void sf_os_relax(void)
{
	cpu_relax();
}

void sf_os_udelay(unsigned int us)
{
	udelay(us);
}

/* --- MTD operations --- */
static struct rtl8676_sf *mtd_to_sf(struct mtd_info *mtd)
{
	return container_of(mtd, struct rtl8676_sf, mtd);
}

static void sf_sync_locks(struct rtl8676_sf *d)
{
	d->chip.unlocked[0] = unlock_boot ? 1 : 0;
	d->chip.unlocked[1] = unlock_config ? 1 : 0;
}

/*
 * Called with d->lock held before an erase/program. A set BP latch makes the
 * chip ignore PP/SE/BE (the vendor kernel driver then "succeeds" silently; the
 * VERIWAVE loader clears BP before writing). Done lazily so that probing and
 * reading never modify the chip, not even its status register.
 */
static int sf_prepare_modify(struct rtl8676_sf *d)
{
	int r;

	if (d->bp_done)
		return 0;
	r = sf_unprotect(&d->chip);
	if (r == -EROFS)
		printk(KERN_WARNING DRV ": status BP bits stuck (WP#/SRWD), write refused\n");
	if (r)
		return r;
	if (d->chip.bp_cleared)
		printk(KERN_INFO DRV ": cleared status BP bits before the first write\n");
	d->bp_done = 1;
	return 0;
}

static int rtl8676_read(struct mtd_info *mtd, loff_t from, size_t len,
			size_t *retlen, u_char *buf)
{
	struct rtl8676_sf *d = mtd_to_sf(mtd);
	int r;

	*retlen = 0;
	r = sf_check_range(&d->chip, (u32)from, len, 0);
	if (r)
		return r;
	mutex_lock(&d->lock);
	r = sf_read(&d->chip, (u32)from, buf, len);
	mutex_unlock(&d->lock);
	if (!r)
		*retlen = len;
	return r;
}

static int rtl8676_write(struct mtd_info *mtd, loff_t to, size_t len,
			 size_t *retlen, const u_char *buf)
{
	struct rtl8676_sf *d = mtd_to_sf(mtd);
	u32 done = 0;
	int r;

	*retlen = 0;
	sf_sync_locks(d);
	r = sf_check_range(&d->chip, (u32)to, len, 1);
	if (r)
		return r;
	mutex_lock(&d->lock);
	r = sf_prepare_modify(d);
	if (!r)
		r = sf_program(&d->chip, (u32)to, buf, len, &done);
	mutex_unlock(&d->lock);
	*retlen = done;
	return r;
}

static int rtl8676_erase(struct mtd_info *mtd, struct erase_info *instr)
{
	struct rtl8676_sf *d = mtd_to_sf(mtd);
	u32 fail = (u32)instr->addr;
	int r;

	instr->fail_addr = MTD_FAIL_ADDR_UNKNOWN;
	if ((instr->addr | instr->len) & (mtd->erasesize - 1))
		return -EINVAL;
	sf_sync_locks(d);
	r = sf_check_range(&d->chip, (u32)instr->addr, instr->len, 1);
	if (r)
		return r;
	mutex_lock(&d->lock);
	r = sf_prepare_modify(d);
	if (!r)
		r = sf_erase(&d->chip, (u32)instr->addr, instr->len, &fail);
	mutex_unlock(&d->lock);
	if (r) {
		instr->fail_addr = fail;
		instr->state = MTD_ERASE_FAILED;
		mtd_erase_callback(instr);
		return r;
	}
	instr->state = MTD_ERASE_DONE;
	mtd_erase_callback(instr);
	return 0;
}

/* 2.6.30 parse_mtd_partitions() takes a non-const array of names. */
static const char *part_probes[] = { "cmdlinepart", NULL };

static struct mtd_partition default_parts[] = {
	{ .name = "boot",     .offset = 0,          .size = 0x10000,
	  .mask_flags = MTD_WRITEABLE },
	{ .name = "firmware", .offset = 0x10000,    .size = 0x1f0000 },
	{ .name = "data",     .offset = 0x200000,   .size = 0x1f0000 },
	{ .name = "config",   .offset = 0x3f0000,   .size = 0x10000,
	  .mask_flags = MTD_WRITEABLE },
};

static int __init rtl8676_sf_init(void)
{
	struct rtl8676_sf *d;
	struct mtd_partition *parts = NULL;
	int nr_parts = 0;
	int r;

	d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	mutex_init(&d->lock);
	if (!SFCSR || !SFDR) {
		printk(KERN_ERR DRV ": SPI controller registers unknown for this chip id\n");
		r = -ENODEV;
		goto err;
	}
	/* ioremap() wants physical addresses; below 512 MiB it returns KSEG1. */
	d->chip.sfcsr = (volatile u32 *)ioremap(CPHYSADDR(SFCSR), 4);
	d->chip.sfdr = (volatile u32 *)ioremap(CPHYSADDR(SFDR), 4);
	if (!d->chip.sfcsr || !d->chip.sfdr) {
		r = -ENOMEM;
		goto err;
	}
	printk(KERN_INFO DRV ": controller SFCSR %p SFDR %p\n",
		(void *)d->chip.sfcsr, (void *)d->chip.sfdr);
	d->chip.verify = verify;

	/* Probe and status read only: nothing is written to the chip here. */
	r = sf_probe(&d->chip);
	if (r == -ENODEV &&
	    (d->chip.jedec == 0 || d->chip.jedec == 0xffffff)) {
		printk(KERN_ERR DRV ": no answer from SPI flash (id %#x), not registered\n",
			d->chip.jedec);
		goto err;
	}
	if (r == -ENODEV) {
		/* Unknown geometry: reading is safe, writing is not. */
		printk(KERN_WARNING DRV ": unknown SPI flash id %#x: read-only, %u KiB assumed"
			" (add the id to rtl8676_sf_ids.c to enable writes)\n",
			d->chip.jedec, d->chip.size >> 10);
	} else if (r) {
		goto err;
	} else {
		printk(KERN_INFO DRV ": %s id %#x, %u KiB, %s erase\n", d->chip.name,
			d->chip.jedec, d->chip.size >> 10,
			d->chip.sector4k ? "4 KiB/64 KiB" : "64 KiB");
	}
	{
		u8 sr = 0;
		if (sf_read_sr(&d->chip, &sr) == 0)
			printk(KERN_INFO DRV ": status %#04x%s\n", sr,
				(sr & SF_SR_BP) ? " (BP set: cleared on first write)" : "");
	}

	/* Default protected regions: boot+HW config (first 64 KiB) and SW
	 * config (last 64 KiB), whatever partition the access comes through. */
	d->chip.lock_start[0] = 0;
	d->chip.lock_end[0] = SF_BLOCK;
	d->chip.lock_start[1] = d->chip.size - SF_BLOCK;
	d->chip.lock_end[1] = d->chip.size;
	sf_sync_locks(d);

	d->mtd.name = DRV;
	d->mtd.type = MTD_NORFLASH;
	d->mtd.flags = (r == -ENODEV) ? 0 : MTD_CAP_NORFLASH;
	d->mtd.size = d->chip.size;
	d->mtd.erasesize = d->chip.sector4k ? SF_SECTOR : SF_BLOCK;
	d->mtd.writesize = 1;
	d->mtd.owner = THIS_MODULE;
	d->mtd.erase = rtl8676_erase;
	d->mtd.read = rtl8676_read;
	d->mtd.write = rtl8676_write;

	/* mtd0 = whole chip (full dumps, writes across partitions; the boot and
	 * config ranges stay guarded by the soft locks above), then partitions. */
	r = add_mtd_device(&d->mtd);
	if (r)
		goto err;
	nr_parts = parse_mtd_partitions(&d->mtd, part_probes, &parts, 0);
	if (nr_parts <= 0) {
		parts = default_parts;
		nr_parts = ARRAY_SIZE(default_parts);
	}
	r = add_mtd_partitions(&d->mtd, parts, nr_parts);
	if (r) {
		del_mtd_device(&d->mtd);
		goto err;
	}

	the_dev = d;
	printk(KERN_INFO DRV ": whole chip + %d partitions; boot %s, config %s\n", nr_parts,
		unlock_boot ? "UNLOCKED" : "locked", unlock_config ? "UNLOCKED" : "locked");
	return 0;
err:
	if (d->chip.sfcsr)
		iounmap((void *)d->chip.sfcsr);
	if (d->chip.sfdr)
		iounmap((void *)d->chip.sfdr);
	kfree(d);
	return r;
}

static void __exit rtl8676_sf_exit(void)
{
	struct rtl8676_sf *d = the_dev;

	if (!d)
		return;
	del_mtd_partitions(&d->mtd);
	del_mtd_device(&d->mtd);
	iounmap((void *)d->chip.sfcsr);
	iounmap((void *)d->chip.sfdr);
	kfree(d);
	the_dev = NULL;
}

module_init(rtl8676_sf_init);
module_exit(rtl8676_sf_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("RTL8676 SPI flash MTD driver (F@st 2304 ER)");
