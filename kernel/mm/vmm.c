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
 * GRND Kernel - 虚拟内存管理 (VMM)  [阶段 2]
 *
 * 用户进程地址空间构造:
 *   PML4[511] = 内核 PML4[511] (共享高半区 1GB 内核映射)
 *   用户区按 vmm_map_user_page 按需映射 (P|RW|US)
 *
 * 页表帧来自 PMM; 当前 CR3 是内核页表 (身份映射 0-4GB),
 * 所以物理地址可直接解引用读写页表条目。
 * ============================================================ */
#include "vmm.h"
#include "pmm.h"
#include "../lib/string.h"
#include "../lib/print.h"

#define PTE_P   (1ULL << 0)
#define PTE_RW  (1ULL << 1)
#define PTE_US  (1ULL << 2)

static inline u64 read_cr3(void) {
    u64 v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v;
}

/* 取第 level 级表项的物理地址; 不存在则分配新表。
 * level: 0=PML4, 1=PDPT, 2=PD, 3=PT (返回项本身可写地址) */
static u64 *walk_entry(u64 *table, int idx, int alloc_missing, int user_perm) {
    u64 e = table[idx];
    if (e & PTE_P) return (u64 *)(e & ~0xFFFULL);
    if (!alloc_missing) return 0;
    u64 frame = pmm_alloc_frame();
    if (!frame) return 0;
    kmemset((void *)frame, 0, 4096);          /* 物理帧清零 (身份映射直写) */
    /* 中间页表项: 用户页可达需要 US 位传递 */
    table[idx] = frame | PTE_P | PTE_RW | (user_perm ? PTE_US : 0);
    return (u64 *)frame;
}

u64 vmm_alloc_user_pml4(void) {
    u64 frame = pmm_alloc_frame();
    if (!frame) return 0;
    kmemset((void *)frame, 0, 4096);

    u64 *kpml4 = (u64 *)read_cr3();            /* 当前 = 内核页表 */
    u64 *upml4 = (u64 *)frame;
    upml4[511] = kpml4[511];                   /* 共享内核高半区 */

    printk("[vmm] user PML4 @ phys %x (kernel hi-half shared: %x)\n",
           (u32)frame, (u32)kpml4[511]);
    return frame;
}

int vmm_map_page(u64 pml4_phys, u64 vaddr, u64 frame_phys, int user_perm) {
    if (vaddr & 0xFFFULL) return -1;          /* 须 4K 对齐 */
    u64 *pml4 = (u64 *)pml4_phys;
    u64 *pdpt = walk_entry(pml4, (int)((vaddr >> 39) & 0x1FF), 1, user_perm);
    if (!pdpt) return -1;
    u64 *pd = walk_entry(pdpt, (int)((vaddr >> 30) & 0x1FF), 1, user_perm);
    if (!pd) return -1;
    u64 *pt = walk_entry(pd, (int)((vaddr >> 21) & 0x1FF), 1, user_perm);
    if (!pt) return -1;
    pt[(vaddr >> 12) & 0x1FF] = frame_phys | PTE_P | PTE_RW |
                                (user_perm ? PTE_US : 0);
    return 0;
}
