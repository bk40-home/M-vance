/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Felucca memory map.
 * Code + constants execute in place from XIP (app.bin offset 0 = 0x02000120).
 * 0x01C00000..0x01C06000 holds .ram_text (code that must run while the flash
 * is busy: the flash driver), then .dsp_text (CPU1's loop); 0x01C06000..0x01C08000 stays for RAM-run debug.
 * RAM  : .data/.bss (96 KiB)
 * POOL : big zero-initialised buffers (FX lines, canvases), section .pool
 * STACKS with 256-byte guard bands; NOINIT survives resets and UBOOT entry. Their sizes (Kris 28 Nov, measured with
 * MV_STACKS=1, the most used: CPU0 user 1.4 KiB, supervisor 1.7, CPU1 user 0.7, supervisor 0): CPU0 5.75 + 3.75 KiB
 * (were 23.75 + 7.75; the 22 KiB went to POOL), CPU1 2 + 1 KiB (were 6 + 6; 9 KiB back to RAM). Re-measure after a
 * change that deepens a call chain (a new screen, a bigger local array) with  .\flash.ps1 -Defs "-DMV_STACKS=1"
 * 0x01C7FD50.. is reserved: boot_info, boot-state mailbox, vector table. */
MEMORY
{
    XIP    (rx)  : ORIGIN = 0x02000120, LENGTH = 0x8DFBC
    RAMTEXT (rwx): ORIGIN = 0x01C00000, LENGTH = 0x6000
    RAM    (rwx) : ORIGIN = 0x01C08000, LENGTH = 96K
    POOL   (rw)  : ORIGIN = 0x01C20000, LENGTH = 0x59800   /* up to CPU0's stacks (_guard0); was 0x54000 */
    NOINIT (rw)  : ORIGIN = 0x01C7C000, LENGTH = 0x3D50
}
SECTIONS
{
    .text : { KEEP(*(.text.crt0)) *(.text*) *(.rodata*) . = ALIGN(4); _etext = .; } > XIP
    .ram_text : { _rt_start = .; KEEP(*(.ram_text*)) . = ALIGN(4); _rt_end = .; } > RAMTEXT AT > XIP
    _rt_load = LOADADDR(.ram_text);
    /* CPU1's polling loop (src/audio_worker.h, hal/fm1_multicore.h): it must run from RAM, as the flash may be off
     * between jobs. Right after .ram_text: the PC guard's RAM window covers both (_guard_ram_end) */
    .dsp_text : { _dsp_start = .; *(.dsp_text*) . = ALIGN(4); _dsp_end = .; } > RAMTEXT AT > XIP
    _dsp_load = LOADADDR(.dsp_text);
    _guard_ram_end = _dsp_end;
    .data : { . = ALIGN(4); _data_start = .; *(.data*) *(.sdata*) . = ALIGN(4); _data_end = .; } > RAM AT > XIP
    _data_load = LOADADDR(.data);
    /* fk_touch's buffers (fm1-kit fk_touch_fpu.o, 2.8 KB, Kris 22 Nov) are not here but in .pool: the 96 KiB is full */
    .bss (NOLOAD) : { _bss_start = .; *(EXCLUDE_FILE(*fk_touch_fpu.o) .bss*) *(EXCLUDE_FILE(*fk_touch_fpu.o) .sbss*)
                      *(EXCLUDE_FILE(*fk_touch_fpu.o) COMMON) . = ALIGN(4); _bss_end = .; } > RAM
    /* CPU1's stacks: 2 KiB user (its loop and the voices' job: 0.7 KiB measured), 1 KiB supervisor (0 measured: kept for
     * a fault). fm1_multicore.h guards the lowest 256 bytes, and its cpu1_stacks[] is this size */
    .cpu1_stacks (NOLOAD) : { . = ALIGN(32); _cpu1_stacks_lo = .; KEEP(*(.cpu1_stacks)) _cpu1_stacks_hi = .; } > RAM
    _cpu1_ustack_top = _cpu1_stacks_lo + 2048;
    _cpu1_sstack_top = _cpu1_stacks_lo + 3072;
    .pool (NOLOAD) : { _pool_start = .; *(.pool*) *fk_touch_fpu.o(.bss* .sbss* COMMON) . = ALIGN(4); _pool_end = .; } > POOL
    .noinit (NOLOAD) : { *(.noinit*) } > NOINIT
    _guard0 = 0x01C79800; _ustack_lo = 0x01C79900; _ustack_top = 0x01C7B000;   /* user 5888 B (1.4 KiB used) */
    _guard1 = 0x01C7B000; _sstack_lo = 0x01C7B100; _sstack_top = 0x01C7C000;   /* supervisor 3840 B (1.7 KiB used) */
    /* (POOL ends at _guard0: a pool too big fails the link as "region POOL overflowed"; tools/build.py checks
     * that CPU1's stacks are the 3 KiB the tops above assume) */
    /DISCARD/ : { *(.comment) *(.note*) }
}
