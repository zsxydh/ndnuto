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

#ifndef KERNEL_IDT_H
#define KERNEL_IDT_H

#include "../../../include/handoff.h"

#define IDT_ENTRIES 256

typedef struct {
    u16 offset_low;    /* [0:15] */
    u16 selector;      /* 段选择子 */
    u8  ist;           /* IST (bits 0-2), 其他 0 */
    u8  type_attr;     /* P=1 DPL=0 Type=0xE */
    u16 offset_mid;    /* [16:31] */
    u32 offset_high;   /* [32:63] */
    u32 reserved;
} __attribute__((packed)) idt_entry_t;

typedef struct {
    u16 limit;
    u64 base;
} __attribute__((packed)) idtr_t;

void idt_init(void);
void idt_set(int idx, void (*handler)(void), u8 type_attr, u8 ist);

#endif
