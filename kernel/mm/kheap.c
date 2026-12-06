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

#include "kheap.h"
#include "../lib/string.h"

/* 在 BSS 里留一块 2MB 的空间做 M1 阶段临时堆, 够用即可 */
#define KHEAP_SIZE (2 * 1024 * 1024)   /* 2MB */
#define KHEAP_MAGIC 0x6B68656170      /* 'kheap' */

typedef struct block_hdr {
    u64 magic;
    u64 size;        /* 用户区大小 (不含 header) */
    u64 used;        /* 1 = 已分配 */
    struct block_hdr *next;
} block_hdr_t;

static u8  g_heap_buf[KHEAP_SIZE] __attribute__((aligned(4096)));
static block_hdr_t *g_free_list = 0;

void kheap_init(void) {
    kmemset(g_heap_buf, 0, KHEAP_SIZE);
    block_hdr_t *first = (block_hdr_t*)g_heap_buf;
    first->magic = KHEAP_MAGIC;
    first->size  = KHEAP_SIZE - sizeof(block_hdr_t);
    first->used  = 0;
    first->next  = 0;
    g_free_list  = first;
}

static block_hdr_t *split_block(block_hdr_t *b, u64 need) {
    u64 leftover = b->size - need - sizeof(block_hdr_t);
    if (leftover > sizeof(block_hdr_t) + 16) {
        block_hdr_t *newb = (block_hdr_t*)((u8*)(b + 1) + need);
        newb->magic = KHEAP_MAGIC;
        newb->size  = leftover;
        newb->used  = 0;
        newb->next  = b->next;
        b->size  = need;
        b->next  = newb;
    }
    return b;
}

void *kmalloc(u64 size) {
    if (!size) return 0;
    /* 16 字节对齐 */
    u64 aligned = (size + 15) & ~15ULL;
    block_hdr_t *prev = 0, *cur = g_free_list;
    while (cur) {
        if (cur->magic != KHEAP_MAGIC) return 0;
        if (!cur->used && cur->size >= aligned) {
            split_block(cur, aligned);
            cur->used = 1;
            return (void*)(cur + 1);
        }
        prev = cur;
        cur  = cur->next;
    }
    (void)prev;
    return 0;   /* OOM */
}

void kfree(void *ptr) {
    if (!ptr) return;
    block_hdr_t *b = (block_hdr_t*)ptr - 1;
    if (b->magic != KHEAP_MAGIC || !b->used) return;
    b->used = 0;
    /* M1: 不合并. M3 时再做相邻块合并 */
}
