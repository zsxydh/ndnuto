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

#ifndef GRND_BOOTLOADER_INTERNAL_H
#define GRND_BOOTLOADER_INTERNAL_H

#include "../include/handoff.h"

/* 由 efi_boot.asm 提供的全局 UEFI 指针 */
extern volatile u64 conout_ptr;
extern volatile u64 conin_ptr;
extern volatile u64 boot_ptr;
extern volatile u64 sys_ptr;
extern volatile u64 image_handle;

/* boot_main.c 对外 */
void dprint(const char *s);
void dprintln(const char *s);
void dnl(void);
void dprint_hex(u64 v);
void dprint_dec(u64 v);

/* ---- BootServices 函数偏移 (实测值, VMware BootServices 表在 HandleProtocol
 *      附近比 UEFI 标准多一个槽, 之后函数整体 +8; 表头 HeaderSize=0x178 可证) ---- */
#define BS_OFFSET_FREE_POOL          0x030
#define BS_OFFSET_HANDLE_PROTOCOL    0x098
#define BS_OFFSET_LOCATE_HANDLE      0x0B0
#define BS_OFFSET_CONNECT_CONTROLLER 0x108
#define BS_OFFSET_OPEN_PROTOCOL      0x118
#define BS_OFFSET_PROTOCOLS_PER_HANDLE 0x130
#define BS_OFFSET_LOCATE_HANDLE_BUF  0x138
#define BS_OFFSET_LOCATE_PROTOCOL    0x140
/* ExitBootServices: 实测表锚点(HandleProtocol@0x98, LocateProtocol@0x140, ConnectController@0x108)
 * 反推插入槽在表中部, EBS=标准0xE0+8=0xE8; 0xE0 处是 UnloadImage(返回 EFI_UNSUPPORTED=3) */
#define BS_OFFSET_EXIT_BOOT_SERVICES 0x0E8
/* GetMemoryMap 在插入槽之前, 保持标准偏移 0x38 */

/* SimpleFileSystemProtocol GUID (EDK2)
 * 964E5B22-6459-11d2-8E39-00A0C969723B
 * little-endian bytes:
 *   Data1: 0x964E5B22 -> 22 5B 4E 96
 *   Data2: 0x6459     -> 59 64
 *   Data3: 0x11d2     -> D2 11
 *   Data4: { 0x8E,0x39, 0x00,0xA0,0xC9,0x69,0x72,0x3B }
 */
#define EFI_SIMPLE_FS_GUID_BYTES \
    0x22,0x5B,0x4E,0x96, 0x59,0x64, 0xD2,0x11, \
    0x8E,0x39, 0x00,0xA0,0xC9,0x69,0x72,0x3B

/* DevicePathToTextProtocol GUID (可选, 调试用) */
/* 加载的文件目标物理地址 */
#define KERNEL_LOAD_PHYS_BASE 0x00100000ULL   /* 1MB */
#define KERNEL_VIRT_OFFSET     0xFFFFFFFF80000000ULL

/* loader.c */
/* 尝试从启动设备读 /EFI/BOOT/kernel.elf 或 /boot/kernel.elf
 * 返回值: 0 = OK, 其他 = 错误码
 * *out_entry_virt = 内核 kmain 虚拟地址
 * *out_phys_start / end = 内核占用的物理范围
 */
int loader_load_kernel(u64 *out_entry_virt,
                       u64 *out_phys_start,
                       u64 *out_phys_end,
                       u64 *out_virt_start);

/* 从启动设备读 /boot/initramfs.tar 到落位物理地址 load_phys
 * 返回值: 0 = OK, 1 = 找不到 FS, 2 = 找不到文件, 3 = 超出 max_size
 * *out_size = 实际字节数 */
int loader_load_initramfs(u64 load_phys, u64 max_size, u64 *out_size);

/* 8.22: 枚举所有启动卷, 读任意文件到 0x4000000 临时缓冲 (原地只读; 10-16 起在 64MB)
 * 返回 0 = OK, 1 = 无 FS, 2 = 所有卷找不到; *out_buf 指向临时缓冲 */
int loader_read_file_inplace(const char *path, u8 **out_buf, u64 *out_size);

/* handoff.c */
/* 收集信息 -> ExitBootServices -> 临时页表 -> jmp 内核
 * 此函数永不返回 (成功时)
 * 8.23: initramfs_size > 0 表示调用方已预载 initramfs (动画播放期间的后台加载),
 *       handoff 直接写入 handoff_t 不再重复读盘; 传 0 走原"handoff 内加载"路径 */
void handoff_jump_kernel(u64 kernel_entry_virt,
                         u64 kernel_phys_start,
                         u64 kernel_phys_end,
                         u64 kernel_virt_start,
                         u64 initramfs_phys,
                         u64 initramfs_size);

#endif
