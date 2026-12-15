/* DOOM image for the CK865BLE scale.
 *
 * Modelled on upstream/platform/link/app.ld.  The RAM map is kept exactly as
 * the port expects -- 32 KB with a 2 KB stack at the bottom, the fixed core
 * above it and the frame region from FRAME_BASE -- because every plan size
 * in the engine is tuned against it.  The scale has 56 KB, so the headroom
 * above 0x20008000 stays unused rather than quietly changing those budgets.
 *
 * Flash is the erased space after the stock application, which leaves far
 * more room than the DMC-100's 101 KB app slot: this build links every
 * overlay in resident and needs no loader.
 */
ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x0045B000, LENGTH = 512K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 0x8000
}

STACK_SIZE = 0x600;
CORE_SIZE  = DEFINED(CORE_SIZE_OVERRIDE) ? CORE_SIZE_OVERRIDE : 7264 - STACK_SIZE;
FRAME_BASE = ORIGIN(RAM) + STACK_SIZE + CORE_SIZE;
RAM_END    = ORIGIN(RAM) + LENGTH(RAM);
FRAME_MIN  = 8368;
FRAME_MAX  = 15208;

SECTIONS
{
    .stack (NOLOAD) :
    {
        __stack_bottom = .;
        . += STACK_SIZE;
        __stack_top = .;
    } > RAM

    .text :
    {
        KEEP(*(.vectors))
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    .data :
    {
        __data_start = .;
        *(.data .data.*)
        . = ALIGN(4);
        __data_end = .;
    } > RAM AT > FLASH
    __data_load = LOADADDR(.data);

    .bss (NOLOAD) :
    {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM
    __core_end = .;

    .dynram FRAME_BASE (NOLOAD) :
    {
        __frame_start = .;
        *(.dynram .dynram.*)
        . = ALIGN(4);
        __dyn_free = .;
    } > RAM
    __ram_end = RAM_END;

    __frame_min = FRAME_MIN;
    __frame_max = FRAME_MAX;

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.ARM.attributes) }
}

ASSERT(__core_end <= FRAME_BASE, "fixed core (.data + .bss) is over its budget")
ASSERT(__dyn_free <= RAM_END, "static .dynram data does not fit in SRAM")
