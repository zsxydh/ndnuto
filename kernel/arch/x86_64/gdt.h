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

#ifndef KERNEL_GDT_H
#define KERNEL_GDT_H

#include "../../../include/handoff.h"

/* 段选择子 */
#define KERNEL_CODE_SEL 0x08   /* ring0, 代码 */
#define KERNEL_DATA_SEL 0x10   /* ring0, 数据 */
#define USER_CODE_SEL   0x18   /* ring3, 代码 (M2 用) */
#define USER_DATA_SEL   0x20   /* ring3, 数据 (M2 用) */
#define TSS_SEL         0x28   /* TSS */

typedef struct {
    u16 limit_low;
    u16 base_low;
    u8  base_mid;
    u8  access;
    u8  granularity;
    u8  base_high;
} __attribute__((packed)) gdt_entry_t;

typedef struct {
    u16 limit;
    u64 base;
} __attribute__((packed)) gdtr_t;

/* x86_64 TSS */
typedef struct {
    u32 reserved0;
    u64 rsp0;
    u64 rsp1;
    u64 rsp2;
    u64 reserved1;
    u64 ist[7];
    u64 reserved2;
    u16 reserved3;
    u16 iomap_base;
} __attribute__((packed)) tss_t;

void gdt_init(void);

#endif
