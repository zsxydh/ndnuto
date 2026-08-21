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
