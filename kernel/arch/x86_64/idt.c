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

#include "idt.h"
#include "../../lib/string.h"

static idt_entry_t g_idt[IDT_ENTRIES];
static idtr_t      g_idtr;

void idt_set(int idx, void (*handler)(void), u8 type_attr, u8 ist) {
    u64 addr = (u64)handler;
    idt_entry_t *e = &g_idt[idx];
    e->offset_low  = (u16)(addr & 0xFFFF);
    e->selector    = 0x08; /* KERNEL_CODE_SEL */
    e->ist         = (u8)(ist & 0x7);
    e->type_attr   = type_attr;
    e->offset_mid  = (u16)((addr >> 16) & 0xFFFF);
    e->offset_high = (u32)((addr >> 32) & 0xFFFFFFFF);
    e->reserved    = 0;
}

static inline void lidt(idtr_t *idtr) {
    __asm__ volatile ("lidt (%0)" : : "r"(idtr));
}

void idt_init(void) {
    kmemset(g_idt, 0, sizeof(g_idt));
    g_idtr.limit = sizeof(g_idt) - 1;
    g_idtr.base  = (u64)g_idt;
    lidt(&g_idtr);
}
