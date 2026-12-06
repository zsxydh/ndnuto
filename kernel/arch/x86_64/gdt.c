/*
 * Copyright (C) 2026 zsxydh
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "gdt.h"
#include "../../lib/string.h"

#define GDT_ENTRIES 8

static gdt_entry_t g_gdt[GDT_ENTRIES];
static gdtr_t      g_gdtr;
static tss_t       g_tss;

static void gdt_set(int idx, u32 base, u32 limit, u8 access, u8 gran) {
    gdt_entry_t *e = &g_gdt[idx];
    e->limit_low   = (u16)(limit & 0xFFFF);
    e->base_low    = (u16)(base & 0xFFFF);
    e->base_mid    = (u8)((base >> 16) & 0xFF);
    e->access      = access;
    e->granularity = (u8)((limit >> 16) & 0x0F) | (gran & 0xF0);
    e->base_high   = (u8)((base >> 24) & 0xFF);
}

/* TSS 在 x86_64 是 16 字节描述符 (两个 8 字节) */
static void tss_set(int idx, u64 base, u32 limit) {
    gdt_entry_t *lo = &g_gdt[idx];
    /* low 8 bytes: type = 0x89 (available 64-bit TSS) */
    lo->limit_low   = (u16)(limit & 0xFFFF);
    lo->base_low    = (u16)(base & 0xFFFF);
    lo->base_mid    = (u8)((base >> 16) & 0xFF);
    lo->access      = 0x89;
    lo->granularity = (u8)((limit >> 16) & 0x0F);
    lo->base_high   = (u8)((base >> 24) & 0xFF);
    /* high 8 bytes: 高 32 位 base */
    u32 *hi = (u32*)&g_gdt[idx + 1];
    hi[0] = (u32)((base >> 32) & 0xFFFFFFFF);
    hi[1] = 0; /* reserved */
}

static inline void lgdt(gdtr_t *gdtr) {
    __asm__ volatile ("lgdt (%0)" : : "r"(gdtr));
}
static inline void ltr(u16 sel) {
    __asm__ volatile ("ltr %0" : : "r"(sel));
}

void gdt_init(void) {
    /* 0x00: 空描述符 */
    gdt_set(0, 0, 0, 0, 0);

    /* 0x08: KERNEL_CODE (64-bit, P=1 DPL=0 S=1 Type=0xA, G=1 L=1) */
    gdt_set(1, 0, 0xFFFFFFFF, 0x9A, 0xA0);

    /* 0x10: KERNEL_DATA (64-bit, P=1 DPL=0 S=1 Type=0x2, G=1) */
    gdt_set(2, 0, 0xFFFFFFFF, 0x92, 0xA0);

    /* 0x18: USER_CODE (64-bit, P=1 DPL=3 S=1 Type=0xA, G=1 L=1) */
    gdt_set(3, 0, 0xFFFFFFFF, 0xFA, 0xA0);

    /* 0x20: USER_DATA (64-bit, P=1 DPL=3 S=1 Type=0x2, G=1) */
    gdt_set(4, 0, 0xFFFFFFFF, 0xF2, 0xA0);

    /* 0x28: TSS (16 字节, 占 slots 5+6) */
    kmemset(&g_tss, 0, sizeof(g_tss));
    /* rsp0: M2 设置进程内核栈前, 用临时栈 */
    static u8 temp_kstack[4096 * 8];
    g_tss.rsp0 = (u64)&temp_kstack[sizeof(temp_kstack)];
    g_tss.iomap_base = sizeof(tss_t);
    tss_set(5, (u64)&g_tss, sizeof(tss_t) - 1);

    /* slot 7: 空 */
    gdt_set(7, 0, 0, 0, 0);

    g_gdtr.limit = sizeof(g_gdt) - 1;
    g_gdtr.base  = (u64)g_gdt;
    lgdt(&g_gdtr);
    ltr(TSS_SEL);

    /* 阶段 6 修复 (2026-10-01 实测 #GP err=0x18 定位):
     * kmain 继承 bootloader 的 CS=0x18 —— RPL0 引用 DPL3 的用户代码段
     * 描述符。长模式忽略段基址/限长, 执行无恙; 但 CPL0 中断的 iretq
     * 装载 CS 时 RPL(0)≠DPL(3) -> #GP(0x18)。
     * 老构建从未在"纯 kmain 上下文"开过中断 (ps2_init 在经历过
     * syscall 的 gui_main 里跑, CS 已是 0x08), 故未暴露。
     * lgdt 不改 CS —— 用 far return 重建 CS=0x08, 顺带把 DS/ES/SS
     * 换成内核数据段 (bootloader 留下的也是 0x08 代码段)。
     * 必须在 gdt_init (IF=0, 尚无中断) 里做, 恰好是唯一安全时机。 */
    __asm__ volatile (
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "pushq $0x08\n\t"          /* far return 帧: [RIP, CS] */
        "leaq 9f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n"
        "9:\n\t"
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ss\n\t"      /* mov 到 SS 硬件自动屏蔽一条指令的中断 */
        ::: "ax", "memory");
}
