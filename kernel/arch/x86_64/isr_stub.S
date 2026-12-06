# Copyright (C) 2026 zsxydh
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

; ============================================================
; ISR Stub for 32 x86_64 exceptions (isr0~isr31)
; 保存寄存器 → 构造 isr_frame_t → 调用 C handler → 恢复
; ============================================================
[BITS 64]
default rel

extern isr_handler

; ---------- 宏: 生成一个 stub ----------
; %1 = vector, %2 = 1 表示 CPU 已 push err_code, 0 表示我们要自己 push 0
%macro ISR_STUB 2
global isr%1
align 16
isr%1:
    ; 错误码
    %if %2 == 0
        push 0          ; 无错误码, 补 0
    %endif
    push %1             ; int_no

    ; 保存通用寄存器 (顺序要匹配 isr_frame_t 定义的 rax,rcx,rdx,rbx,rbp,rsi,rdi,r8..r15)
    ; x86_64 System V ABI 栈是降序, push 顺序 → 内存升序 → 结构升序
    ; 所以按照 isr_frame_t 结构定义 "反着 push"
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    cld                 ; ABI 要求 DF=0 进入 C
    mov rdi, rsp        ; rdi = isr_frame_t*
    call isr_handler

    ; 恢复
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax

    add rsp, 16         ; 扔掉 int_no + err_code
    iretq
%endmacro

; isrN (vector, has_err_code)
ISR_STUB  0, 0  ; #DE
ISR_STUB  1, 0  ; #DB
ISR_STUB  2, 0  ; NMI
ISR_STUB  3, 0  ; #BP
ISR_STUB  4, 0  ; #OF
ISR_STUB  5, 0  ; #BR
ISR_STUB  6, 0  ; #UD
ISR_STUB  7, 0  ; #NM
ISR_STUB  8, 1  ; #DF
ISR_STUB  9, 0  ; Coproc Seg
ISR_STUB 10, 1  ; #TS
ISR_STUB 11, 1  ; #NP
ISR_STUB 12, 1  ; #SS
ISR_STUB 13, 1  ; #GP
ISR_STUB 14, 1  ; #PF
ISR_STUB 15, 0  ; Reserved
ISR_STUB 16, 0  ; #MF
ISR_STUB 17, 1  ; #AC
ISR_STUB 18, 0  ; #MC
ISR_STUB 19, 0  ; #XF
ISR_STUB 20, 0  ; #VE
ISR_STUB 21, 1  ; #CP
ISR_STUB 22, 0  ; Reserved
ISR_STUB 23, 0  ; Reserved
ISR_STUB 24, 0  ; Reserved
ISR_STUB 25, 0  ; Reserved
ISR_STUB 26, 0  ; Reserved
ISR_STUB 27, 0  ; Reserved
ISR_STUB 28, 0  ; Reserved
ISR_STUB 29, 1  ; HV
ISR_STUB 30, 1  ; #VC
ISR_STUB 31, 0  ; #SX

; ---------- IRQ 0-15 (向量 32-47, PIC 重映射到 0x20-0x2F 基址) ----------
ISR_STUB 32, 0  ; IRQ0  PIT (阶段3+: 抢占式调度)
ISR_STUB 33, 0  ; IRQ1  键盘
ISR_STUB 34, 0  ; IRQ2  从片级联
ISR_STUB 35, 0  ; IRQ3  COM2
ISR_STUB 36, 0  ; IRQ4  COM1
ISR_STUB 37, 0  ; IRQ5  LPT2
ISR_STUB 38, 0  ; IRQ6  软盘
ISR_STUB 39, 0  ; IRQ7  LPT1
ISR_STUB 40, 0  ; IRQ8  RTC
ISR_STUB 41, 0  ; IRQ9  ACPI
ISR_STUB 42, 0  ; IRQ10 保留
ISR_STUB 43, 0  ; IRQ11 保留
ISR_STUB 44, 0  ; IRQ12 鼠标
ISR_STUB 45, 0  ; IRQ13 FPU
ISR_STUB 46, 0  ; IRQ14 ATA0
ISR_STUB 47, 0  ; IRQ15 ATA1
