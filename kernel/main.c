/* ============================================================
 * GRND Kernel Entry (ring0)
 * Bootloader 通过 RDI 传递 handoff_t* 指针
 * ============================================================ */
#include "../include/handoff.h"
#include "lib/print.h"
#include "lib/string.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/idt.h"
#include "arch/x86_64/isr.h"
#include "mm/kheap.h"

static handoff_t *g_handoff = 0;

/* 由 Bootloader 临时页表跳转进来, 虚拟地址 0xFFFFFFFF801xxxxx
 * 进入后立即把页表切换成内核自己的 (M1 阶段可先不换, 用临时页表即可) */
void kmain(handoff_t *handoff) {
    g_handoff = handoff;

    /* 1. 初始化串口 (printk 用) */
    serial_init();
    printk("\n====================================\n");
    printk("  GRND Kernel v0.1 - M1 Stage\n");
    printk("====================================\n");
    printk("OK: entry at %p\n", (void*)kmain);
    printk("OK: handoff at %p, magic=0x%x\n", handoff, handoff ? (u32)handoff->magic : 0);

    if (!handoff || handoff->magic != GRND_HANDOFF_MAGIC) {
        printk("FATAL: invalid handoff magic. HALT.\n");
        for (;;) __asm__ volatile ("hlt");
    }

    printk("OK: GOP fb=%p size=0x%x %ux%u pitch=%u fmt=%u\n",
           (void*)handoff->fb_phys, (u32)handoff->fb_size,
           handoff->fb_width, handoff->fb_height,
           handoff->fb_pitch, handoff->fb_pixel_format);
    printk("OK: kernel phys [%p - %p] virt start=%p entry=%p\n",
           (void*)handoff->kernel_phys_start,
           (void*)handoff->kernel_phys_end,
           (void*)handoff->kernel_virt_start,
           (void*)handoff->kernel_entry);
    printk("OK: mem_map=%p size=0x%x desc_sz=%u ver=%u\n",
           (void*)handoff->mem_map_addr, (u32)handoff->mem_map_size,
           (u32)handoff->mem_map_desc_size, (u32)handoff->mem_map_desc_ver);

    /* 2. 安装 GDT + TSS */
    gdt_init();
    printk("OK: GDT + TSS loaded\n");

    /* 3. 安装 IDT + 异常处理 stub */
    idt_init();
    isr_init();
    printk("OK: IDT + ISRs loaded (0-31 exceptions wired)\n");

    /* 4. 内核堆初始化 (先用 Bootloader 给的空闲内存, M3 阶段替换成 pmm 管理) */
    kheap_init();
    printk("OK: kheap initialized\n");

    /* ---- 测试: 故意触发 #DE (除零) 看异常处理 ---- */
    /* 先注释, 让正常流程跑完
    volatile int x = 1; volatile int y = 0;
    volatile int z = x / y;
    (void)z;
    */

    /* ---- 测试: kmalloc ---- */
    void *p1 = kmalloc(128);
    void *p2 = kmalloc(1024);
    printk("OK: kmalloc(128)=%p, kmalloc(1024)=%p\n", p1, p2);
    kfree(p1);
    void *p3 = kmalloc(128);
    printk("OK: after kfree, kmalloc(128)=%p (should reuse block)\n", p3);
    kfree(p2);
    kfree(p3);

    printk("\n=== GRND Kernel M1 bootstrap OK ===\n");
    printk("  Next milestone M2: process management\n");

    /* 死循环, 等待调度器 (M2) 实现 */
    for (;;) {
        __asm__ volatile ("hlt");
    }
}
