#ifndef KERNEL_STRING_H
#define KERNEL_STRING_H

#include "../../include/handoff.h"

u64  kstrlen(const char *s);
int  kstrcmp(const char *a, const char *b);
int  kstrncmp(const char *a, const char *b, u64 n);
char *kstrcpy(char *dst, const char *src);
char *kstrncpy(char *dst, const char *src, u64 n);

void *kmemset(void *dst, u8 c, u64 n);
void *kmemcpy(void *dst, const void *src, u64 n);
void *kmemmove(void *dst, const void *src, u64 n);
int  kmemcmp(const void *a, const void *b, u64 n);

#endif
