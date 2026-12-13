/*
 * Copyright (C) 2026 zsxydh
 * (GPLv3 头, 同 kthread.c)
 */

#ifndef KERNEL_PROC_KTHREAD_H
#define KERNEL_PROC_KTHREAD_H

/* ---- 阶段 12-MT: 内核线程 (协作式, 第一刀) ---- */
int  kthread_start(const char *name, void (*fn)(void *), void *arg,
                   u64 tick_every);   /* 启动线程; 返回句柄/-1=满 */
int  kthread_sched(u64 now_tick);     /* 跑到期的线程; 返回本次跑的个数 */

#endif /* KERNEL_PROC_KTHREAD_H */
