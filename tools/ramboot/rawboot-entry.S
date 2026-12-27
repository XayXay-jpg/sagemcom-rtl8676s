/* Called by the loader `run` command at 0x80400000 with interrupts disabled.
 * Never returns to its command interpreter: residual binary UART input must
 * not become monitor commands after a failure.
 */
.set noreorder
.set noat
.section .text.entry,"ax",@progbits
.globl _start
.ent _start
_start:
    lui $sp,0x8041
    addiu $sp,$sp,-32
    jal rawboot_main
    nop
    lui $t0,0x8040
    ori $t0,$t0,0x1000
    sw $v0,0($t0)          /* failure status, for inspection with `d` only */
.globl rawboot_park
rawboot_park:
    b rawboot_park
    nop
.end _start

/* Byte-for-byte copy of VERIWAVE stage2 80f02440..80f0245c, which `run`
 * executes on this CPU right before its own jump: a 0->1 edge of CCTL
 * (CP0 $20) bits 0x200 (D-cache write-back+invalidate) and 0x2 (I-cache
 * invalidate).
 */
.globl rawboot_cache_sync
.ent rawboot_cache_sync
rawboot_cache_sync:
    mfc0 $t0,$20,0
    ori $t0,$t0,0x202
    xori $t1,$t0,0x202
    mtc0 $t1,$20,0
    mtc0 $t0,$20,0
    nop
    jr $ra
    nop
.end rawboot_cache_sync

/* Jump to the kernel load base (its trampoline goes to kernel_entry).
 * fw_arg0..3 are zeroed; the kernel uses its built-in CONFIG_CMDLINE.
 */
.globl rawboot_jump
.ent rawboot_jump
rawboot_jump:
    move $t9,$a0
    move $a0,$zero
    move $a1,$zero
    move $a2,$zero
    jr $t9
    move $a3,$zero
.end rawboot_jump
