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
 * GRND Kernel - IDE PIO 驱动实现 (阶段 8.6)
 *
 * ide_init 对 4 个端口逐一 IDENTIFY 探测:
 *   - status 0x00/0x7F/0xFF = 无设备
 *   - IDENTIFY 后签名 14 EB = ATAPI 光驱 (跳过)
 *   - 签名 3C C3 = SATA 桥 (跳过)
 *   - 签名 00 00 = ATA 硬盘 → 锁定端口, 读 LBA0 验证
 * 命中后 g_ide_base/g_ide_slave 记录运行时配置, 读写共用。
 *
 * VMware 配置: ide1:0 = 光驱 (ATAPI), ide1:1 = 磁盘 (Secondary Slave)
 * ============================================================ */
#include "ide.h"
#include "pci.h"
#include "../lib/print.h"
#include "../lib/string.h"

int g_ide_base = 0;
int g_ide_slave = 0;
static int g_ide_present = 0;
static u32 g_ide_sectors = 0;   /* IDENTIFY 报告的扇区总数 (fat16_format 用) */

/* 微秒级延迟 (不精确, 足够 IDE 时序) */
static void ide_ns_delay(int n) {
    for (volatile int i = 0; i < n; i++) { (void)i; }
}

/* 等 BSY 清除 (超时 ~100ms, 简单轮询) */
static int ide_wait_bsy(int base) {
    for (int i = 0; i < 100000; i++) {
        if (!(ide_inb(base + IDE_STATUS) & IDE_STAT_BSY)) return 0;
    }
    return -1;
}

/* 等 DRQ 置位 (数据就绪); ERR 置位提前失败 */
static int ide_wait_drq(int base) {
    for (int i = 0; i < 100000; i++) {
        u8 s = ide_inb(base + IDE_STATUS);
        if (s & IDE_STAT_ERR) return -1;
        if (s & IDE_STAT_DRQ) return 0;
    }
    return -1;
}

/* ------------------------------------------------------------
 * 对单个端口发 IDENTIFY 判定设备类型
 * 返回 0 = ATA 硬盘命中 (g_ide_* 已配置); -1 = 无设备/ATAPI/SATA
 * ------------------------------------------------------------ */
static int ide_probe_port(int base, int slave, const char *name) {
    /* 1. 选择驱动器, 等驱动器切换 (ATA spec: 400ns) */
    ide_outb(base + IDE_DRIVE, 0xE0 | (slave ? 0x10 : 0));
    ide_ns_delay(5000);
    u8 st = ide_inb(base + IDE_STATUS);
    if (st == 0x00 || st == 0xFF || st == 0x7F) {
        printk("[ide] %s: 无设备 (status=%02x)\n", name, st);
        return -1;
    }

    /* 2. IDENTIFY: 先清特征寄存器, 再选驱动器, 发命令 */
    ide_outb(base + IDE_COUNT, 0);
    ide_outb(base + IDE_LBA_LO, 0);
    ide_outb(base + IDE_LBA_MID, 0);
    ide_outb(base + IDE_LBA_HI, 0);
    ide_outb(base + IDE_DRIVE, 0xE0 | (slave ? 0x10 : 0));
    ide_ns_delay(5000);
    ide_outb(base + IDE_STATUS, IDE_CMD_IDENT);
    ide_ns_delay(4000);   /* 命令解码 >400ns 后才能读状态 */

    /* 3. 等 BSY 清除 */
    if (ide_wait_bsy(base)) {
        printk("[ide] %s: IDENTIFY BSY 超时 (status=%02x)\n",
               name, ide_inb(base + IDE_STATUS));
        return -1;
    }

    /* 4. 签名判定: ATAPI/SATA 设备对 0xEC 回签名并 ABORT */
    u8 mid = ide_inb(base + IDE_LBA_MID);
    u8 hi  = ide_inb(base + IDE_LBA_HI);
    if (mid == IDE_SIG_ATAPI_MID && hi == IDE_SIG_ATAPI_HI) {
        printk("[ide] %s: ATAPI 光驱, 跳过\n", name);
        return -1;
    }
    if (mid == IDE_SIG_SATA_MID && hi == IDE_SIG_SATA_HI) {
        printk("[ide] %s: SATA 桥, 跳过\n", name);
        return -1;
    }
    if (mid != 0 || hi != 0) {
        printk("[ide] %s: 未知签名 mid=%02x hi=%02x, 跳过\n", name, mid, hi);
        return -1;
    }

    /* 5. ATA: 等 DRQ, 读 256 word IDENTIFY 数据 */
    if (ide_wait_drq(base)) {
        printk("[ide] %s: IDENTIFY DRQ 超时 (status=%02x err=%02x)\n",
               name, ide_inb(base + IDE_STATUS),
               ide_inb(base + IDE_ERROR));
        return -1;
    }
    u16 id[256];
    ide_insw(base + IDE_DATA, id, 256);

    /* 6. 命中: 锁定运行时配置 */
    g_ide_base = base;
    g_ide_slave = slave;
    g_ide_present = 1;

    /* 日志: LBA28 可寻址扇区数 (word 60-61), 0 则回退 CHS 容量 (word 57-58) */
    u32 lba28 = ((u32)id[61] << 16) | id[60];
    u32 chs_sect = ((u32)id[58] << 16) | id[57];
    u32 sectors = lba28 ? lba28 : chs_sect;
    g_ide_sectors = sectors;
    printk("[ide] %s: ATA 磁盘命中! 扇区=%u (%u MB)\n",
           name, sectors, sectors / 2048);
    return 0;
}

int ide_init(void) {
    /* 0. PCI 枚举使能 IDE 控制器 I/O 空间 (UEFI 未初始化) */
    u8 pbus, pdev, pfunc;
    int found = pci_find_class(0x01, 0x01, &pbus, &pdev, &pfunc);
    if (found >= 0) {
        u16 vid = pci_read16(pbus, pdev, pfunc, PCI_VID);
        u16 cmd = pci_read16(pbus, pdev, pfunc, PCI_CMD);
        printk("[ide] PCI IDE 控制器 %02x:%02x.%d VID=%04x CMD=%04x\n",
               pbus, pdev, pfunc, vid, cmd);
        pci_write16(pbus, pdev, pfunc, PCI_CMD, cmd | PCI_CMD_IO | PCI_CMD_BM);
        cmd = pci_read16(pbus, pdev, pfunc, PCI_CMD);
        printk("[ide] 使能后 CMD=%04x\n", cmd);
    } else {
        printk("[ide] 未找到 PCI IDE 控制器\n");
    }

    /* 1. 4 端口逐一探测, 命中第一个 ATA 硬盘 */
    struct { int base; int slave; const char *name; } ports[] = {
        {IDE_BASE_PRI, 0, "Pri/Master"}, {IDE_BASE_PRI, 1, "Pri/Slave"},
        {IDE_BASE_SEC, 0, "Sec/Master"}, {IDE_BASE_SEC, 1, "Sec/Slave"},
    };
    for (int p = 0; p < 4; p++) {
        if (ide_probe_port(ports[p].base, ports[p].slave, ports[p].name) != 0)
            continue;

        /* 2. PIO 读验证: 读 LBA0 (空盘 MBR 全零属正常, 不验 0x55AA) */
        u8 buf[512];
        if (ide_read_sector(0, buf) == 0) {
            printk("[ide] LBA0 读取成功: %02x %02x %02x %02x ...\n",
                   buf[0], buf[1], buf[2], buf[3]);
            if (buf[510] == 0x55 && buf[511] == 0xAA)
                printk("[ide] 检测到已有 MBR 分区表\n");
            else
                printk("[ide] 空盘无 MBR (FAT16 需先格式化)\n");
            return 0;
        }
        /* 读失败: 释放本次命中, 继续探测下一端口 */
        printk("[ide] %s: LBA0 读取失败, 试下一端口\n", ports[p].name);
        g_ide_present = 0;
    }
    printk("[ide] 未发现可用 ATA 磁盘\n");
    return -1;
}

int ide_present(void) { return g_ide_present; }

/* 磁盘总扇区数 (IDENTIFY 报告); 无盘返回 0 */
u32 ide_sector_count(void) { return g_ide_sectors; }

int ide_read_sector(u32 lba, void *buf) {
    if (!g_ide_present) return -1;
    int base = g_ide_base;

    /* 选驱动器 + LBA[27:24], 等切换 (ATA spec: 400ns) */
    ide_outb(base + IDE_DRIVE,
             0xE0 | (g_ide_slave ? 0x10 : 0) | ((lba >> 24) & 0x0F));
    ide_ns_delay(1000);
    if (ide_wait_bsy(base)) { printk("[ide] read: BSY 超时\n"); return -1; }

    ide_outb(base + IDE_COUNT, 1);
    ide_outb(base + IDE_LBA_LO, (u8)(lba & 0xFF));
    ide_outb(base + IDE_LBA_MID, (u8)((lba >> 8) & 0xFF));
    ide_outb(base + IDE_LBA_HI, (u8)((lba >> 16) & 0xFF));
    ide_outb(base + IDE_STATUS, IDE_CMD_READ);

    if (ide_wait_bsy(base)) { printk("[ide] read: 命令 BSY 超时\n"); return -1; }
    if (ide_wait_drq(base)) {
        printk("[ide] read: DRQ 超时 status=%02x err=%02x\n",
               ide_inb(base + IDE_STATUS), ide_inb(base + IDE_ERROR));
        return -1;
    }
    ide_insw(base + IDE_DATA, (u16 *)buf, 256);
    return 0;
}

int ide_write_sector(u32 lba, const void *buf) {
    if (!g_ide_present) return -1;
    int base = g_ide_base;

    ide_outb(base + IDE_DRIVE,
             0xE0 | (g_ide_slave ? 0x10 : 0) | ((lba >> 24) & 0x0F));
    ide_ns_delay(1000);
    if (ide_wait_bsy(base)) return -1;

    ide_outb(base + IDE_COUNT, 1);
    ide_outb(base + IDE_LBA_LO, (u8)(lba & 0xFF));
    ide_outb(base + IDE_LBA_MID, (u8)((lba >> 8) & 0xFF));
    ide_outb(base + IDE_LBA_HI, (u8)((lba >> 16) & 0xFF));
    ide_outb(base + IDE_STATUS, IDE_CMD_WRITE);

    /* 写命令: 等 DRQ (设备请求数据) */
    if (ide_wait_bsy(base)) return -1;
    if (ide_wait_drq(base)) return -1;
    ide_outsw(base + IDE_DATA, (const u16 *)buf, 256);

    /* 等写完 + 查 ERR */
    if (ide_wait_bsy(base)) return -1;
    u8 st = ide_inb(base + IDE_STATUS);
    if (st & IDE_STAT_ERR) {
        printk("[ide] write: ERR=%02x\n", ide_inb(base + IDE_ERROR));
        return -1;
    }
    return 0;
}
