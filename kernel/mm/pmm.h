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

#ifndef KERNEL_PMM_H
#define KERNEL_PMM_H

#include "../../include/handoff.h"

/* ---- 物理内存分配器 (PMM, 位图式) ----
 * 阶段 2 第一项: 管理物理页帧的分配/释放。
 * 数据源: bootloader 在 handoff 里传来的 UEFI 内存映射,
 * 只把 EfiConventionalMemory 类型纳入可分配范围。 */

void pmm_init(handoff_t *h);   /* 解析内存映射, 建立位图 */
u64  pmm_alloc_frame(void);    /* 分配一页 (4KB); 返回物理地址, 0=失败 */
void pmm_free_frame(u64 pa);   /* 释放一页 (须为 pmm_alloc_frame 所得) */
u64  pmm_count_free(void);     /* 当前空闲页数 */

#endif
