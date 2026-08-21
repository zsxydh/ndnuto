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
