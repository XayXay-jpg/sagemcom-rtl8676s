/* RAMRX2: receive the pinned raw kernel.img over UART1 straight to its link
 * address, verify CRC32 of the RAM contents, synchronize caches and jump.
 * Launched by the VERIWAVE `run` command. No Flash API, no heap, no clock or
 * watchdog programming; the only MMIO touched is UART1 LSR/THR/RBR.
 * On any failure: print a result code and park forever (never the monitor CLI,
 * so leftover transfer bytes can not become loader commands).
 */
#include "kernel-image.h"
typedef unsigned int u32;
typedef unsigned char u8;

#define RECEIVER_BASE 0x80400000u
#define DEST_KSEG0 0x80010000u
#define DEST ((volatile u8 *)(DEST_KSEG0 | 0x20000000u)) /* KSEG1, uncached */
#define LSR (*(volatile u8 *)0xb8002114u)
#define DATA (*(volatile u8 *)0xb8002100u)
#define LSR_DR 0x01u
#define LSR_ERRORS 0x1eu /* overrun, parity, framing, break */
#define LSR_THRE 0x20u
#define LSR_TEMT 0x40u
#define POLLS 1000000u /* Bounded CPU polls inside a packet / per TX byte. */
#define NAK_EVERY 16u  /* Idle get_byte timeouts between repeated start NAKs. */

_Static_assert(DEST_KSEG0 + IMAGE_PADDED <= RECEIVER_BASE,
               "Kernel image would overwrite the receiver");

void rawboot_cache_sync(void);              /* rawboot-entry.S, loader CCTL copy */
void rawboot_jump(u32 entry) __attribute__((noreturn));

/* Return byte, -1 for timeout, -2 for UART framing/parity/overrun/break. */
static int get_byte(void)
{
    u32 n;
    for (n = 0; n < POLLS; ++n) {
        u8 status = LSR;
        if (status & LSR_ERRORS) return -2;
        if (status & LSR_DR) return DATA;
    }
    return -1;
}

static int put_byte(u8 byte)
{
    u32 n;
    for (n = 0; n < POLLS; ++n) {
        if (LSR & LSR_THRE) { DATA = byte; return 1; }
    }
    return 0;
}

static int text(const char *p)
{
    while (*p) if (!put_byte((u8)*p++)) return 0;
    return 1;
}

static int hex32(u32 value)
{
    int shift;
    for (shift = 28; shift >= 0; shift -= 4)
        if (!put_byte((u8)"0123456789abcdef"[(value >> shift) & 15u])) return 0;
    return 1;
}

static u32 crc_byte(u32 crc, u8 byte)
{
    unsigned i;
    crc ^= byte;
    for (i = 0; i < 8; ++i)
        crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    return crc;
}

static u32 image_crc(void)
{
    u32 i, crc = 0xffffffffu;
    for (i = 0; i < IMAGE_SIZE; ++i)
        crc = crc_byte(crc, DEST[i]);
    return crc ^ 0xffffffffu;
}

/* Status: 0 verified, 1 cancelled, 2 timeout/UART error, 3 protocol/bounds,
 * 4 premature EOT, 5 image CRC mismatch.
 */
static int receive_image(void)
{
    u8 block[128];
    u32 used = 0, packets = 0; /* packets bounds total work incl. duplicates */
    u32 idle = 0;
    u8 sequence = 1;
    if (!put_byte(0x15)) return 2;
    for (;;) {
        int type, number, inverse, check;
        unsigned i, sum = 0;
        do {
            type = get_byte(); /* host may pause */
            /* Until the first frame, repeat NAK like a standard XMODEM receiver:
             * a terminal sender (Tera Term) may start after the first NAK. */
            if (type == -1 && !packets && ++idle % NAK_EVERY == 0 && !put_byte(0x15))
                return 2;
        } while (type == -1);
        if (type < 0) return 2;
        if (type == 0x18 || type == 0x1b) return 1;
        if (type == 4) {
            if (used != IMAGE_PADDED) return 4;
            return 0; /* EOT is acknowledged only after the CRC check */
        }
        if (type != 1 || ++packets > IMAGE_PADDED / 128u + 32u) return 3;
        number = get_byte(); inverse = get_byte();
        if (number < 0 || inverse < 0) return 2;
        for (i = 0; i < 128; ++i) {
            int byte = get_byte();
            if (byte < 0) return 2;
            block[i] = (u8)byte; sum += (u8)byte;
        }
        check = get_byte();
        if (check < 0) return 2;
        if ((number ^ inverse) != 255 || (sum & 255) != (unsigned)check)
            return 3; /* No resynchronization guessing after a bad packet. */
        if (used && number == (u8)(sequence - 1)) {
            /* Last ACK lost. Duplicate accepted only if identical. */
            for (i = 0; i < 128; ++i)
                if (DEST[used - 128u + i] != block[i]) return 3;
        } else {
            if (number != sequence || used > IMAGE_PADDED - 128u) return 3;
            for (i = 0; i < 128; ++i)
                DEST[used + i] = block[i];
            used += 128; sequence++;
        }
        if (!put_byte(6)) return 2;
    }
}

int rawboot_main(void)
{
    int byte, status;
    rawboot_cache_sync(); /* No dirty D-cache lines may later cover DEST. */
    if (!text("RAMRX2 READY ") || !hex32(IMAGE_SIZE) || !text(" ") ||
        !hex32(IMAGE_CRC32) || !text("\r\n"))
        return 2;
    for (;;) {
        byte = get_byte();
        if (byte == -1) continue; /* passive wait for ARM or cancel */
        if (byte == -2) { status = 2; break; }
        if (byte == 0x18 || byte == 0x1b) { status = 1; break; }
        if (byte != 0x16) { status = 3; break; }
        status = receive_image();
        break;
    }
    if (status == 0) {
        rawboot_cache_sync(); /* write back + invalidate D, invalidate I */
        if (image_crc() != IMAGE_CRC32) status = 5;
    }
    if (status == 0) {
        u32 n;
        if (!put_byte(6) || !text("RAMRX2 BOOT\r\n")) return 2;
        for (n = 0; n < POLLS && !(LSR & LSR_TEMT); ++n)
            ;
        rawboot_jump(DEST_KSEG0);
    }
    if (!text("RAMRX2 RESULT ") || !put_byte((u8)('0' + status)) || !text("\r\n"))
        return 2;
    return status;
}
