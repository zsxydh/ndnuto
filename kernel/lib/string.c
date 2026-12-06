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

#include "string.h"

u64 kstrlen(const char *s) {
    u64 n = 0;
    while (s[n]) n++;
    return n;
}

int kstrcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(u8)*a - (int)(u8)*b;
}

int kstrncmp(const char *a, const char *b, u64 n) {
    if (!n) return 0;
    while (--n && *a && *a == *b) { a++; b++; }
    return (int)(u8)*a - (int)(u8)*b;
}

char *kstrcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++));
    return dst;
}

char *kstrncpy(char *dst, const char *src, u64 n) {
    char *d = dst;
    while (n && *src) { *d++ = *src++; n--; }
    while (n--) *d++ = 0;
    return dst;
}

void *kmemset(void *dst, u8 c, u64 n) {
    u8 *d = (u8*)dst;
    while (n--) *d++ = c;
    return dst;
}

void *kmemcpy(void *dst, const void *src, u64 n) {
    u8 *d = (u8*)dst;
    const u8 *s = (const u8*)src;
    while (n--) *d++ = *s++;
    return dst;
}

void *kmemmove(void *dst, const void *src, u64 n) {
    u8 *d = (u8*)dst;
    const u8 *s = (const u8*)src;
    if (d < s) return kmemcpy(dst, src, n);
    while (n--) d[n] = s[n];
    return dst;
}

int kmemcmp(const void *a, const void *b, u64 n) {
    const u8 *pa = (const u8*)a, *pb = (const u8*)b;
    while (n--) {
        if (*pa != *pb) return (int)*pa - (int)*pb;
        pa++; pb++;
    }
    return 0;
}
