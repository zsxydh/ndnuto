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
; GRND Kernel - SYSCALL entry + ring3 返回 (iretq 版)  [阶段 6]
;
; Frame layout (per-process kernel stack, grows down from ksp_entry):
;   高地址 ← [SS][RSP][RFLAGS][CS][RIP][rax][rbx][rbp][r12-r15]
;           [rdi][rsi][rdx][r8][r9][r10] → 低地址 (g_cur_ksp_saved 指这)
; 阶段 8: rax (返回值载体) 也存帧 @ksp_saved+96 —— syscall_dispatch
; 把本进程自己的返回值写进该槽; 抢占/切换后恢复时拿到的不再是他人的 rax。
; 返回用户态用 iretq 直接弹 [RIP CS RFLAGS RSP SS] —— CS/SS 由我们
; 手写 (0x1B/0x23), 不经 STAR 装载。
;   [背景] 2026-10-01 实测: 本机 VMware 上 48 0F 07 (REX.W sysretq)
;   的 CS 装载结果为 STAR[63:48]+16 = 0x2B (compat SYSRET 语义),
;   与 SDM 字面 (REX.W=1 -> CS=STAR 本值) 不符; qithon 入口自报
;   CS=0x2B -> ring3 中断返回 iretq 装载 TSS 描述符型 CS -> #GP(0x28)。
;   iretq 路径的 CS/SS 完全自控, 无此玄学。中断入口(isr stub)本来就
;   是 iretq, 两路径从此统一。
; Single-CPU cooperative scheduling: no swapgs needed.
; ============================================================
default rel

extern syscall_dispatch
extern g_cur_ksp_entry
extern g_cur_ksp_saved
extern g_user_rsp_scratch

section .text

global syscall_entry
syscall_entry:
    mov [g_user_rsp_scratch], rsp
    mov rsp, [g_cur_ksp_entry]

    ; iret 帧 (高→低 push): SS, RSP, RFLAGS, CS, RIP
    push qword 0x23                     ; SS = user data | RPL3
    push qword [g_user_rsp_scratch]     ; 用户 RSP
    push r11                            ; 用户 RFLAGS (syscall 已存 r11)
    push qword 0x1B                     ; CS = user code | RPL3
    push rcx                            ; 用户 RIP (syscall 已存 rcx)
    ; 通用寄存器 (syscall ABI: 除 rax/rcx/r11 外全保留。
;   rax 先入帧 = 最高地址 (槽位 ksp_saved+96), 由 C 层回写返回值)
    push rax
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    push rdi
    push rsi
    push rdx
    push r8
    push r9
    push r10
    mov [g_cur_ksp_saved], rsp

    ; syscall ABI: rax=nr rdi=a1 rsi=a2 rdx=a3 -> C ABI
    mov rcx, rdx                         ; a3 -> rcx (4th arg)
    mov rdx, rsi                         ; a2 -> rdx (3rd arg)
    mov rsi, rdi                         ; a1 -> rsi (2nd arg)
    mov rdi, rax                         ; nr  -> rdi (1st arg)
    call syscall_dispatch

restore:
    ; yield/exit/exec 已把 g_cur_ksp_saved 切到目标进程帧;
    ; 普通系统调用仍指向当前进程。
    ; 阶段 8: 抢占也可能在 dispatch 尾部切走 —— 两种情况同一恢复路径。
    mov rsp, [g_cur_ksp_saved]
    pop r10
    pop r9
    pop r8
    pop rdx
    pop rsi
    pop rdi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop rax          ; 本进程自己的返回值 (C 层已写进帧)
    ; 栈上剩 [RIP][CS][RFLAGS][RSP][SS] —— iretq 回 ring3
    iretq

; ---- launch a process (first run or rescheduled): NO memory access ----
; rdi = pml4_phys, rsi = ksp_saved (预置好的 18 槽 iret 帧)。
global proc_launch
proc_launch:
    mov cr3, rdi                         ; 切到用户页表
    mov rsp, rsi                         ; 指向预置帧
    pop r10
    pop r9
    pop r8
    pop rdx
    pop rsi
    pop rdi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop rax                              ; 阶段 8: 帧内 rax 槽 (初值 0)
    iretq                                ; 弹 [RIP CS RFLAGS RSP SS] 进 ring3
