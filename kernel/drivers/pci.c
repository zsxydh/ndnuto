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
 * GRND Kernel - PCI 配置空间驱动实现 (阶段 8.6)
 * ============================================================ */
#include "pci.h"
#include "../lib/print.h"

#define PCI_ADDR_PORT 0xCF8
#define PCI_DATA_PORT 0xCFC

u32 pci_read32(u8 bus, u8 dev, u8 func, u8 reg) {
    u32 addr = 0x80000000U | ((u32)bus << 16) | ((u32)dev << 11) |
               ((u32)func << 8) | (reg & 0xFC);
    outl(PCI_ADDR_PORT, addr);
    return inl(PCI_DATA_PORT);
}

void pci_write16(u8 bus, u8 dev, u8 func, u8 reg, u16 val) {
    u32 addr = 0x80000000U | ((u32)bus << 16) | ((u32)dev << 11) |
               ((u32)func << 8) | (reg & 0xFC);
    outl(PCI_ADDR_PORT, addr);
    /* 写 16bit: 端口偏移 + (reg & 2) */
    u16 port = PCI_DATA_PORT + (reg & 2);
    __asm__ volatile ("outw %0, %1" :: "a"(val), "Nd"(port));
}

u16 pci_read16(u8 bus, u8 dev, u8 func, u8 reg) {
    u32 v = pci_read32(bus, dev, func, reg & 0xFC);
    return (u16)((v >> ((reg & 2) * 8)) & 0xFFFF);
}

int pci_scan(void) {
    int found = 0;
    printk("[pci] 枚举开始 (bus 0-255, dev 0-31, func 0-7)\n");
    for (u16 bus = 0; bus < 256; bus++) {
        for (u8 dev = 0; dev < 32; dev++) {
            for (u8 func = 0; func < 8; func++) {
                u32 v = pci_read32((u8)bus, dev, func, PCI_VID);
                u16 vid = (u16)(v & 0xFFFF);
                u16 did = (u16)((v >> 16) & 0xFFFF);
                if (vid == 0xFFFF || vid == 0x0000) continue;
                u32 cls = pci_read32((u8)bus, dev, func, PCI_RID);
                u8 base = (u8)((cls >> 24) & 0xFF);
                u8 sub  = (u8)((cls >> 16) & 0xFF);
                printk("[pci] %02x:%02x.%d VID=%04x DID=%04x class=%02x%02x\n",
                       (u8)bus, dev, func, vid, did, base, sub);
                found++;
            }
        }
    }
    printk("[pci] 枚举完成: %d 个设备\n", found);
    return found;
}

int pci_find_class(u8 base_class, u8 sub_class, u8 *out_bus, u8 *out_dev, u8 *out_func) {
    for (u16 bus = 0; bus < 256; bus++) {
        for (u8 dev = 0; dev < 32; dev++) {
            for (u8 func = 0; func < 8; func++) {
                u32 v = pci_read32((u8)bus, dev, func, PCI_VID);
                if ((u16)(v & 0xFFFF) == 0xFFFF || (u16)(v & 0xFFFF) == 0) continue;
                u32 cls = pci_read32((u8)bus, dev, func, PCI_RID);
                u8 base = (u8)((cls >> 24) & 0xFF);
                u8 sub  = (u8)((cls >> 16) & 0xFF);
                if (base != base_class) continue;
                if (sub_class != 0xFF && sub != sub_class) continue;
                *out_bus = (u8)bus; *out_dev = dev; *out_func = func;
                return ((int)bus << 16) | ((int)dev << 8) | func;
            }
        }
    }
    return -1;
}
