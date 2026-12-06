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

#ifndef KERNEL_IDE_H
#define KERNEL_IDE_H

#include "../../include/handoff.h"   /* u8/u16/u32 类型 */

/* ============================================================
 * GRND Kernel - IDE PIO 驱动 (阶段 8.6)
 *
 * 最简 ATA/ATAPI PIO 读写驱动 (LBA28):
 *   - ide_init() 自动探测 4 个端口 (Pri/Sec x Master/Slave)
 *   - IDENTIFY 签名判定: ATA 硬盘 / ATAPI 光驱 (跳过) / SATA 桥
 *   - LBA28 寻址 (最大 128GB; 足够虚拟磁盘)
 *   - PIO 传输 (无 DMA): 简单可靠, 适合自研 OS
 *
 * 用法:
 *   ide_init();                     // 探测磁盘 (自动锁定端口)
 *   ide_read_sector(lba, buf);      // 读一个 512B 扇区
 *   ide_write_sector(lba, buf);     // 写一个 512B 扇区
 *
 * VMware 配置: ide1:0 = 光驱 (ATAPI), ide1:1 = 磁盘 (Secondary Slave)
 * 注意: VMX 必须 ide1:1.present = "TRUE", 否则磁盘不挂载
 * ============================================================ */

/* IDE 寄存器偏移 (相对基址) */
#define IDE_DATA    0   /* 数据端口 (16bit) */
#define IDE_ERROR   1   /* 错误/特征 */
#define IDE_COUNT   2   /* 扇区计数 */
#define IDE_LBA_LO  3   /* LBA[7:0] */
#define IDE_LBA_MID 4   /* LBA[15:8] (IDENTIFY 签名低字节) */
#define IDE_LBA_HI  5   /* LBA[23:16] (IDENTIFY 签名高字节) */
#define IDE_DRIVE   6   /* 设备/磁头 (bit6=1 LBA, bit4=1 从盘, bit3-0=LBA[27:24]) */
#define IDE_STATUS  7   /* 命令/状态 */
#define IDE_CONTROL 0x206  /* 控制端口 (基址+0x206): nIEN/SRST */

/* 状态位 */
#define IDE_STAT_BSY  0x80   /* 忙 */
#define IDE_STAT_DRDY 0x40   /* 设备就绪 */
#define IDE_STAT_DRQ  0x08   /* 数据请求 (可读/写) */
#define IDE_STAT_ERR  0x01   /* 错误 */

/* ATA 命令 */
#define IDE_CMD_READ  0x20   /* READ SECTORS (LBA28, PIO) */
#define IDE_CMD_WRITE 0x30   /* WRITE SECTORS (LBA28, PIO) */
#define IDE_CMD_IDENT 0xEC   /* IDENTIFY DEVICE (ATAPI 也响应, 回签名+ABORT) */

/* IDENTIFY 后 LBA_MID/LBA_HI 签名 (区分设备类型) */
#define IDE_SIG_ATA_MID   0x00  /* ATA 硬盘: 00 00 */
#define IDE_SIG_ATA_HI    0x00
#define IDE_SIG_ATAPI_MID 0x14  /* ATAPI 光驱: 14 EB */
#define IDE_SIG_ATAPI_HI  0xEB
#define IDE_SIG_SATA_MID  0x3C  /* SATA 桥: 3C C3 */
#define IDE_SIG_SATA_HI   0xC3

/* 控制器基址 */
#define IDE_BASE_PRI 0x1F0   /* Primary (ide0) */
#define IDE_BASE_SEC 0x170   /* Secondary (ide1) */

/* ---- 运行时探测结果 (ide_init 填充; 读写函数使用) ---- */
extern int g_ide_base;      /* 命中磁盘的基址: 0x1F0 / 0x170 */
extern int g_ide_slave;     /* 0=主盘 1=从盘 */

/* I/O 端口字节读写 (x86 inb/outb) */
static inline void ide_outb(u16 port, u8 val) {
    __asm__ volatile ("outb %0, %1" :: "a"(val), "Nd"(port));
}
static inline u8 ide_inb(u16 port) {
    u8 ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
static inline void ide_outsw(u16 port, const u16 *buf, int words) {
    __asm__ volatile ("rep outsw" :: "c"(words), "S"(buf), "d"(port));
}
static inline void ide_insw(u16 port, u16 *buf, int words) {
    __asm__ volatile ("rep insw" :: "c"(words), "D"(buf), "d"(port));
}

/* 探测磁盘: 4 端口 IDENTIFY, 自动锁定第一个 ATA 硬盘 */
int ide_init(void);

/* 读一个 512B 扇区 (LBA28); 返回 0=成功, -1=失败 */
int ide_read_sector(u32 lba, void *buf);

/* 写一个 512B 扇区 (LBA28); 返回 0=成功, -1=失败 */
int ide_write_sector(u32 lba, const void *buf);

/* 磁盘是否就绪 (ide_init 检测到) */
int ide_present(void);

/* 磁盘总扇区数 (IDENTIFY 报告); 无盘返回 0 (fat16_format 用) */
u32 ide_sector_count(void);

#endif /* KERNEL_IDE_H */
