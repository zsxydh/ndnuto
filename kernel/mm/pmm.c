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
 * GRND Kernel - 物理内存分配器 (PMM, 位图式)  [阶段 2]
 *
 * 设计:
 *   - 位图放内核 BSS: 1 bit 表示一个 4KB 物理页帧,
 *     上限 4GB 物理 = 1M 帧 = 128KB 位图。
 *   - 初始化: 全部位先置 1(已用), 再把 UEFI 内存映射里
 *     EfiConventionalMemory (type 7) 的区间清 0(可用),
 *     最后把已知占用区(内核镜像/initramfs/mem_map/帧缓冲)
 *     重新置 1, 防止分配器吐出内核正在用的页。
 *   - 分配: 从 next_hint 起线性扫描找 free 位, 置 1 返回物理地址;
 *     释放后 hint 回退, 使该页能被立即复用 (LIFO 行为)。
 *
 * 注意: BSS 页表池/kheap 都在内核镜像 PT_LOAD memsz 内,
 * kernel_phys_end 已覆盖, 无需单独标记。
 * ============================================================ */
#include "pmm.h"
#include "../lib/string.h"
#include "../lib/print.h"

#define PMM_FRAME_SIZE   4096ULL
#define PMM_MAX_PHYS     (4ULL * 1024 * 1024 * 1024)     /* 管理上限 4GB */
#define PMM_MAX_FRAMES   (PMM_MAX_PHYS / PMM_FRAME_SIZE) /* 1M 帧 */
#define PMM_BITMAP_BYTES (PMM_MAX_FRAMES / 8)            /* 128KB */

#define EFI_CONV_TYPE 7   /* EfiConventionalMemory */

static u8  pmm_bitmap[PMM_BITMAP_BYTES] __attribute__((aligned(4096)));
static u64 pmm_next_hint = 0;     /* 下次分配从该帧号起扫描 */
static u64 pmm_free_count = 0;
static int pmm_inited = 0;

/* ---- 位图操作 ---- */
static inline void bm_set(u64 frame) {
    pmm_bitmap[frame >> 3] |= (u8)(1u << (frame & 7));
}
static inline void bm_clear(u64 frame) {
    pmm_bitmap[frame >> 3] &= (u8)~(1u << (frame & 7));
}
static inline int bm_test(u64 frame) {
    return (pmm_bitmap[frame >> 3] >> (frame & 7)) & 1;
}

/* 把 [start, end) 物理范围标记为某状态 (test 为 1=置位) */
static void bm_mark_range(u64 start, u64 end, int set) {
    if (end <= start) return;
    u64 f0 = start / PMM_FRAME_SIZE;
    u64 f1 = (end + PMM_FRAME_SIZE - 1) / PMM_FRAME_SIZE;
    if (f1 > PMM_MAX_FRAMES) f1 = PMM_MAX_FRAMES;
    for (u64 f = f0; f < f1; f++) {
        if (set)  bm_set(f);
        else      bm_clear(f);
    }
}

/* ---- EFI 内存描述符 (标准 40 字节布局, desc_size 由固件给) ---- */
typedef struct {
    u32 type;
    u32 _pad;
    u64 phys_start;
    u64 virt_start;
    u64 npages;
    u64 attr;
} efi_mem_desc_t;

void pmm_init(handoff_t *h) {
    kmemset(pmm_bitmap, 0xFF, sizeof(pmm_bitmap));   /* 先全部视为已用 */
    pmm_free_count = 0;
    pmm_next_hint  = 0;

    if (!h || !h->mem_map_addr || !h->mem_map_size) {
        printk("[pmm] WARN: no UEFI memory map, allocator disabled\n");
        return;
    }

    const efi_mem_desc_t *map = (const efi_mem_desc_t *)(u64)h->mem_map_addr;
    u64 total = h->mem_map_size;
    u64 dsz   = h->mem_map_desc_size ? h->mem_map_desc_size : sizeof(efi_mem_desc_t);

    /* 1) 可用区: EfiConventionalMemory 清 0 */
    u64 conv_pages = 0;
    for (u64 off = 0; off + sizeof(efi_mem_desc_t) <= total; off += dsz) {
        const efi_mem_desc_t *d = (const efi_mem_desc_t *)((const u8*)map + off);
        if (d->type == EFI_CONV_TYPE) {
            bm_mark_range(d->phys_start, d->phys_start + d->npages * PMM_FRAME_SIZE, 0);
            conv_pages += d->npages;
        }
    }

    /* 2) 已知占用区重新置 1 (有些可能在固件视角"可用"但内核正在用) */
    if (h->kernel_phys_start || h->kernel_phys_end)
        bm_mark_range(h->kernel_phys_start, h->kernel_phys_end, 1);      /* 内核镜像+数据+BSS */
    if (h->initramfs_phys && h->initramfs_size)
        bm_mark_range(h->initramfs_phys, h->initramfs_phys + h->initramfs_size, 1);
    bm_mark_range(h->mem_map_addr, h->mem_map_addr + h->mem_map_size, 1);/* UEFI mem map 副本 */
    if (h->fb_phys && h->fb_size)
        bm_mark_range(h->fb_phys, h->fb_phys + h->fb_size, 1);           /* GOP 帧缓冲 */

    /* 3) 统计空闲
     * 8.18 真坑: OVMF 把物理页 0 标为 EfiConventionalMemory(可用), alloc 第一帧
     * 返回 0x0, 调用方 (vmm_alloc_user_pml4 等) 把 0 当失败 -> 静默失败,
     * QEMU 上桌面进程永远起不来 (VMware 固件页0是保留, 从未触发)。
     * 修复: 物理页 0 永不分配 (返回0被当失败 + 页0本就是 IVT 区不该给) */
    bm_set(0);
    for (u64 f = 0; f < PMM_MAX_FRAMES; f++)
        if (!bm_test(f)) pmm_free_count++;

    pmm_inited = 1;
    printk("[pmm] UEFI memmap: %u entries, conventional=%u pages (%u MB)\n",
           (u32)(total / dsz), (u32)conv_pages, (u32)(conv_pages / 256));
    printk("[pmm] bitmap ready: %u free frames (%u MB) available\n",
           (u32)pmm_free_count, (u32)(pmm_free_count / 256));
}

u64 pmm_alloc_frame(void) {
    if (!pmm_inited) return 0;
    for (u64 i = 0; i < PMM_MAX_FRAMES; i++) {
        u64 f = pmm_next_hint + i;
        if (f >= PMM_MAX_FRAMES) f -= PMM_MAX_FRAMES;    /* 回绕继续扫 */
        if (!bm_test(f)) {
            bm_set(f);
            pmm_next_hint = f + 1;                       /* 下次从后面找 */
            pmm_free_count--;
            return f * PMM_FRAME_SIZE;
        }
    }
    return 0;   /* OOM */
}

void pmm_free_frame(u64 pa) {
    if (!pmm_inited) return;
    u64 f = pa / PMM_FRAME_SIZE;
    if (f >= PMM_MAX_FRAMES || !bm_test(f)) return;      /* 不是已分配页, 忽略 */
    bm_clear(f);
    if (f < pmm_next_hint) pmm_next_hint = f;            /* 回退 hint, 立即可复用 */
    pmm_free_count++;
}

u64 pmm_count_free(void) {
    return pmm_free_count;
}
