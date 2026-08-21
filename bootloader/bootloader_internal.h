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

/* ---- BootServices 函数偏移 (权威值, 来自 project_memory) ---- */
#define BS_OFFSET_FREE_POOL          0x030
#define BS_OFFSET_HANDLE_PROTOCOL    0x098
#define BS_OFFSET_LOCATE_HANDLE      0x0B0
#define BS_OFFSET_CONNECT_CONTROLLER 0x108
#define BS_OFFSET_OPEN_PROTOCOL      0x118
#define BS_OFFSET_PROTOCOLS_PER_HANDLE 0x130
#define BS_OFFSET_LOCATE_HANDLE_BUF  0x138
#define BS_OFFSET_LOCATE_PROTOCOL    0x140
#define BS_OFFSET_EXIT_BOOT_SERVICES 0x158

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

/* handoff.c */
/* 收集信息 -> ExitBootServices -> 临时页表 -> jmp 内核
 * 此函数永不返回 (成功时) */
void handoff_jump_kernel(u64 kernel_entry_virt,
                         u64 kernel_phys_start,
                         u64 kernel_phys_end,
                         u64 kernel_virt_start);

#endif
