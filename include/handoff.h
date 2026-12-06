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

#ifndef GRND_HANDOFF_H
#define GRND_HANDOFF_H

/* 通用类型 (freestanding, 不依赖 stdint.h) */
#ifndef HANDOFF_TYPES_DEFINED
#define HANDOFF_TYPES_DEFINED
typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;
typedef signed int         s32;
typedef signed long long   s64;
#endif

#define GRND_HANDOFF_MAGIC 0x444E5247  /* 'GRND' 小端 */

#pragma pack(push, 1)
typedef struct {
    u64 magic;              /* GRND_HANDOFF_MAGIC 校验 */

    /* UEFI 内存映射 */
    u64 mem_map_addr;
    u64 mem_map_size;
    u64 mem_map_desc_size;
    u64 mem_map_desc_ver;

    /* GOP 帧缓冲信息 */
    u64 fb_phys;
    u64 fb_size;
    u32 fb_width;
    u32 fb_height;
    u32 fb_pitch;
    u32 fb_pixel_format;     /* 0=RGBResv8Bit, 1=BGRResv8Bit */

    /* 内核镜像加载信息 */
    u64 kernel_phys_start;
    u64 kernel_phys_end;
    u64 kernel_virt_start;
    u64 kernel_entry;        /* kmain 虚拟地址 */

    /* UEFI Runtime Services */
    u64 rs_addr;

    /* 启动时间戳 (ns) */
    u64 boot_time_ns;

    /* RSDP (ACPI) */
    u64 rsdp_addr;

    /* initramfs (初始根文件系统 tar 包) */
    u64 initramfs_phys;   /* 物理地址 (落位在内核镜像之后) */
    u64 initramfs_size;   /* 字节数, 0 表示无 */

    /* 保留字段 */
    u64 reserved[6];
} handoff_t;
#pragma pack(pop)

#endif /* GRND_HANDOFF_H */
