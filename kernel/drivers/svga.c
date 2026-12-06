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
 * GRND Kernel - VMware SVGA II 驱动实现 (阶段 8.7 GPU)
 *
 * 阶段 S1: PCI BAR 读取 + 寄存器 MMIO + 读 ID 验证 (安全调试)
 * 后续: FIFO 命令队列 / GMR / 2D 加速 blit (见 docs/GPU-SVGA.md)
 *
 * VMware SVGA II (PCI 00:0F.0 VID=15AD DID=0405):
 *   BAR0 = 寄存器空间 (MMIO index/data 端口对, 64KB)
 *   BAR1 = VRAM 帧缓冲 (MMIO 线性映射, 16-256MB)
 *
 * 内核页表是身份映射 0-4GB, BAR 物理地址在此范围内可直接当指针用。
 * ============================================================ */
#include "svga.h"
#include "pci.h"
#include "../lib/print.h"
#include "../lib/string.h"

/* ---- 探测状态 ---- */
static int  g_svga_ok = 0;
static u8   g_bus, g_dev, g_func;
static u32  g_bar0 = 0;       /* 寄存器空间 MMIO 基址 (物理=虚拟, 身份映射) */
static u32  g_bar1 = 0;       /* VRAM MMIO 基址 */
static u32  g_caps = 0;
static u32  g_vram_size = 0;
static u32  g_fifo_size = 0;

/* BAR0 是 IO 端口 (bit0=1), 用 outl/inl 访问; BAR1 是 MMIO (VRAM)。
 * pci.h 已提供 outl/inl (32bit IO 端口读写) */

/* ---- SVGA 寄存器访问 (BAR0 IO 端口 index/data 对) ----
 * BAR0 + 0 = INDEX (IO 端口, 写寄存器号)
 * BAR0 + 4 = VALUE (IO 端口, 读写值) */
u32 svga_read_reg(u32 reg) {
    if (!g_bar0) return 0xFFFFFFFF;
    outl(g_bar0 + SVGA_INDEX_PORT, reg);
    return inl(g_bar0 + SVGA_VALUE_PORT);
}

void svga_write_reg(u32 reg, u32 val) {
    if (!g_bar0) return;
    outl(g_bar0 + SVGA_INDEX_PORT, reg);
    outl(g_bar0 + SVGA_VALUE_PORT, val);
}

int svga_ok(void) { return g_svga_ok; }
u32 svga_bar0(void) { return g_bar0; }
u32 svga_bar1(void) { return g_bar1; }
u32 svga_caps(void) { return g_caps; }
u32 svga_vram_size(void) { return g_vram_size; }
u32 svga_fifo_size(void) { return g_fifo_size; }

/* ------------------------------------------------------------
 * 探测: PCI 找 SVGA II → 读 BAR0/BAR1 → 读 ID 验证 → 读能力
 * 不改显示模式 (ENABLE 不写), 仅读取信息, 安全
 * ------------------------------------------------------------ */
int svga_probe(void) {
    g_svga_ok = 0;
    g_bar0 = g_bar1 = 0;

    /* 1. PCI 找 SVGA II (VID=15AD, DID=0405) */
    u8 b, d, f;
    int found = pci_find_class(0x03, 0xFF, &b, &d, &f);
    if (found < 0) {
        printk("[svga] 未找到 VGA 设备\n");
        return -1;
    }

    /* 确认 VID/DID */
    u16 vid = pci_read16(b, d, f, PCI_VID);
    u16 did = pci_read16(b, d, f, PCI_DID);
    if (vid != 0x15AD || did != 0x0405) {
        printk("[svga] %02x:%02x.%d VID=%04x DID=%04x 非 SVGA II, 跳过\n",
               b, d, f, vid, did);
        return -1;
    }
    g_bus = b; g_dev = d; g_func = f;
    printk("[svga] 发现 SVGA II: %02x:%02x.%d VID=%04x DID=%04x\n",
           b, d, f, vid, did);

    /* 2. 使能 I/O + Memory + BusMaster (UEFI 可能未使能) */
    u16 cmd = pci_read16(b, d, f, PCI_CMD);
    pci_write16(b, d, f, PCI_CMD, cmd | PCI_CMD_IO | PCI_CMD_MEM | PCI_CMD_BM);
    cmd = pci_read16(b, d, f, PCI_CMD);
    printk("[svga] 使能后 CMD=%04x\n", cmd);

    /* 3. 读 BAR0-BAR5 (低 4 位是标志: bit0=IO/MMIO, bit1-3=类型)
     * VMware SVGA II: BAR0 = IO 端口 (bit0=1), BAR1 = MMIO VRAM (bit0=0)
     * IO BAR: 基址 = BAR & ~0x3; MMIO BAR: 基址 = BAR & ~0xF */
    u32 bars[6];
    for (int i = 0; i < 6; i++)
        bars[i] = pci_read32(b, d, f, PCI_BAR0 + i * 4);
    printk("[svga] BAR0-5: %08x %08x %08x %08x %08x %08x\n",
           bars[0], bars[1], bars[2], bars[3], bars[4], bars[5]);
    g_bar0 = bars[0] & ~0x3;          /* IO 端口基址 (bit0=1) */
    g_bar1 = bars[1] & ~0xF;          /* MMIO 基址 (bit0=0) */
    printk("[svga] BAR0 -> IO端口=%08x; BAR1 -> MMIO=%08x\n", g_bar0, g_bar1);

    if (g_bar0 == 0 || (bars[0] & 1) != 1) {
        printk("[svga] BAR0 非 IO 端口 (raw=%08x), 跳过\n", bars[0]);
        g_bar0 = 0;
        return -1;
    }

    /* 3c. 详细调试: 写不同 INDEX, 用 +1 偏移读 VALUE (发现 +4 不响应但 +1 返回 SVGA_ID_2) */
    outl(g_bar0 + 0, 0);   /* INDEX = 0 (ID) */
    u32 id_v1 = inl(g_bar0 + 1);
    outl(g_bar0 + 0, 1);   /* INDEX = 1 (ENABLE) */
    u32 en_v1 = inl(g_bar0 + 1);
    outl(g_bar0 + 0, 12);  /* INDEX = 12 (CAPS) */
    u32 cap_v1 = inl(g_bar0 + 1);
    outl(g_bar0 + 0, 8);   /* INDEX = 8 (VRAM_SIZE) */
    u32 vram_v1 = inl(g_bar0 + 1);
    printk("[svga] +1偏移验证: ID=%08x ENABLE=%08x CAPS=%08x VRAM=%08x\n",
           id_v1, en_v1, cap_v1, vram_v1);

    /* 也试 BAR2 MMIO (0xFB800000) 寄存器空间 */
    u32 *bar2 = (u32 *)(u64)(bars[2] & ~0xF);
    if (bars[2]) {
        printk("[svga] BAR2 MMIO @ %p: %08x %08x %08x %08x\n",
               bar2, bar2[0], bar2[1], bar2[2], bar2[3]);
    }

    /* 4. 读 SVGA_REG_ID 验证设备 (应回 0x90000002 = SVGA_ID_2)
     * 某些 SVGA 实现需先写 ID 协商版本, 否则寄存器读回 0xFFFFFFFF */
    u32 id = svga_read_reg(SVGA_REG_ID);
    printk("[svga] 初读 REG_ID = %08x\n", id);
    if (id != SVGA_ID_2) {
        /* 写 SVGA_ID_2 请求 v2 协议, 再读回确认 */
        svga_write_reg(SVGA_REG_ID, SVGA_ID_2);
        id = svga_read_reg(SVGA_REG_ID);
        printk("[svga] 写 ID 后 REG_ID = %08x (期望 %08x)\n", id, SVGA_ID_2);
    }
    if (id != SVGA_ID_2) {
        printk("[svga] ID 不符, 非 SVGA II v2\n");
        /* 不直接失败: 继续读能力 (某些版本回不同 ID 但仍可用) */
    }

    /* 5. 读能力位 + VRAM/FIFO/位置寄存器 */
    g_caps = svga_read_reg(SVGA_REG_CAPABILITIES);
    g_vram_size = svga_read_reg(SVGA_REG_VRAM_SIZE);
    g_fifo_size = svga_read_reg(SVGA_REG_FIFO_SIZE);
    u32 mem_size = svga_read_reg(SVGA_REG_MEM_SIZE);
    u32 mem_start = svga_read_reg(SVGA_REG_MEM_START);
    u32 fb_start = svga_read_reg(SVGA_REG_FB_START);
    u32 fifo_start = svga_read_reg(SVGA_REG_FIFO_START);
    printk("[svga] 能力=%08x (GMR=%d) VRAM=%uKB FIFO=%uKB\n",
           g_caps, (g_caps & SVGA_CAP_GMR) ? 1 : 0,
           g_vram_size / 1024, g_fifo_size / 1024);
    printk("[svga] MEM_SIZE=%uKB MEM_START=%08x FB_START=%08x FIFO_START=%08x\n",
           mem_size / 1024, mem_start, fb_start, fifo_start);

    /* 6. 读当前模式 (ENABLE 状态 + 分辨率) */
    u32 enable = svga_read_reg(SVGA_REG_ENABLE);
    u32 w = svga_read_reg(SVGA_REG_WIDTH);
    u32 h = svga_read_reg(SVGA_REG_HEIGHT);
    u32 bpp = svga_read_reg(SVGA_REG_BITS_PER_PIXEL);
    printk("[svga] 当前: ENABLE=%u %ux%u %ubpp\n", enable, w, h, bpp);

    g_svga_ok = 1;
    printk("[svga] 探测成功 (S1 完成)\n");
    return 0;
}

/* ------------------------------------------------------------
 * S2: 使能 SVGA 模式 + 设分辨率/色深
 * 顺序: 先设 WIDTH/HEIGHT/BPP, 初始化 FIFO, 再 ENABLE=1
 * (规范: 设备使能后开始扫描 FIFO 执行命令, FIFO 在 ENABLE 后初始化)
 * 成功后屏幕从 GOP 切到 SVGA (GOP 帧缓冲可能立即失效)
 * 返回 0=成功, -1=未探测/使能失败
 * ------------------------------------------------------------ */

/* SVGA FIFO 命令 ID (svga3d_reg.h) */
#define SVGA_CMD_UPDATE  1    /* x,y,w,h - 通知设备重绘区域 */
#define SVGA_CMD_RECT_FILL 2
#define SVGA_CMD_RECT_COPY 3

static volatile u32 *g_fifo = 0;   /* FIFO 内存指针 (VRAM 内) */
/* g_fifo_size 复用顶部探测状态变量 (svga_probe 已读 SVGA_REG_FIFO_SIZE) */

/* 初始化 FIFO: 映射 FIFO 内存 + 写指针归零 (空队列)
 * 在 ENABLE=1 之后调用 (设备使能后开始扫描 FIFO, 之前写可能被忽略)
 * 关键: FIFO 在 VRAM 偏移处, VRAM 基址是 BAR1(0xF0000000), 不是 FB_START(0xFB800000) */
static void svga_fifo_init(void) {
    u32 fifo_start = svga_read_reg(SVGA_REG_FIFO_START);
    g_fifo = (volatile u32 *)(u64)(g_bar1 + fifo_start);  /* BAR1 + offset, 不是 FB_START */
    /* g_fifo_size 已在 svga_probe 中读出 (SVGA_REG_FIFO_SIZE) */
    /* 写 FIFO_RESERVED=0 (某些版本需要) */
    svga_write_reg(SVGA_REG_FIFO_RESERVED, 0);
    /* 空队列: 只写 NEXT=0 (STOP 是设备维护的, 不写, 避免干扰) */
    svga_write_reg(SVGA_REG_FIFO_NEXT, 0);
    /* 短暂等待设备同步 */
    for (volatile int i = 0; i < 1000; i++) {}
    u32 next = svga_read_reg(SVGA_REG_FIFO_NEXT);
    u32 stop = svga_read_reg(SVGA_REG_FIFO_STOP);
    printk("[svga] FIFO: base=%p (BAR1+%08x) size=%uKB next=%u stop=%u\n",
           g_fifo, fifo_start, g_fifo_size / 1024, next, stop);
}

int svga_enable(u32 w, u32 h, u32 bpp) {
    if (!g_svga_ok) {
        printk("[svga] enable 失败: 未探测成功\n");
        return -1;
    }
    printk("[svga] S2: 切 SVGA 模式 %ux%u %ubpp...\n", w, h, bpp);
    svga_write_reg(SVGA_REG_WIDTH, w);
    svga_write_reg(SVGA_REG_HEIGHT, h);
    svga_write_reg(SVGA_REG_BITS_PER_PIXEL, bpp);
    /* 先 ENABLE=1, 再初始化 FIFO (设备使能后才开始扫描 FIFO) */
    svga_write_reg(SVGA_REG_ENABLE, 1);
    svga_fifo_init();
    /* 验证: 读回确认模式生效 */
    u32 en = svga_read_reg(SVGA_REG_ENABLE);
    u32 rw = svga_read_reg(SVGA_REG_WIDTH);
    u32 rh = svga_read_reg(SVGA_REG_HEIGHT);
    u32 rb = svga_read_reg(SVGA_REG_BITS_PER_PIXEL);
    printk("[svga] S2 验证: ENABLE=%u %ux%u %ubpp\n", en, rw, rh, rb);
    if (en != 1) {
        printk("[svga] S2 失败: ENABLE 读回 %u (期望 1)\n", en);
        return -1;
    }
    printk("[svga] S2 成功: 已切 SVGA 模式\n");
    return 0;
}

/* S4: 发 SVGA_CMD_UPDATE 命令通知设备刷新区域
 * CPU 直写 VRAM 后必须发此命令, 否则设备不知道要刷新屏幕 */
void svga_fifo_update(u32 x, u32 y, u32 w, u32 h) {
    if (!g_fifo || !g_fifo_size) {
        printk("[svga] fifo_update 跳过: FIFO 未初始化\n");
        return;
    }
    /* 等待 FIFO 有空间 (5 个 u32 = 20 字节)
     * 环形队列: 剩余 = fifo_size - (next - stop) */
    u32 next = svga_read_reg(SVGA_REG_FIFO_NEXT);
    u32 stop = svga_read_reg(SVGA_REG_FIFO_STOP);
    while ((next - stop) > g_fifo_size - 20) {
        stop = svga_read_reg(SVGA_REG_FIFO_STOP);
    }
    /* 写命令: [SVGA_CMD_UPDATE=1, x, y, w, h] */
    u32 idx = next / 4;
    g_fifo[idx]     = SVGA_CMD_UPDATE;
    g_fifo[idx + 1] = x;
    g_fifo[idx + 2] = y;
    g_fifo[idx + 3] = w;
    g_fifo[idx + 4] = h;
    /* 推进写指针, 设备消费后 FIFO_STOP 追上来 */
    svga_write_reg(SVGA_REG_FIFO_NEXT, next + 20);
    /* 等命令被消费 (FIFO_STOP 追上 NEXT) */
    for (int i = 0; i < 100000; i++) {
        stop = svga_read_reg(SVGA_REG_FIFO_STOP);
        if (stop >= next + 20) break;
    }
    printk("[svga] UPDATE: (%u,%u,%u,%u) next=%u->%u stop=%u\n", x, y, w, h, next, next + 20, stop);
}

/* ------------------------------------------------------------
 * S3: 往 SVGA VRAM (FB_START) 写全屏测试图, 验证显示链路
 * 四象限色块 (左上红/右上绿/左下蓝/右下黄), 一眼确认全屏覆盖
 * ------------------------------------------------------------ */
void svga_fb_test(void) {
    if (!g_svga_ok) {
        printk("[svga] fb_test 跳过: 未探测成功\n");
        return;
    }
    u32 fb_start = svga_read_reg(SVGA_REG_FB_START);
    u32 w = svga_read_reg(SVGA_REG_WIDTH);
    u32 h = svga_read_reg(SVGA_REG_HEIGHT);
    u32 bpp = svga_read_reg(SVGA_REG_BITS_PER_PIXEL);
    printk("[svga] fb_test: FB=%08x %ux%u %ubpp\n", fb_start, w, h, bpp);
    if (!fb_start || w == 0xFFFFFFFF || h == 0xFFFFFFFF || bpp == 0xFFFFFFFF) {
        printk("[svga] fb_test: 寄存器无效, 跳过\n");
        return;
    }
    /* 全屏四象限色块: 0xRRGGBB 像素值; 若 SVGA 是 BGRA 布局颜色会反, 实测后调 */
    /* BAR1(0xF0000000) 与 GOP 帧缓冲同地址 - SVGA 模式下显示很可能来自 BAR1
     * FB_START(0xFB800000) 可能是 GMR/命令区, 不是显示区 */
    volatile u32 *fb = (volatile u32 *)(u64)g_bar1;
    u32 hw = w / 2, hh = h / 2;
    for (u32 y = 0; y < h; y++) {
        for (u32 x = 0; x < w; x++) {
            u32 c;
            if      (x < hw && y < hh)  c = 0xFF0000;  /* 左上红 */
            else if (x >= hw && y < hh) c = 0x00FF00;  /* 右上绿 */
            else if (x < hw && y >= hh) c = 0x0000FF;  /* 左下蓝 */
            else                        c = 0xFFFF00;  /* 右下黄 */
            fb[y * w + x] = c;
        }
    }
    /* 探测像素格式: 读回左上角第一像素, 看是 0xFF0000(RGB直写) 还是 0x0000FF(BGR需换) */
    u32 probe = fb[0];
    printk("[svga] fb_test: 全屏四象限已写 BAR1=%08x %ux%u; 左上角读回=%08x\n",
           g_bar1, w, h, probe);
    /* S4: 发 UPDATE 命令通知设备刷新全屏 (CPU 直写 VRAM 后必须发, 否则屏幕不更新) */
    svga_fifo_update(0, 0, w, h);
    /* 验收暂停已去掉: 桌面进程起来后会写 BAR1 覆盖四象限, 属正常
     * S4 三组实验最终结论 (2026-10-05): 此 VMware 版本 SVGA II 不处理 FIFO 命令
     * (BAR2 基址: STOP 不动; BAR1 基址: 写入花屏证明生效但 STOP 不动; VMX 19/22 CAPS 一样)
     * 传统 2D FIFO 加速在此环境不可行; GPU 详情见 ROADMAP 8.18 */
}
