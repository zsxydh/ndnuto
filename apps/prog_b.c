/* ============================================================
 * GRND 用户程序 B (阶段 2 验收) - 与 A 同构, 标识为 B
 * ============================================================ */
typedef unsigned long u64;

#define SYS_write   0
#define SYS_yield   1
#define SYS_getpid  2
#define SYS_exit    3

static long sys3(long nr, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                      : "rcx", "r11", "memory");
    return ret;
}

void _start(void) {
    char msg[] = "hello from process B!\n";
    sys3(SYS_write, 1, (long)msg, (long)sizeof(msg) - 1);

    long pid = sys3(SYS_getpid, 0, 0, 0);
    char pidline[] = "pid=B\n";
    pidline[4] = (char)('0' + pid);
    sys3(SYS_write, 1, (long)pidline, (long)sizeof(pidline) - 1);

    /* 隔离实证: 同一虚拟地址, 每进程读到不同的魔数
     * (阶段 5 起代码区 128 页, 魔数在最后一页页尾 0x47FFF8) */
    u64 magic = *(volatile u64 *)0x47FFF8u;
    static const char hexdig[17] = "0123456789ABCDEF";
    char mg[] = "B: page-magic@0x400FF8=0x0000000000000000\n";
    for (int i = 0; i < 16; i++)
        mg[26 + i] = hexdig[(magic >> ((15 - i) * 4)) & 0xF];
    sys3(SYS_write, 1, (long)mg, (long)sizeof(mg) - 1);

    for (volatile long i = 0; i < 3; i++) {
        sys3(SYS_write, 1, (long)"B", 1);
        sys3(SYS_yield, 0, 0, 0);
    }
    sys3(SYS_exit, 0, 0, 0);
    for (;;) __asm__ volatile ("hlt");
}
