#include "isr.h"
#include "idt.h"
#include "../../lib/print.h"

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
        /* type_attr: P=1, DPL=0, 0xE = interrupt gate, long mode 同样编码 */
        idt_set(i, stubs[i], 0x8E, 0);
    }
    /* idt_init 已加载 base+limit; 这里无需再次 lidt, 处理器每次查 IDT 都读内存 */
}
