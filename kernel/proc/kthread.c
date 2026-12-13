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

/* ============================================================
 * kthread.c — NDNUTO 内核线程 (阶段 12-MT 第一刀: 协作式)
 *
 * 模型 (单核内核的实用多线程, 参照 RT-Thread/eCos 嵌入式路线):
 *   - kthread = 独立内核栈 + C 函数 + 每 tick_max 一次的运行权
 *   - 调度点: PIT IRQ0 的 proc 需求抢占路径 (syscall 边界)
 *     -> 线程不在中断上下文跑, 不碰 ISR 安全约束
 *   - yield_kthread(): 线程主动让出 (长循环里调, 防饿死进程)
 *   - 线程函数约定: while(1) { 干活; yield_kthread(); }
 *
 * 与进程 (ring3) 的关系: 互不打扰。进程切片到边界时若无抢占标志,
 * kthread_sched() 得到运行权 —— 渲染/动画不再被全速轮询的 qithon
 * 挤到一边 (用户实测"长按打字不够利索"的根治点)。
 *
 * 内存: 每线程 16KB 静态内核栈 (BSS), 上限 4 线程。
 * 不做: 抢占式线程栈切换 (汇编 setjmp) —— 第一刀保持协作式,
 *       任何线程函数里必须有 yield 点; 全无风险递进。
 * ============================================================ */
#include "../lib/print.h"
#include "../lib/string.h"
#include "../mm/kheap.h"
#include "proc.h"
#include "kthread.h"

#define KTH_MAX      4
#define KTH_STACK_SZ (16 * 1024)

typedef struct {
    int used;
    void (*fn)(void *arg);
    void *arg;
    char name[12];
    /* 节流: 每 tick_every 个 tick 跑一次 */
    u64 tick_every;
    u64 last_run;
} kth_t;

static kth_t g_kth[KTH_MAX];
static u8    g_kth_stacks[KTH_MAX][KTH_STACK_SZ] __attribute__((aligned(16)));
static int   g_kth_n;

int kthread_start(const char *name, void (*fn)(void *), void *arg,
                  u64 tick_every) {
    if (g_kth_n >= KTH_MAX) return -1;
    kth_t *t = &g_kth[g_kth_n];
    t->used = 1;
    t->fn = fn;
    t->arg = arg;
    t->tick_every = tick_every ? tick_every : 1;
    t->last_run = 0;
    kmemset(t->name, 0, sizeof(t->name));
    for (int i = 0; i < 11 && name[i]; i++) t->name[i] = name[i];
    g_kth_n++;
    printk("[kth] 线程 '%s' 启动 (每 %u tick)\n", t->name,
           (u32)t->tick_every);
    return g_kth_n - 1;
}

/* 遍历运行到期的线程 (协作式: fn 自己要快进快出)。
 * 调用点: SYS_yield (进程让出时) + SYS_sleep_ms 的 hlt 等待间隙。
 * 返回跑过的线程数 (0=本次无事)。 */
int kthread_sched(u64 now_tick) {
    int ran = 0;
    for (int i = 0; i < g_kth_n; i++) {
        kth_t *t = &g_kth[i];
        if (!t->used || !t->fn) continue;
        if (now_tick - t->last_run >= t->tick_every) {
            t->last_run = now_tick;
            t->fn(t->arg);
            ran++;
        }
    }
    return ran;
}
