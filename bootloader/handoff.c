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
 * GRND Bootloader: Handoff
 *   收集信息 → ExitBootServices → 临时 4 级页表 → jmp kmain
 * 成功后此函数永不返回。
 * ============================================================ */
#include "bootloader_internal.h"

/* ---------- BootServices 函数指针类型 ---------- */
typedef u64 (__attribute__((ms_abi)) *exit_bs_fn)(u64, u64);
typedef u64 (__attribute__((ms_abi)) *get_memmap_fn)(u64*, void*, u64*, u64*, u32*);
typedef u64 (__attribute__((ms_abi)) *get_time_fn)(void*, void*);
typedef u64 (__attribute__((ms_abi)) *free_pool_fn)(void*);
typedef u64 (__attribute__((ms_abi)) *allocate_pages_fn)(u32, u32, u64, void*);

/* 全局指针 (boot_main.c 里定义的) */
extern volatile u64  gop_fb_base;
extern volatile u64  gop_fb_size;
extern volatile u32  gop_width;
extern volatile u32  gop_height;
extern volatile u32  gop_pitch;
extern volatile u32  gop_bgr_flag;

/* 页表布局 (物理地址, 全在 4GB 以内, 已身份映射) */
#define PML4_PHYS   0x070000ULL   /* PML4 page */
#define PDPT_LO_PHYS 0x071000ULL   /* identity mapping PDPT (low) */
#define PD0_PHYS    0x072000ULL   /* low PD 0 (covers 0..1GB) */
#define PD1_PHYS    0x073000ULL   /* low PD 1 (covers 1..2GB) */
#define PD2_PHYS    0x074000ULL   /* low PD 2 (2..3GB) */
#define PD3_PHYS    0x075000ULL   /* low PD 3 (3..4GB) */
#define PDPT_HI_PHYS 0x076000ULL  /* higher half PDPT */
#define PD_HI_PHYS  0x077000ULL   /* higher half PD (0xFFFFFFFF80000000 ~ +1GB) */
#define HANDOFF_PHYS 0x06F000ULL  /* handoff_t 存储地址 (4KB) */
#define TEMP_STACK  0x080000ULL   /* 临时内核栈顶 (从 0x9F000 down) */

static inline void wr_cr3(u64 v) { __asm__ volatile ("mov %0, %%cr3" : : "r"(v)); }

/* 写 PTE 帮助: present(1) + writable(2) + (page_size=0x80 for PD 2MB) */
static void pt_fill_2mb_pages(u64 *pd, u64 base_2mb_start, u32 count, u64 perm_flags) {
    for (u32 i = 0; i < count; i++) {
        /* base_2mb_start<<21?  不, 物理地址是 i*2MB, 低 21 位是属性 */
        u64 phys = base_2mb_start + (u64)i * (1ULL << 21);
        pd[i] = (phys & ~0x1FFFFFULL) | perm_flags;
    }
}

/* ---------- 构建临时 4 级页表 ---------- */
static void build_temp_pagetables(void) {
    u64 *pml4   = (u64*)PML4_PHYS;
    u64 *pdpt_lo = (u64*)PDPT_LO_PHYS;
    u64 *pdpt_hi = (u64*)PDPT_HI_PHYS;
    u64 *pd0 = (u64*)PD0_PHYS;
    u64 *pd1 = (u64*)PD1_PHYS;
    u64 *pd2 = (u64*)PD2_PHYS;
    u64 *pd3 = (u64*)PD3_PHYS;
    u64 *pd_hi = (u64*)PD_HI_PHYS;

    /* 清 0 所有页表页 */
    u8 *p = (u8*)PML4_PHYS;
    for (u64 i = 0; i < 0x11000; i++) p[i] = 0;

    u64 PRES = 1ULL, RW = 2ULL, PS = 0x80ULL;

    /* PML4 slot 0 → PDPT_LO: 身份映射低地址 (0 ~ 512GB 范围内 4GB 就够了) */
    pml4[0] = (u64)PDPT_LO_PHYS | PRES | RW;
    /* PML4 slot 511 → PDPT_HI: higher half (0xFFFF........)
     * higher half canonical:
     *   0xFFFFFFFF80000000: level4_idx = 511, pdpt_idx = 510, pd_idx = 0
     *   (bits 38:30 = 111111110 = 0x1FE = 510; 旧注释误写 511, 实测 #PF 证实)
     *   47:39 = PML4: ((0xFFFFFFFF80000000) >> 39) & 0x1FF = 0x1FF (511)
     *   38:30 = PDPT: ((0xFFFFFFFF80000000) >> 30) & 0x1FF = 0x1FE (510)
     *   29:21 = PD:   ((0xFFFFFFFF80000000) >> 21) & 0x1FF = 0x000 (0)
     */
    pml4[511] = (u64)PDPT_HI_PHYS | PRES | RW;

    /* PDPT_LO[0..3] → PD0..PD3, each PD covers 1GB of 2MB pages */
    pdpt_lo[0] = (u64)PD0_PHYS | PRES | RW;
    pdpt_lo[1] = (u64)PD1_PHYS | PRES | RW;
    pdpt_lo[2] = (u64)PD2_PHYS | PRES | RW;
    pdpt_lo[3] = (u64)PD3_PHYS | PRES | RW;

    /* PDx: fill 512 entries each with 2MB huge page, phys consecutive */
    u64 flags = PRES | RW | PS;
    pt_fill_2mb_pages(pd0, 0,       512, flags);  /*   0 .. 1GB   */
    pt_fill_2mb_pages(pd1, 1ULL<<30, 512, flags); /* 1GB .. 2GB   */
    pt_fill_2mb_pages(pd2, 2ULL<<30, 512, flags); /* 2GB .. 3GB   */
    pt_fill_2mb_pages(pd3, 3ULL<<30, 512, flags); /* 3GB .. 4GB   */

    /* PDPT_HI[510] → PD_HI (1GB higher half starting at 0xFFFFFFFF80000000) */
    pdpt_hi[510] = (u64)PD_HI_PHYS | PRES | RW;
    /* PD_HI entries 0..511 map to phys 0..0..1GB-2MB.
     * PD index 0 starts at 0xFFFFFFFF80000000 (since base=0xFFFFFFFF80000000).
     * Actually offset: want 0xFFFFFFFF80000000 → paddr 0
     *                  0xFFFFFFFF80100000 → paddr 0x100000 (our kernel)
     * We only map 2GB range so PD indices 0..1023, but PD is 512 entries = 1GB.
     */
    pt_fill_2mb_pages(pd_hi, 0, 512, flags);
}

/* ---------- 汇编 stub: 切换 CR3, 设置参数, jmp kmain ----------
 * efi_boot.asm 中 handoff_asm_enter 的参数约定:
 *   rcx = pml4_phys, rdx = kernel_stack_top, r8 = kernel_entry, r9 = handoff_virt
 */
extern void handoff_asm_enter(u64 page_table_pml4_phys,
                              u64 kernel_stack_top,
                              u64 kernel_entry_virt,
                              u64 handoff_virt);

/* ---- 内存映射/ExitBootServices ---- */
static int do_exit_boot_services(handoff_t *h) {
    u64 *bs = (u64*)boot_ptr;
    /* GetMemoryMap 在多出的函数槽之前, 用标准偏移 0x38 (旧代码误用 0x58=SetTimer) */
    get_memmap_fn gmm  = (get_memmap_fn)bs[0x38/8];   /* GetMemoryMap */
    exit_bs_fn    exbs = (exit_bs_fn)   bs[BS_OFFSET_EXIT_BOOT_SERVICES/8];

    /* 布局诊断: 打印 EBS 附近各槽的值 (函数指针应形如 0x00FFxxxx, 数据槽是小值/0) */
    dprint("[ebs] bs[0xD8]="); dprint_hex(bs[0xD8/8]);
    dprint(" bs[0xE0]=");     dprint_hex(bs[0xE0/8]);
    dprint(" bs[0xE8]=");     dprint_hex(bs[0xE8/8]);
    dprint(" bs[0xF0]=");     dprint_hex(bs[0xF0/8]);
    dprint(" bs[0x158]=");   dprint_hex(bs[0x158/8]); dnl();

    u64 buf_size = 0;
    u64 map_key = 0, desc_size = 0, cur_size;
    u32 desc_ver = 0;
    u64 s;
    /* 1. 先问需要多大 buffer */
    s = gmm(&buf_size, 0, &map_key, &desc_size, &desc_ver);
    if (buf_size == 0) return 1;
    buf_size += desc_size * 32;  /* 多留 32 个 desc 空间 */
    /* 放内存映射在 handoff 前面 (0x6F000 之前 64KB) */
    void *buf = (void*)(HANDOFF_PHYS - 0x10000ULL); /* 0x5F000 */

    /* 2. 循环取内存映射 (直到 buffer 够大) */
    for (int try = 0; try < 5; try++) {
        cur_size = buf_size;
        s = gmm(&cur_size, buf, &map_key, &desc_size, &desc_ver);
        if (s == 0) break;
        buf_size += desc_size * 32;
    }
    if (s) return 2;

    h->mem_map_addr = (u64)buf;
    h->mem_map_size = buf_size;
    h->mem_map_desc_size = desc_size;
    h->mem_map_desc_ver  = desc_ver;

    /* 3. ExitBootServices
     * 实测: 0xE8 = EBS (身份待 probe 确认), 但真调用 (MapKey 有效) 时固件在
     *      退出回调遍历阶段 #UD @0x40 (VMware 固件兼容问题, 待修).
     * M1 策略: 先用无效 MapKey(0) 探测身份 (EBS 对无效 key 应立即返回
     *          EFI_INVALID_PARAMETER=2, 不进回调阶段, 安全),
     *          然后暂时不真正退出 BS, 直接跳内核 (内核入口 cli 关可屏蔽中断). */
    {
        u64 probe = exbs(image_handle, 0);
        dprint("[ebs] probe(key=0) st="); dprint_hex(probe); dnl();
        if (probe == 0x8000000000000002ULL) {   /* EFI_INVALID_PARAMETER */
            dprintln("[ebs] 0xE8 = ExitBootServices confirmed (invalid key -> INVALID_PARAMETER)");
            dprintln("[ebs] M1: skip real EBS (firmware #UD in callback walk), jump to kernel");
            return 0;   /* 假装成功: mem_map 已填, 内核不依赖 BS (入口 cli 关中断) */
        }
        /* probe != 2: 0xE8 可能不是 EBS, 旧设备上再尝试真退出 */
        s = exbs(image_handle, map_key);
        dprint("[ebs] real call st="); dprint_hex(s); dnl();
        if (s) {
            buf_size = 0;
            s = gmm(&buf_size, 0, &map_key, &desc_size, &desc_ver);
            if (buf_size == 0) return 4;
            buf_size += desc_size * 32;
            s = 0;
            for (int try = 0; try < 5; try++) {
                cur_size = buf_size;
                s = gmm(&cur_size, buf, &map_key, &desc_size, &desc_ver);
                if (s == 0) break;
                buf_size += desc_size * 32;
            }
            if (s) return 5;
            h->mem_map_size = buf_size;
            s = exbs(image_handle, map_key);
            dprint("[ebs] retry st="); dprint_hex(s); dnl();
        }
    }
    return (int)s;
}

/* 给 Bootloader 菜单调用的主入口
 * 8.23: initramfs_size > 0 = 调用方已预载 (动画期间后台加载完成), 直接采用 */
void handoff_jump_kernel(u64 kernel_entry_virt,
                         u64 kernel_phys_start,
                         u64 kernel_phys_end,
                         u64 kernel_virt_start,
                         u64 initramfs_phys,
                         u64 initramfs_size) {
    handoff_t *h = (handoff_t*)HANDOFF_PHYS;
    /* 清零 (Bootloader 没有 kmemset, 手动写) */
    for (u32 i = 0; i < sizeof(handoff_t); i++) ((u8*)h)[i] = 0;

    h->magic = GRND_HANDOFF_MAGIC;

    /* GOP 信息 (由 boot_main.c 在 gop_fb_base 等全局变量里填好) */
    h->fb_phys         = gop_fb_base;
    h->fb_size         = gop_fb_size;
    h->fb_width        = gop_width;
    h->fb_height       = gop_height;
    h->fb_pitch        = gop_pitch;
    h->fb_pixel_format = gop_bgr_flag ? 1 : 0;

    h->kernel_phys_start = kernel_phys_start;
    h->kernel_phys_end   = kernel_phys_end;
    h->kernel_virt_start = kernel_virt_start;
    h->kernel_entry      = kernel_entry_virt;

    /* ---- initramfs: 落位在内核镜像之后的物理地址 ----
     * 8.23: initramfs_size > 0 = 动画播放期间已后台预载, 直接采用 */
    if (initramfs_size > 0) {
        h->initramfs_phys = initramfs_phys;
        h->initramfs_size = initramfs_size;
        dprintln("[handoff] initramfs ready (preloaded)");
    } else {
        h->initramfs_phys = (kernel_phys_end + 0xFFFULL) & ~0xFFFULL;
        h->initramfs_size = 0;
        {
            u64 init_size = 0;
            int irc = loader_load_initramfs(h->initramfs_phys,
                                            256ULL * 1024 * 1024, /* 上限 256MB */
                                            &init_size);
            if (irc) {
                dprint("[handoff] WARN: initramfs load failed, code=");
                dprint_dec((u64)irc); dnl();
            } else {
                h->initramfs_size = init_size;
                dprintln("[handoff] initramfs ready");
            }
        }
    }

    /* RuntimeServices 指针 (SystemTable 的第 2 个 u64, 即 gSystemTable->RuntimeServices)
     * UEFI System Table: Hdr(24 bytes) → FirmwareVendor(8) → FirmwareRevision(4) →
     *                    ConsoleInHandle(8) → ConIn(8) → ConsoleOutHandle(8) → ConOut(8) →
     *                    StandardErrorHandle(8) → StdErr(8) → RuntimeServices(8)
     *                    → BootServices(8) ...
     * Simple way: sys_ptr[8] = (u64*)sys_ptr index in qwords:
     *   offset 0x00: hdr.Signature (qword)
     *   offset 0x08: hdr.Revision (dword) + hdr.HeaderSize (dword) = qword
     *   offset 0x10: hdr.CRC32 (dword) + hdr.Reserved (dword) = qword
     *   offset 0x18: FirmwareVendor (ptr qword)
     *   offset 0x20: FirmwareRevision (dword) → next qword boundary 0x20 itself is dword,
     *   offset 0x20: (FirmwareRevision 4 bytes + ConsoleInHandle 8 bytes - no! let's compute)
     *
     * EDK2 EFI_SYSTEM_TABLE:
     * typedef struct {
     *   EFI_TABLE_HEADER Hdr;                 // 24 bytes
     *   CHAR16 *FirmwareVendor;              // 8
     *   UINT32  FirmwareRevision;            // 4 -> padding 4
     *   EFI_HANDLE ConsoleInHandle;          // 8
     *   EFI_SIMPLE_TEXT_INPUT_PROTOCOL *ConIn; // 8
     *   EFI_HANDLE ConsoleOutHandle;         // 8
     *   EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut; // 8
     *   EFI_HANDLE StandardErrorHandle;      // 8
     *   EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr; // 8
     *   EFI_RUNTIME_SERVICES *RuntimeServices;   // 8   <- OFFSET = 24+8+8+8*6 = 24+8+8+48 = 88 = 0x58
     *   EFI_BOOT_SERVICES *BootServices;     // 8
     * } EFI_SYSTEM_TABLE;
     * 所以 RuntimeServices 在 sys_ptr[0x58/8] = sys_ptr[11]
     * BootServices = sys_ptr[0x60/8] = 12
     */
    u64 *st = (u64*)sys_ptr;
    h->rs_addr = (st) ? st[11] : 0;

    h->boot_time_ns = 0;   /* TODO: GetTime */

    dprintln("[handoff] building temp page tables...");
    build_temp_pagetables();

    dprintln("[handoff] calling ExitBootServices...");
    int rc = do_exit_boot_services(h);
    /* dprint 走串口, ExitBootServices 之后依然可用 (ConOut 才失效) */
    dprint("[handoff] ExitBootServices rc=");
    dprint_dec((u64)rc); dnl();
    if (rc) {
        /* 失败了，只能死循环 */
        for (;;) __asm__ volatile ("hlt");
    }

    /* 之后 ConOut 已失效, 但串口仍可用 */

    /* RDI = handoff_t* (高半区虚拟地址, 不是物理地址!)
     * handoff 物理 0x6F000 → 高半区 0xFFFFFFFF80000000 + 0x6F000 */
    u64 handoff_virt = KERNEL_VIRT_OFFSET + HANDOFF_PHYS;
    dprint("[handoff] jump: cr3="); dprint_hex(PML4_PHYS);
    dprint(" rsp=");      dprint_hex(TEMP_STACK);
    dprint(" entry=");    dprint_hex(kernel_entry_virt);
    dprint(" handoff=");  dprint_hex(handoff_virt); dnl();
    handoff_asm_enter(PML4_PHYS, TEMP_STACK, kernel_entry_virt, handoff_virt);
    __builtin_unreachable();
}
