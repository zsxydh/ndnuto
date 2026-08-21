; ============================================================
; handoff_asm_enter(pml4_phys(rcx), entry_virt(rdx), handoff_virt(r8))
; 切换 CR3 → 设置临时栈 → 跳 kmain (rdi=handoff_virt)
; ============================================================
[BITS 64]
default rel

global handoff_asm_enter

handoff_asm_enter:
    ; RCX = PML4 phys, RDX = entry_virt, R8 = handoff_virt
    mov     cr3, rcx                ; 切换页表 (启用 identity + higher half)

    ; 切换临时栈 (高半区虚拟地址, 0xFFFFFFFF80000000 + 0x9F000 顶)
    mov     rsp, (0xFFFFFFFF80000000 + 0x09F000)

    ; ABI: System V long mode: RDI = first arg
    mov     rdi, r8

    ; 清寄存器, 避免干扰内核
    xor     rax, rax
    xor     rbx, rbx
    xor     rcx, rcx
    xor     rdx, rdx
    xor     rsi, rsi
    xor     rbp, rbp
    xor     r8,  r8
    xor     r9,  r9
    xor     r10, r10
    xor     r11, r11
    xor     r12, r12
    xor     r13, r13
    xor     r14, r14
    xor     r15, r15
    cld

    jmp     rdx
