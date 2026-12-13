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
#include "../../fb/fb.h"
#include "../../fb/font.h"

/* ---------------- PIC (8259) ---------------- */
#define PIC1_CMD 0x20
#define PIC2_CMD 0xA0
#define PIC_EOI  0x20
#define IRQ_BASE 32

/* 12-13: 死机画面 (用户点名) —— 异常时把错误画到屏幕, 不用开串口看。
 * BSOD 式: 蓝底白字 + 顶部红条 + 异常号/RIP/CR2。串口打印在画屏之前,
 * 屏画不动时(异常嵌套)至少串口已有全部现场 (串口优先原则)。 */
static void crash_screen(u32 v, const char *name, u64 rip, u64 cr2) {
    u64 saved_cr3 = 0;
    /* 异常可能发生在用户 CR3 下 (fb 物理地址未必映射) —— 切内核页表再画 */
    __asm__ volatile ("mov %%cr3, %0" : "=r"(saved_cr3));
    if (saved_cr3 != proc_kernel_cr3())
        __asm__ volatile ("mov %0, %%cr3" : : "r"(proc_kernel_cr3()) : "memory");
    fb_set_target(0);                       /* 直写真屏 (跳过离屏+合成) */
    fb_draw_rect(0, 0, fb_width(), fb_height(), 0x1E3A8A);   /* 蓝底 */
    fb_draw_rect(0, 0, fb_width(), 4, 0xD64545);             /* 顶部红条 */
    font_draw_text_sz(24, 40, "NDNUTO 遇到问题, 已停止运行",
                      0xFFFFFF, 0x1E3A8A, 32);
    font_draw_text_sz(24, 110, "详情见串口日志 (serial.log)",
                      0xB8CCE8, 0x1E3A8A, 16);
    /* 行1: 异常号 + 名 */
    {
        char l1[96]; int i = 0;
        const char *p = "异常: ";
        while (*p) l1[i++] = *p++;
        if (v >= 10) l1[i++] = (char)('0' + v / 10);
        l1[i++] = (char)('0' + v % 10); l1[i++] = ' ';
        p = name; while (*p && i < 90) l1[i++] = *p++;
        l1[i] = 0;
        font_draw_text_sz(24, 150, l1, 0xFFFFFF, 0x1E3A8A, 20);
    }
    /* 行2: RIP (手工 16 进制到栈 buf, printk 不适用 UI) */
    {
        char l2[96]; int i = 0;
        const char *p = "RIP: 0x";
        while (*p) l2[i++] = *p++;
        const char *hex = "0123456789ABCDEF";
        u64 val = rip; int started = 0;
        for (int s = 60; s >= 0; s -= 4) {
            int d = (int)((val >> s) & 0xF);
            if (d || started || s == 0) { l2[i++] = hex[d]; started = 1; }
        }
        l2[i] = 0;
        font_draw_text_sz(24, 185, l2, 0xFFFFFF, 0x1E3A8A, 20);
    }
    /* 行3: CR2 (#PF 才有) */
    if (v == 14) {
        char l3[96]; int i = 0;
        const char *p = "出错地址: 0x";
        while (*p) l3[i++] = *p++;
        const char *hex = "0123456789ABCDEF";
        u64 val = cr2; int started = 0;
        for (int s = 60; s >= 0; s -= 4) {
            int d = (int)((val >> s) & 0xF);
            if (d || started || s == 0) { l3[i++] = hex[d]; started = 1; }
        }
        l3[i] = 0;
        font_draw_text_sz(24, 220, l3, 0xFFFFFF, 0x1E3A8A, 20);
    }
    font_draw_text_sz(24, 280, "请关机重启虚拟机 (串口日志已保存完整现场)",
                      0xB8CCE8, 0x1E3A8A, 16);
}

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
    u64 cr2_val = 0;                      /* 12-13: crash_screen 也要用 */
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
            __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2_val));
            printk("    CR2=%p (faulting vaddr)\n", (void*)cr2_val);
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

    /* 12-13: 死机画面 —— 串口已打完, 屏幕呈现 (用户点名: 冻结时不知道
     * 发生了什么, 要 BSOD 式画面) */
    if (v < 32) crash_screen(v, g_exc_names[v], frame->rip, cr2_val);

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
