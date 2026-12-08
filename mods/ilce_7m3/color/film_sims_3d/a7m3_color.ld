/* Sony A7 III (ILCE-7M3 FW 4.04) 4-channel color pipeline LIRO Hook linker script.
 * Safe free LIRO tail RAM: 0x64764000 (PA 0x04764000, 16 KiB).
 */
OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(zvp_color_header)

MEMORY
{
    CODE (rwx) : ORIGIN = 0x64864000, LENGTH = 0x4000
}

SECTIONS
{
    . = ORIGIN(CODE);

    .header : ALIGN(4)
    {
        KEEP(*(.header))
        KEEP(*(.header.*))
    } > CODE

    .text : ALIGN(4)
    {
        *(.text)
        *(.text.*)
        *(.rodata)
        *(.rodata.*)
    } > CODE

    .data : ALIGN(4)
    {
        *(.data)
        *(.data.*)
    } > CODE

    .bss (NOLOAD) : ALIGN(4)
    {
        *(.bss)
        *(.bss.*)
        *(COMMON)
    } > CODE

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.comment*)
        *(.note*)
    }
}
