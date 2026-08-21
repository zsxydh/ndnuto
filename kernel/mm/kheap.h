#ifndef KERNEL_KHEAP_H
#define KERNEL_KHEAP_H

#include "handoff.h"

/* M1: 简单 bump allocator + 空闲链表 (无回收合并)
 * M3: 换成基于 pmm/vmm 的 slub/buddy */
void  kheap_init(void);
void *kmalloc(u64 size);
void  kfree(void *ptr);

#endif
