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

#include "isr.h"
#include "idt.h"
#include "../../drivers/ps2.h"
#include "../../proc/proc.h"
#include "../../lib/print.h"

/* ---------------- PIC (8259) ---------------- */
#define PIC1_CMD 0x20
#define PIC2_CMD 0xA0
#define PIC_EOI  0x20
#define IRQ_BASE 32

static inline void outb_pic(u16 p, u8 v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(p));
}

/* 发 EOI; 从片 IRQ (8-15) 需两片都发 */
static void pic_send_eoi(int irq) {
    if (irq >= 8) outb_pic(PIC2_CMD, PIC_EOI);
    outb_pic(PIC1_CMD, PIC_EOI);
}

static const char *g_exc_names[32] = {
    "#DE Divide Error",           "#DB Debug Exception",
    "NMI Interrupt",              "#BP Breakpoint",
    "#OF Overflow",               "#BR Bound Range Exceeded",
    "#UD Invalid Opcode",         "#NM Device Not Available",
    "#DF Double Fault",           "Coprocessor Segment Overrun",
    "#TS Invalid TSS",            "#NP Segment Not Present",
    "#SS Stack-Segment Fault",    "#GP General Protection",
    "#PF Page Fault",             "Reserved",
    "#MF x87 FPU Error",          "#AC Alignment Check",
    "#MC Machine Check",          "#XF SIMD Exception",
    "#VE Virtualization Exc.",    "#CP Control Protection",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "#HV Hypervisor Injection", "#VC VMM Comm. Exc."
};

/* 带错误码的异常号 (CPU 自动 push err_code) */
static int has_err_code(u32 v) {
    return (v == 8) || (v == 10) || (v == 11) || (v == 12) ||
           (v == 13) || (v == 14) || (v == 17) || (v == 21) ||
           (v == 29) || (v == 30);
}

void isr_handler(isr_frame_t *frame) {
    u32 v = (u32)frame->int_no;
    if (v < 32) {
        printk("\n!!! EXCEPTION %u: %s (err=0x%x)\n",
               v, g_exc_names[v], (u32)frame->err_code);
        printk("    RIP=%p RSP=%p RFLAGS=0x%x\n",
               (void*)frame->rip, (void*)frame->rsp, (u32)frame->rflags);
        printk("    RAX=%p RBX=%p RCX=%p RDX=%p\n",
               (void*)frame->rax, (void*)frame->rbx,
               (void*)frame->rcx, (void*)frame->rdx);
        printk("    RSI=%p RDI=%p RBP=%p\n",
               (void*)frame->rsi, (void*)frame->rdi, (void*)frame->rbp);
        if (v == 14) {
            /* #PF: CR2 = 出错的虚拟地址 */
            u64 cr2;
            __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
            printk("    CR2=%p (faulting vaddr)\n", (void*)cr2);
        }
        if (v == 13) {
            /* 阶段 6 排障: #GP 时转储中断返回帧 + 段寄存器 + STAR/EFER 现场 */
            {
                u32 elo, ehi, tlo, thi;
                __asm__ volatile ("rdmsr" : "=a"(elo), "=d"(ehi) : "c"(0xC0000080));
                __asm__ volatile ("rdmsr" : "=a"(tlo), "=d"(thi) : "c"(0xC0000081));
                printk("    [diag] EFER=%x%08x STAR=%x%08x (期望 STAR=001B000800000000)\n",
                       ehi, elo, thi, tlo);
            }
            if (frame->rsp >= 0xFFFF800000000000ULL) {
                u64 *fr = (u64 *)frame->rsp;
                u16 cs, ss, ds, tr;
                __asm__ volatile ("mov %%cs, %0" : "=r"(cs));
                __asm__ volatile ("mov %%ss, %0" : "=r"(ss));
                __asm__ volatile ("mov %%ds, %0" : "=r"(ds));
                __asm__ volatile ("str %0" : "=r"(tr));
                printk("    [diag] cur CS=%x SS=%x DS=%x TR=%x\n", cs, ss, ds, tr);
                printk("    [diag] iret帧: RIP=%p CS=%p FL=%p | +%p +%p\n",
                       (void*)fr[0], (void*)fr[1], (void*)fr[2],
                       (void*)fr[3], (void*)fr[4]);
                printk("    [diag] 帧下方: %p %p %p\n",
                       (void*)fr[-1], (void*)fr[-2], (void*)fr[-3]);
            }
        }
    } else if (v < 48) {
        /* ---- IRQ (阶段 3: 输入子系统) ---- */
        int irq = (int)v - IRQ_BASE;
        if (irq == 0) {
            pit_irq0_tick();             /* PIT 定时: 抢占调度标志 */
        } else if (irq == 1) {
            ps2_irq_keyboard();         /* 键盘字节 -> 事件队列 */
            proc_wake_hint();           /* 阶段 8.10: 输入到达立即标记抢占 (键盘响应) */
        } else if (irq == 12) {
            ps2_irq_mouse();            /* 鼠标包字节 -> 坐标更新 */
            proc_wake_hint();
        } /* 其余 IRQ 未用, 忽略 */
        pic_send_eoi(irq);
        return;                         /* iretq 回现场 */
    } else {
        printk("\n!!! IRQ %u (spurious?)\n", v);
    }
    (void)has_err_code;

    /* M1: 简单死循环。M2 起可 kill 进程或恢复。 */
    for (;;) __asm__ volatile ("hlt");
}

/* 安装 stub 到 IDT */
void isr_init(void) {
    typedef void (*stub_fn)(void);
    stub_fn stubs[32] = {
        isr0,  isr1,  isr2,  isr3,  isr4,  isr5,  isr6,  isr7,
        isr8,  isr9,  isr10, isr11, isr12, isr13, isr14, isr15,
        isr16, isr17, isr18, isr19, isr20, isr21, isr22, isr23,
        isr24, isr25, isr26, isr27, isr28, isr29, isr30, isr31
    };
    for (int i = 0; i < 32; i++) {
        /* type_attr: P=1, DPL=3 (用户态异常可进, 否则 ring3 出错直接
         * triple fault 无声重启), 0xE = interrupt gate, long mode 同样编码 */
        idt_set(i, stubs[i], 0xEE, 0);
    }
    /* IRQ 0-15 (向量 32-47): 硬件中断不检查 DPL */
    {
        typedef void (*stub_fn)(void);
        stub_fn irq_stubs[16] = {
            isr32, isr33, isr34, isr35, isr36, isr37, isr38, isr39,
            isr40, isr41, isr42, isr43, isr44, isr45, isr46, isr47
        };
        for (int i = 0; i < 16; i++)
            idt_set(32 + i, irq_stubs[i], 0x8E, 0);
    }
    /* idt_init 已加载 base+limit; 这里无需再次 lidt, 处理器每次查 IDT 都读内存 */
}
