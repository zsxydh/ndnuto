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

#ifndef KERNEL_PCI_H
#define KERNEL_PCI_H

/* ============================================================
 * GRND Kernel - PCI 配置空间驱动 (阶段 8.6)
 *
 * 最简 PCI 枚举: 配置空间读写 + 扫描设备 + 使能 I/O/Memory。
 * 用途: 使能 IDE 控制器 I/O 空间 (UEFI 未初始化); 后续 GPU/...
 *
 * PCI 配置空间访问 (0xCF8/0xCFC):
 *   地址端口 0xCF8 (32bit): enable(1) | bus(8) | dev(5) | func(3) | reg(6)
 *   数据端口 0xCFC (32bit): 读写配置寄存器 (little-endian)
 * ============================================================ */

#include "../../include/handoff.h"

/* 配置空间寄存器偏移 */
#define PCI_VID    0x00   /* Vendor ID (16bit) */
#define PCI_DID    0x02   /* Device ID (16bit) */
#define PCI_CMD    0x04   /* Command (16bit): bit0=IO, bit1=Memory, bit2=BusMaster */
#define PCI_STAT   0x06   /* Status */
#define PCI_RID    0x08   /* Revision ID + Class codes */
#define PCI_CLASS  0x09   /* Class code (24bit: base/sub/if) */
#define PCI_BAR0   0x10   /* BAR0 (32bit) */
#define PCI_BAR1   0x14   /* BAR1 */
#define PCI_BAR2   0x18
#define PCI_BAR3   0x1C
#define PCI_BAR4   0x20
#define PCI_BAR5   0x24
#define PCI_INTLINE 0x3C  /* Interrupt Line */

/* PCI 命令位 */
#define PCI_CMD_IO     0x001   /* I/O Space Enable */
#define PCI_CMD_MEM    0x002   /* Memory Space Enable */
#define PCI_CMD_BM     0x004   /* Bus Master Enable */

/* I/O 端口字节/字/双字读写 */
static inline void outl(u16 port, u32 val) {
    __asm__ volatile ("outl %0, %1" :: "a"(val), "Nd"(port));
}
static inline u32 inl(u16 port) {
    u32 ret;
    __asm__ volatile ("inl %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

/* 读 32bit 配置寄存器 */
u32 pci_read32(u8 bus, u8 dev, u8 func, u8 reg);

/* 写 16bit 配置寄存器 (PCI 命令等) */
void pci_write16(u8 bus, u8 dev, u8 func, u8 reg, u16 val);

/* 读 16bit 配置寄存器 */
u16 pci_read16(u8 bus, u8 dev, u8 func, u8 reg);

/* 枚举所有 PCI 设备 (0-255 bus, 0-31 dev, 0-7 func), 打印 VID/DID/Class。
 * 返回找到的设备数。 */
int pci_scan(void);

/* 找某类设备 (base class), 使能 I/O+Memory+BusMaster, 返回 bus<<16|dev<<8|func;
 * 未找到返回 -1。*/
int pci_find_class(u8 base_class, u8 sub_class, u8 *out_bus, u8 *out_dev, u8 *out_func);

#endif /* KERNEL_PCI_H */
