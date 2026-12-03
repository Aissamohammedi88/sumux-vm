/* ============================================================================
   SUMUX 1.0 — sumux.ld  (optional fixed-address build, [Tech #12])
   Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor

   Places every deterministic section at a fixed virtual address so the
   binary layout is identical on every conforming Linux x86-64 host.
   Build with:  ./build.sh --fixed-addr
   ========================================================================== */
ENTRY(_start)

SECTIONS
{
    . = 0x400000;

    .text : {
        *(.text.startup)
        *(.text .text.*)
    }

    .rodata : ALIGN(0x1000) {
        *(.rodata .rodata.*)
        *(.sumux_det)          /* deterministic core markers */
    }

    .data : ALIGN(0x1000) {
        *(.data .data.*)
    }

    .bss : ALIGN(0x200000) {   /* 2 MiB — huge-page-aligned BSS */
        *(.bss .bss.*)
        *(COMMON)
    }

    /DISCARD/ : { *(.comment) *(.note.*) }
}
