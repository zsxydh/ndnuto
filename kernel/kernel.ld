/*
 * GRND Kernel ELF 64-bit Linker Script
 * 内核虚拟加载地址: 0xFFFFFFFF80100000 (高半区, 1MB 偏移)
 * 对应物理地址:     0x0000000000100000 (1MB)
 */
ENTRY(kmain)

KERNEL_VIRT_BASE = 0xFFFFFFFF80000000;

SECTIONS {
    . = 0xFFFFFFFF80100000;

    /* 代码段 */
    .text ALIGN(4K) : {
        *(.text)
        *(.text.*)
    }

    /* 只读数据 */
    .rodata ALIGN(4K) : {
        *(.rodata)
        *(.rodata.*)
    }

    /* 数据段 */
    .data ALIGN(4K) : {
        *(.data)
        *(.data.*)
    }

    /* BSS */
    .bss ALIGN(4K) : {
        __bss_start = .;
        *(COMMON)
        *(.bss)
        *(.bss.*)
        __bss_end = .;
    }

    /* 内核符号 */
    _kernel_start_virt = ADDR(.text);
    _kernel_end_virt   = .;
    _kernel_size       = _kernel_end_virt - _kernel_start_virt;
}
