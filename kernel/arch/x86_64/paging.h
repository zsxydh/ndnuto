#ifndef KERNEL_PAGING_H
#define KERNEL_PAGING_H

#include "../../../include/handoff.h"

/* 构建内核自己的 4 级页表 (身份映射 0-4GB + 高半内核区 + 帧缓冲全范围),
 * 并切换 CR3。使内核脱离 Bootloader 的临时页表, 真正自立门户 (long mode)。 */
void paging_init(handoff_t *h);

#endif
