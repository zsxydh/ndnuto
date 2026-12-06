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

#ifndef KERNEL_SVGA_H
#define KERNEL_SVGA_H

#include "../../include/handoff.h"

/* ============================================================
 * GRND Kernel - VMware SVGA II 驱动 (阶段 8.7 GPU)
 *
 * VMware 虚拟 GPU (PCI 00:0F.0 VID=15AD DID=0405) 2D 加速:
 *   - BAR0: 寄存器空间 (MMIO index/data 端口对)
 *   - BAR1: VRAM 帧缓冲 (MMIO 线性映射, CPU 直写)
 *   - FIFO 命令队列 (VRAM 顶部): RECT_FILL / RECT_COPY / GMR blit
 *
 * 文档: docs/GPU-SVGA.md
 * ============================================================ */

/* ---- SVGA 寄存器号 (svga_reg.h) ---- */
#define SVGA_REG_ID                0    /* 读回设备 ID (验证设备) */
#define SVGA_REG_ENABLE            1    /* 0=VGA, 1=SVGA 模式 */
#define SVGA_REG_WIDTH             2
#define SVGA_REG_HEIGHT            3
#define SVGA_REG_MAX_WIDTH         4
#define SVGA_REG_MAX_HEIGHT        5
#define SVGA_REG_DEPTH             6
#define SVGA_REG_BITS_PER_PIXEL    7
#define SVGA_REG_VRAM_SIZE          8
#define SVGA_REG_FIFO_SIZE          9
#define SVGA_REG_MEM_SIZE          10    /* FB+FIFO 总内存 */
#define SVGA_REG_MEM_START         11    /* FB 起始偏移 (VRAM 内) */
#define SVGA_REG_CAPABILITIES      12
#define SVGA_REG_GMR_ID            13
#define SVGA_REG_GMR_OFFSET        14
#define SVGA_REG_GMR_LENGTH        15
#define SVGA_REG_GMR_MAX_IDS       16
#define SVGA_REG_GMR_MAX_LENGTH    17
#define SVGA_REG_FB_START          18
#define SVGA_REG_FIFO_START        19
#define SVGA_REG_FIFO_NEXT         20    /* FIFO 写指针 (客填) */
#define SVGA_REG_FIFO_STOP         21    /* FIFO 读指针 (设备填) */
#define SVGA_REG_FIFO_RESERVED     22

/* SVGA_MAKE_ID(ver) = 0x90000000 | ver; SVGA_ID_2 = 0x90000002 */
#define SVGA_MAKE_ID(ver)  (0x90000000U | (ver))
#define SVGA_ID_2          SVGA_MAKE_ID(2)

/* ---- 能力位 (open-vm-tools svga_reg.h 实际定义) ---- */
#define SVGA_CAP_NONE        0x00000000
#define SVGA_CAP_RECT_FILL   0x00000001
#define SVGA_CAP_RECT_COPY   0x00000002
#define SVGA_CAP_VIDEO_BLT   0x00000020
#define SVGA_CAP_3D          0x00000080
#define SVGA_CAP_GMR         0x00001000   /* GMR (实测能力=0x1000) */
#define SVGA_CAP_GMR2        0x00002000

/* ---- BAR0 寄存器访问偏移 (VMware SVGA II 实测发现) ----
 * INDEX 端口 = BAR0 + 0 (写寄存器号)
 * VALUE 端口 = BAR0 + 1 (读写值) — 规范写 +4 但实测 +4 读回 0xFFFFFFFF,
 * 而 inl(BAR0+1) 返回正确的 SVGA_REG_ID/ENABLE/CAPS 值 */
#define SVGA_INDEX_PORT  0
#define SVGA_VALUE_PORT  1

/* 探测 SVGA II 设备: 读 BAR + 读 ID; 不改显示模式 (安全)
 * 返回 0=发现并验证通过, -1=未找到/ID 不符 */
int svga_probe(void);

/* SVGA 是否探测成功 (svga_probe 后可用) */
int svga_ok(void);

/* 读/写 SVGA 寄存器 (经 BAR0 index/data) */
u32 svga_read_reg(u32 reg);
void svga_write_reg(u32 reg, u32 val);

/* 取设备信息 (svga_probe 后): BAR0/BAR1 基址 + 能力位 + VRAM/FIFO 大小 */
u32 svga_bar0(void);
u32 svga_bar1(void);
u32 svga_caps(void);
u32 svga_vram_size(void);
u32 svga_fifo_size(void);

/* S2: 使能 SVGA 模式 + 设分辨率/色深 (从 GOP 切到 SVGA); 0=成功 -1=失败
 * 内部先初始化 FIFO 再 ENABLE=1 (设备使能后开始扫描 FIFO 执行命令) */
int svga_enable(u32 w, u32 h, u32 bpp);

/* S3: 往 SVGA VRAM (FB_START) 写全屏测试图 (四象限色块), 验证显示链路 */
void svga_fb_test(void);

/* S4: 发 SVGA_CMD_UPDATE 命令通知设备刷新区域 (CPU 直写 VRAM 后必须发, 否则不刷新) */
void svga_fifo_update(u32 x, u32 y, u32 w, u32 h);

#endif /* KERNEL_SVGA_H */
