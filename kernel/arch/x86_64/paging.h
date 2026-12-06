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

#ifndef KERNEL_PAGING_H
#define KERNEL_PAGING_H

#include "../../../include/handoff.h"

/* 构建内核自己的 4 级页表 (身份映射 0-4GB + 高半内核区 + 帧缓冲全范围),
 * 并切换 CR3。使内核脱离 Bootloader 的临时页表, 真正自立门户 (long mode)。 */
void paging_init(handoff_t *h);

#endif
