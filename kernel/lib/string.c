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
