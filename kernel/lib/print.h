#ifndef KERNEL_PRINT_H
#define KERNEL_PRINT_H

#include "../../include/handoff.h"

/* 串口端口 (COM1) */
#define COM1_PORT 0x3F8

/* 初始化串口 (M1 启动时由内核调用一次) */
void serial_init(void);

/* 内核 printk: 输出到串口 (COM1) */
__attribute__((format(printf, 1, 2)))
int  printk(const char *fmt, ...);

/* 直接写串口字符 */
void kputchar(char c);

#endif
