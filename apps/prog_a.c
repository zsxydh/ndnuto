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

/* ============================================================
 * GRND 用户程序 A (阶段 5 地基验收)
 * 验证: open/read/write syscall + PIT 抢占式调度
 * 读 /apps/hello.txt 内容并通过 write 输出到串口
 * ============================================================ */
typedef unsigned long u64;

#define SYS_write  0
#define SYS_yield  1
#define SYS_getpid 2
#define SYS_exit   3
#define SYS_open  10
#define SYS_read  11
#define SYS_close 12

static long sys3(long nr, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                      : "rcx", "r11", "memory");
    return ret;
}

static long sys0(long nr) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(nr) : "rcx", "r11", "memory");
    return ret;
}

void _start(void) {
    /* 打印进程信息 */
    char msg[] = "process A: opening /apps/hello.txt\n";
    sys3(SYS_write, 1, (long)msg, (long)sizeof(msg) - 1);

    /* 打开文件 */
    long fd = sys3(SYS_open, (long)"/apps/hello.txt", 0, 0);
    char fdmsg[] = "A: open returned fd=0\n";
    fdmsg[20] = (char)('0' + fd);
    sys3(SYS_write, 1, (long)fdmsg, (long)sizeof(fdmsg) - 1);

    if (fd < 0) {
        char err[] = "A: open failed!\n";
        sys3(SYS_write, 1, (long)err, (long)sizeof(err) - 1);
        sys0(SYS_exit);
        for (;;) __asm__ volatile ("hlt");
    }

    /* 读文件内容到栈上缓冲区 */
    char buf[256];
    long n = sys3(SYS_read, fd, (long)buf, (long)sizeof(buf) - 1);
    char rdmsg[] = "A: read returned 0 bytes\n";
    if (n > 0 && n < 100) rdmsg[18] = (char)('0' + n);
    sys3(SYS_write, 1, (long)rdmsg, (long)sizeof(rdmsg) - 1);

    if (n > 0) {
        char hdr[] = "A: file content: ";
        sys3(SYS_write, 1, (long)hdr, (long)sizeof(hdr) - 1);
        sys3(SYS_write, 1, (long)buf, n);
        sys3(SYS_write, 1, (long)"\n", 1);
    }

    /* 关闭文件 */
    sys3(SYS_close, fd, 0, 0);

    /* 协作调度: yield 给 B */
    for (volatile long i = 0; i < 2; i++) {
        char c = (char)('A' + i);
        sys3(SYS_write, 1, (long)&c, 1);
        sys0(SYS_yield);
    }

    sys0(SYS_exit);
    for (;;) __asm__ volatile ("hlt");
}
