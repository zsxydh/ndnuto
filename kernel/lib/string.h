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
