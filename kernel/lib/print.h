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
