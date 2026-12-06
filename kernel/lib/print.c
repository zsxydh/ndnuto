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

#include "print.h"
#include "string.h"

/* ---- x86 I/O 端口 ---- */
static inline void outb(u16 port, u8 v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}
static inline u8 inb(u16 port) {
    u8 v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

void serial_init(void) {
    /* 115200 8N1 */
    outb(COM1_PORT + 1, 0x00);   /* 禁止中断 */
    outb(COM1_PORT + 3, 0x80);   /* DLAB = 1 */
    outb(COM1_PORT + 0, 0x01);   /* lo 除数 = 1 (115200) */
    outb(COM1_PORT + 1, 0x00);   /* hi 除数 */
    outb(COM1_PORT + 3, 0x03);   /* 8N1, DLAB=0 */
    outb(COM1_PORT + 2, 0xC7);   /* FIFO 开, 清, 14-byte 阈值 */
    outb(COM1_PORT + 4, 0x0B);   /* DTR/RTS, 开 IRQ */
}

void kputchar(char c) {
    /* 等待 THR 空 */
    while ((inb(COM1_PORT + 5) & 0x20) == 0);
    outb(COM1_PORT, (u8)c);
}

static void print_str(const char *s) {
    while (*s) {
        if (*s == '\n') kputchar('\r');
        kputchar(*s++);
    }
}

static void print_hex(u64 v, int w) {
    char buf[17];
    int p = 0;
    for (int i = 15; i >= 0; i--) {
        u8 d = (u8)((v >> (i * 4)) & 0xF);
        if (p || d || i < w || i == 0) {
            buf[p++] = (d < 10) ? ('0' + d) : ('A' + d - 10);
        }
    }
    buf[p] = 0;
    print_str(buf);
}

static void print_dec(s64 v) {
    char buf[24];
    int p = 0;
    int neg = 0;
    u64 n;
    if (v < 0) { neg = 1; n = (u64)(-(v + 1)) + 1; }
    else n = (u64)v;
    if (!n) buf[p++] = '0';
    while (n) { buf[p++] = (char)('0' + n % 10); n /= 10; }
    if (neg) buf[p++] = '-';
    for (int i = 0; i < p / 2; i++) { char t = buf[i]; buf[i] = buf[p - 1 - i]; buf[p - 1 - i] = t; }
    buf[p] = 0;
    print_str(buf);
}

__attribute__((format(printf, 1, 2)))
int printk(const char *fmt, ...) {
    const char *p = fmt;
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int cnt = 0;
    while (*p) {
        if (*p != '%') {
            if (*p == '\n') kputchar('\r');
            kputchar(*p);
            cnt++;
            p++;
            continue;
        }
        p++;
        int width = 0;
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        switch (*p) {
            case 's': {
                const char *s = __builtin_va_arg(ap, const char*);
                if (!s) s = "(null)";
                print_str(s);
                cnt += (int)kstrlen(s);
                break;
            }
            case 'c': {
                char c = (char)__builtin_va_arg(ap, int);
                kputchar(c); cnt++;
                break;
            }
            case 'x': case 'X': case 'p': {
                u64 v = (*p == 'p') ? (u64)__builtin_va_arg(ap, void*)
                                    : (u64)__builtin_va_arg(ap, unsigned long long);
                print_hex(v, width);
                cnt += 16;
                break;
            }
            case 'd': case 'i': {
                s64 v = __builtin_va_arg(ap, s64);
                print_dec(v);
                cnt++;
                break;
            }
            case 'u': {
                u64 v = __builtin_va_arg(ap, u64);
                print_dec((s64)v);
                cnt++;
                break;
            }
            case '%':
                kputchar('%'); cnt++; break;
            default:
                kputchar('%'); kputchar(*p); cnt += 2; break;
        }
        p++;
    }
    __builtin_va_end(ap);
    return cnt;
}
