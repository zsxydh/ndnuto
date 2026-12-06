; Copyright (C) 2026 zsxydh;
; This program is free software: you can redistribute it and/or modify;
; it under the terms of the GNU General Public License as published by;
; the Free Software Foundation, either version 3 of the License, or;
; (at your option) any later version.;
; This program is distributed in the hope that it will be useful,;
; but WITHOUT ANY WARRANTY; without even the implied warranty of;
; MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the;
; GNU General Public License for more details.;
; You should have received a copy of the GNU General Public License;
; along with this program.  If not, see <https://www.gnu.org/licenses/>.

; ============================================================
; GRND EFI 64-bit Bootloader v3.5
; 简化版: 汇编只做初始化, GOP 查找全在 C 里
; ============================================================
[BITS 64]
default rel

; ---- 导出符号 ----
global  conout_ptr
global  conin_ptr
global  boot_ptr
global  sys_ptr
global  image_handle
global  efi_main
global  efi_print_utf16
global  efi_print_cstr
global  efi_read_key
global  serial_putc
global  serial_print_cstr

extern  kmain

; ---- 数据段 ----
section .data
conout_ptr:   dq 0
conin_ptr:    dq 0
boot_ptr:     dq 0
sys_ptr:      dq 0
image_handle: dq 0
grnd_msg:     db "GRND OK", 0x0D, 0x0A, 0

; ---- 代码段 ----
section .text

; ====== 输出 UTF-16 (给 C 用) ======
efi_print_utf16:
    push rbx
    push rsi
    sub  rsp, 0x18               ; 栈对齐: push rbx(8)+push rsi(8)+sub 0x18(24)=40, RSP≡8
    mov  rsi, rcx               ; rsi = u16* string
    mov  rbx, [conout_ptr]
    test rbx, rbx
    jz   .uret
    mov  rcx, rbx               ; This
    mov  rdx, rsi               ; String
    call [rbx + 0x08]           ; OutputString
.uret:
    add  rsp, 0x18
    pop  rsi
    pop  rbx
    ret

; ====== 输出 ASCII (给 C 用, 自动转 UTF-16) ======
efi_print_cstr:
    push rbx
    sub  rsp, 0x200              ; 分配 512 字节栈空间 (256 UTF-16 chars)
    mov  rbx, rcx               ; rbx = char* (ASCII)
    lea  rcx, [rsp]             ; dest UTF-16 buffer at RSP
    xor  rdx, rdx
.copy_loop:
    mov  al, [rbx + rdx]
    test al, al
    jz   .copy_done
    mov  byte [rcx + rdx*2], al
    mov  byte [rcx + rdx*2 + 1], 0
    inc  rdx
    cmp  rdx, 255
    jb   .copy_loop
.copy_done:
    mov  word [rcx + rdx*2], 0
    mov  rbx, [conout_ptr]
    test rbx, rbx
    jz   .cret
    mov  rcx, rbx
    lea  rdx, [rsp]
    call [rbx + 0x08]
.cret:
    add  rsp, 0x200
    pop  rbx
    ret

; ====== 读取按键 ======
; 返回 u32: 高16位=ScanCode, 低16位=UnicodeChar
; EFI_INPUT_KEY 结构: { u16 ScanCode; u16 UnicodeChar; }
efi_read_key:
    push rbx
    sub  rsp, 0x30
    xor  eax, eax
    mov  rbx, [conin_ptr]
    test rbx, rbx
    jz   .kret
    lea  rcx, [rsp + 0x20]
    mov  dword [rcx], 0
    mov  rdx, rcx
    mov  rcx, rbx
    sub  rsp, 0x20
    call [rbx + 0x08]
    add  rsp, 0x20
    test rax, rax
    jnz  .kret_none
    ; 读取 ScanCode (偏移 0x20) 和 UnicodeChar (偏移 0x22)
    movzx eax, word [rsp + 0x20]   ; ScanCode
    shl  eax, 16                   ; 高16位
    movzx ecx, word [rsp + 0x22]   ; UnicodeChar
    or   eax, ecx                  ; 低16位
    jmp  .kret
.kret_none:
    xor  eax, eax
.kret:
    add  rsp, 0x30
    pop  rbx
    ret

; ====== 串口输出 (COM1 @ 0x3F8) ======
serial_putc:
    sub  rsp, 0x18
    mov  eax, ecx               ; 清零 RAX 高位
    ; 等待发送保持寄存器空
.wait:
    mov  dx, 0x3FD
    in   al, dx
    test al, 0x20
    jz   .wait
    ; 发送字符
    mov  dx, 0x3F8
    mov  al, cl
    out  dx, al
    add  rsp, 0x18
    ret

serial_print_cstr:
    push rbx
    push rsi
    sub  rsp, 0x18               ; 栈对齐: 共 40 字节, RSP≡8 调用前
    mov  rsi, rcx               ; rsi = string ptr
.loop:
    movzx ecx, byte [rsi]       ; 用 movzx 确保 ECX 高位清零
    test cl, cl
    jz   .done
    call serial_putc
    inc  rsi
    jmp  .loop
.done:
    add  rsp, 0x18
    pop  rsi
    pop  rbx
    ret

; ====== handoff_asm_enter(pml4_phys(rcx), stack_ptr(rdx), entry(r8), handoff(r9)
; 切换 CR3, 设置内核栈, 跳到内核入口 (无返回)
global  handoff_asm_enter
handoff_asm_enter:
    cli
    ; handoff ptr -> RDI (内核 kmain 第一个参数)
    mov  rdi, r9
    ; 切换页表
    mov  cr3, rcx
    ; 设置内核栈
    mov  rsp, rdx
    xor  rbp, rbp
    ; 跳内核入口 (r8)
    jmp  r8
    ; 不会返回

; ====== efi_main ======
efi_main:
    mov  rbx, rdx                 ; rbx = SystemTable*
    mov  [image_handle], rcx      ; 保存 ImageHandle (OpenProtocol 需要)

    ; 保存协议指针
    mov  r15, [rbx + 0x30]        ; ConIn*
    mov  [conin_ptr], r15
    mov  r14, [rbx + 0x40]        ; ConOut*
    mov  [conout_ptr], r14
    mov  r13, [rbx + 0x60]        ; BootServices*
    mov  [boot_ptr], r13
    mov  [sys_ptr], rbx

    ; 串口输出 "GRND OK\r\n"
    lea  rcx, [rel grnd_msg]
    call serial_print_cstr

    ; ConOut 输出 "GRND OK\r\n"
    sub  rsp, 0x28
    mov  word [rsp],    0x0047   ; G
    mov  word [rsp+2],  0x0052   ; R
    mov  word [rsp+4],  0x004E   ; N
    mov  word [rsp+6],  0x0044   ; D
    mov  word [rsp+8],  0x0020   ; space
    mov  word [rsp+10], 0x004F   ; O
    mov  word [rsp+12], 0x004B   ; K
    mov  word [rsp+14], 0x000D   ; \r
    mov  word [rsp+16], 0x000A   ; \n
    mov  word [rsp+18], 0x0000   ; \0
    mov  rcx, r14
    lea  rdx, [rsp]
    call [r14 + 0x08]
    add  rsp, 0x28

    ; 直接跳到 C 代码, 所有 GOP 查找在 C 里做
    sub  rsp, 0x28
    call kmain
    add  rsp, 0x28

.halt:
    cli
    hlt
    jmp  .halt
