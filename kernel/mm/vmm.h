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

#ifndef KERNEL_VMM_H
#define KERNEL_VMM_H

#include "../../include/handoff.h"

/* ---- 虚拟内存管理 (VMM)  [阶段 2] ----
 * 为用户进程构造独立的 4 级页表地址空间:
 *   - 高半区 (PML4[511]) 复用内核映射, syscall 进内核后代码可见
 *   - 用户页按需映射 (代码页 / 栈页), 权限 P|RW|US
 * 页表帧全部从 PMM 分配; 内核身份映射 0-4GB 存在, 物理地址
 * 可直接当指针操作页表条目。 */

/* 分配并初始化一个用户进程 PML4 (高半区已共享内核);
 * 返回 PML4 物理地址, 0=失败 */
u64 vmm_alloc_user_pml4(void);

/* 在 pml4_phys 的地址空间里把 vaddr (4K 对齐) 映射到 frame_phys,
 * user_perm: 1=用户权限 (P|RW|US), 0=仅内核 (P|RW, supervisor)
 * 中间各级页表按需分配。返回 0=成功 */
int vmm_map_page(u64 pml4_phys, u64 vaddr, u64 frame_phys, int user_perm);

/* 兼容旧名: 用户权限页映射 */
#define vmm_map_user_page(pml4, vaddr, frame) vmm_map_page(pml4, vaddr, frame, 1)

#endif
