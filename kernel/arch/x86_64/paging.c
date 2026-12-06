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

/* ============================================================
 * GRND Kernel - 自建页表 (long mode / 保护模式里程碑)
 *
 * 说明: UEFI 启动后 CPU 已经处于 x86-64 long mode,
 * 但之前一直借用 Bootloader 在物理 0x070000~0x077000 搭的
 * 临时 4 级页表。本文件让内核搭建"自己的"页表并切换 CR3,
 * 从此不再依赖 Bootloader 遗留在低内存里的页表, 实现真正自立。
 *
 * 映射策略 (与 Bootloader 等价但属于内核自己的内存):
 *   - 身份映射 0 ~ 4GB       (覆盖 initramfs / 低内存 / <4GB 的 MMIO)
 *   - 高半区内核区 0xFFFF...80000000 +1GB -> phys 0..1GB
 *   - 帧缓冲物理范围 全量 1:1 映射 (无论是否在 4GB 内都可写)
 * ============================================================ */
#include "paging.h"
#include "../../lib/string.h"
#include "../../lib/print.h"

#define PTE_P  (1ULL << 0)   /* Present */
#define PTE_RW (1ULL << 1)   /* Read/Write */
#define PTE_PS (1ULL << 7)   /* Page Size (2MB) */

/* 页表页池: 放在 BSS, 4KB 对齐。编译后位于高半区虚拟地址,
 * 其物理地址 = 虚拟地址 - 0xFFFFFFFF80000000。 */
#define PG_POOL_PAGES 128
static u64 g_pg_pool[PG_POOL_PAGES][512] __attribute__((aligned(4096)));
static int g_pg_used = 0;

static u64 *pg_alloc(void) {
    if (g_pg_used >= PG_POOL_PAGES) return 0;
    u64 *p = g_pg_pool[g_pg_used++];
    kmemset(p, 0, 4096);
    return p;
}

/* 高半区虚拟地址 -> 物理地址 (低半区原样返回) */
static u64 virt_to_phys(const void *v) {
    u64 x = (u64)v;
    if (x >= 0xFFFFFFFF80000000ULL) return x - 0xFFFFFFFF80000000ULL;
    return x;
}

/* 在 pml4 之下, 为 phys 建立 2MB 大小的一页 (1:1 身份映射)。
 * 低物理地址因身份映射存在, 故把 phys 当指针解引用是安全的。 */
static void map_identity_2mb(u64 *pml4, u64 phys) {
    int pi  = (int)((phys >> 39) & 0x1FFULL);
    int pti = (int)((phys >> 30) & 0x1FFULL);
    int di  = (int)((phys >> 21) & 0x1FFULL);

    u64 *pdpt;
    if (!(pml4[pi] & PTE_P)) {
        pdpt = pg_alloc();
        if (!pdpt) return;
        pml4[pi] = virt_to_phys(pdpt) | PTE_P | PTE_RW;
    } else {
        pdpt = (u64 *)(u64)(pml4[pi] & ~0xFFFULL);
    }

    u64 *pd;
    if (!(pdpt[pti] & PTE_P)) {
        pd = pg_alloc();
        if (!pd) return;
        pdpt[pti] = virt_to_phys(pd) | PTE_P | PTE_RW;
    } else {
        pd = (u64 *)(u64)(pdpt[pti] & ~0xFFFULL);
    }

    pd[di] = (phys & ~0x1FFFFFULL) | PTE_P | PTE_RW | PTE_PS;
}

static inline void wr_cr3(u64 v) {
    __asm__ volatile ("mov %0, %%cr3" : : "r"(v) : "memory");
}

void paging_init(handoff_t *h) {
    printk("[paging] building kernel-owned 4-level page tables...\n");

    u64 *pml4 = pg_alloc();
    if (!pml4) {
        printk("[paging] WARN: pg pool exhausted, keep Bootloader temp PT\n");
        return;
    }

    /* 1) 身份映射 0 ~ 4GB (2MB 页, 共 2048 项) */
    for (u64 p = 0; p < 4ULL * 1024 * 1024 * 1024; p += 2ULL * 1024 * 1024) {
        map_identity_2mb(pml4, p);
    }

    /* 2) 高半区内核区: PML4[511] -> PDPT_HI[510] -> PD_HI(1GB) -> phys 0..1GB
     *    注意: 0xFFFFFFFF80000000 的 PDPT 索引是 510 (bits 38:30 = 0x1FE),
     *    不是 511 —— 与 bootloader handoff.c 同一处手算错误, 已实测 #PF 证实 */
    u64 *pdpt_hi = pg_alloc();
    u64 *pd_hi   = pg_alloc();
    if (pdpt_hi && pd_hi) {
        pml4[511]      = virt_to_phys(pdpt_hi) | PTE_P | PTE_RW;
        pdpt_hi[510]   = virt_to_phys(pd_hi)   | PTE_P | PTE_RW;
        for (int i = 0; i < 512; i++) {
            u64 phys = (u64)i * (2ULL * 1024 * 1024);
            pd_hi[i] = (phys & ~0x1FFFFFULL) | PTE_P | PTE_RW | PTE_PS;
        }
    }

    /* 3) 帧缓冲全范围 1:1 映射 (保证可写, 无论是否在 4GB 内) */
    if (h && h->fb_size) {
        u64 start = h->fb_phys & ~0x1FFFFFULL;
        u64 end   = h->fb_phys + h->fb_size;
        for (u64 p = start; p < end; p += 2ULL * 1024 * 1024) {
            map_identity_2mb(pml4, p);
        }
    }

    /* 4) 切换到内核自己的页表 */
    wr_cr3(virt_to_phys(pml4));
    printk("[paging] CR3 switched to kernel-owned PML4 @ %p (self-sufficient)\n",
           (void *)virt_to_phys(pml4));
}
