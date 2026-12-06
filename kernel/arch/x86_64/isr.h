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

#ifndef KERNEL_ISR_H
#define KERNEL_ISR_H

#include "../../../include/handoff.h"

/* 中断栈帧 (异常/IRQ 入口保存的寄存器) */
typedef struct {
    /* 由 PUSHAQ 或手动 push: 倒序 (GS, FS, ES, DS 暂不管) */
    u64 r15, r14, r13, r12, r11, r10, r9, r8;
    u64 rdi, rsi, rbp, rbx, rdx, rcx, rax;
    /* 异常号 (我们 push) 及错误码 (CPU push 或我们补 0) */
    u64 int_no;
    u64 err_code;
    /* CPU 自动 push: */
    u64 rip, cs, rflags, rsp, ss;
} __attribute__((packed)) isr_frame_t;

/* stub 入口 (在 isr_stub.S 中) */
extern void isr0(void);   extern void isr1(void);  extern void isr2(void);
extern void isr3(void);   extern void isr4(void);  extern void isr5(void);
extern void isr6(void);   extern void isr7(void);  extern void isr8(void);
extern void isr9(void);   extern void isr10(void); extern void isr11(void);
extern void isr12(void);  extern void isr13(void); extern void isr14(void);
extern void isr15(void);  extern void isr16(void); extern void isr17(void);
extern void isr18(void);  extern void isr19(void); extern void isr20(void);
extern void isr21(void);  extern void isr22(void); extern void isr23(void);
extern void isr24(void);  extern void isr25(void); extern void isr26(void);
extern void isr27(void);  extern void isr28(void); extern void isr29(void);
extern void isr30(void);  extern void isr31(void);

/* IRQ 0-15 stub (向量 32-47, 阶段 3 输入子系统) */
extern void isr32(void);  extern void isr33(void); extern void isr34(void);
extern void isr35(void);  extern void isr36(void); extern void isr37(void);
extern void isr38(void);  extern void isr39(void); extern void isr40(void);
extern void isr41(void);  extern void isr42(void); extern void isr43(void);
extern void isr44(void);  extern void isr45(void); extern void isr46(void);
extern void isr47(void);

/* C 端分发函数 */
void isr_handler(isr_frame_t *frame);
void isr_init(void);

#endif
