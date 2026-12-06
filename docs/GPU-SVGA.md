# Copyright (C) 2026 zsxydh
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

# GPU 渲染方案 — VMware SVGA II 2D 加速（阶段 8.7 文档）

> 用户指示"难就写文档"。VMware SVGA II 驱动评估为阶段级工程量（≈ 阶段 7 字体引擎），本文出方案，实施归后续阶段。目标一句话：**用 VMware 虚拟 GPU（SVGA II）的 2D 加速 blit 替代 CPU 软渲染整屏刷，窗口/字体绘制走硬件命令队列。**

---

## 1. 现状与问题

| 项 | 现状（阶段 8 止） | 问题 |
|----|----|----|
| 渲染路径 | 内核 `fb.c` CPU 软渲染，直写 GOP 帧缓冲 `0xF0000000`（32bpp BGRA） | 每像素 CPU 写，窗口移动/重绘全屏刷，CPU 占用高 |
| 显示设备 | UEFI GOP（ExitBootServices 后线性帧缓冲仍可用） | 仅裸帧缓冲，无硬件加速 |
| GPU | VMware SVGA II 设备已枚举（PCI 00:0F.0）但未驱动 | 闲置 |
| 性能 | 1024×768 全屏重绘 ≈ 3MB/帧 CPU 拷贝 | 多窗口共存下闪烁/卡顿可感知 |

## 2. 设备发现（已实探）

PCI 枚举（阶段 8.6 `pci.c`）已确认：

```
[pci] 00:0F.0 VID=15AD DID=0405 class=0300
```

- **VID=15AD**（VMware），**DID=0405**（SVGA II），**class=0300**（VGA Display Controller）
- BAR0–BAR5 需 `pci_read32` 读出后解码（MMIO / VRAM 基址）
- VMX 配置 `svga.vramSize = 268435456`（256MB VRAM）、`mks.enable3d = TRUE`

## 3. SVGA II 架构

VMware SVGA II（vmsvga）是 VMware 的虚拟 GPU，规范源自 open-vm-tools `svga_reg.h`。

### 3.1 BAR 布局

| BAR | 用途 | 典型大小 |
|-----|------|----------|
| BAR0 | SVGA IO 寄存器空间（MMIO，index/data 端口对） | 64KB |
| BAR1 | VRAM 帧缓冲（线性映射，CPU 可直接写） | 16–256MB |
| BAR2 | FIFO 命令队列（也可放 VRAM 顶部） | — |

> 实际布局需读 PCI BAR 寄存器确认：BAR0 是 MMIO（bit0=0），BAR1 是 MMIO。

### 3.2 寄存器访问模型

通过 BAR0 的 **Index/Value 端口对**访问 SVGA 寄存器（MMIO 偏移）：

```
SVGA_INDEX_OFFSET  0    // 写寄存器号
SVGA_VALUE_OFFSET  4    // 读写寄存器值
```

关键寄存器（`svga_reg.h`）：

| 寄存器号 | 名 | 用途 |
|---------|-----|------|
| 0 | SVGA_REG_ID | 读回设备 ID（验证设备） |
| 1 | SVGA_REG_ENABLE | 0=VGA模式, 1=SVGA模式 |
| 2 | SVGA_REG_WIDTH | 显示宽 |
| 3 | SVGA_REG_HEIGHT | 显示高 |
| 4 | SVGA_REG_MAX_WIDTH | 支持最大宽 |
| 5 | SVGA_REG_MAX_HEIGHT | 支持最大高 |
| 6 | SVGA_REG_DEPTH | 色深 |
| 7 | SVGA_REG_BITS_PER_PIXEL | 每像素位 |
| 8 | SVGA_REG_VRAM_SIZE | VRAM 字节 |
| 9 | SVGA_REG_FIFO_SIZE | FIFO 字节 |
| 10 | SVGA_REG_MEM_SIZE | FB+FIFO 总内存 |
| 11 | SVGA_REG_MEM_START | FB 起始偏移（VRAM 内） |
| 12 | SVGA_REG_CAPABILITIES | 能力位 |
| 13 | SVGA_REG_GMR_ID | GMR 描述符 ID |
| 14 | SVGA_REG_GMR_OFFSET | GMR 偏移 |
| 15 | SVGA_REG_GMR_LENGTH | GMR 长度 |
| 16 | SVGA_REG_GMR_MAX_IDS | 最大 GMR 数 |
| 17 | SVGA_REG_GMR_MAX_LENGTH | 单 GMR 最大页数 |
| 18 | SVGA_REG_FB_START | FB 物理地址（BAR1 基址） |
| 19 | SVGA_REG_FIFO_START | FIFO 物理地址 |
| 20 | SVGA_REG_FIFO_NEXT | FIFO 写指针（客填） |
| 21 | SVGA_REG_FIFO_STOP | FIFO 读指针（设备填） |
| 22 | SVGA_REG_FIFO_RESERVED | FIFO 保留空间 |

### 3.3 能力位（CAPABILITIES）

```
SVGA_CAP_NONE        0x00000000
SVGA_CAP_RECT_FILL   0x00000001   // 矩形填充
SVGA_CAP_RECT_COPY   0x00000002   // 矩形拷贝（blit）
SVGA_CAP_GMR         0x00000008   // Guest Memory Region
SVGA_CAP_CURSOR      0x00000020   // 硬件光标
SVGA_CAP_3D          0x00004000   // 3D 加速（SVGA3D）
```

VMX 配置显示 `sm41/sm5/gl43` 等能力，但 v2D 阶段只依赖 RECT_FILL/RECT_COPY/GMR。

### 3.4 GMR（Guest Memory Region）

GMR 把**客户机物理内存**映射给 SVGA DMA 引擎，使 SVGA 能直接读客户机内存做 blit。流程：

1. 客户机分配连续物理页（内核帧缓冲）
2. `SVGA_REG_GMR_ID = id`，`SVGA_REG_GMR_OFFSET = 0`，`SVGA_REG_GMR_LENGTH = 页数` → 定义 GMR
3. SVGA 命令 `DEFINE_GMRFB` 指定 GMR id + 偏移 + pitch
4. `GMRFB_TRANSFER` 命令把 GMR 区域 blit 到屏幕（或反向）

## 4. FIFO 命令队列

FIFO 是环形队列，位于 VRAM 顶部。命令格式：`[cmd_id, ...args]`，写 `FIFO_NEXT` 提交。

### 4.1 关键 2D 命令

| 命令 ID | 名 | 参数 | 用途 |
|--------|-----|------|------|
| 1 | SVGA_CMD_UPDATE | x,y,w,h | 通知设备重绘区域（CPU 直写 VRAM 后刷新） |
| 2 | SVGA_CMD_RECT_FILL | 颜色,x,y,w,h | 硬件矩形填充（背景/窗口底色） |
| 3 | SVGA_CMD_RECT_COPY | sx,sy,dx,dy,w,h | 硬件矩形拷贝（窗口移动/滚动） |
| 4 | SVGA_CMD_DEFINE_GMRFB | gmr_id, offset, bytesPerLine | 定义 GMR 帧缓冲源 |
| 5 | SVGA_CMD_GMRFB_TO_SCREEN | src_x,src_y,dest_x,dest_y,w,h | GMR → 屏幕 blit |
| 6 | SVGA_CMD_SCREEN_TO_GMRFB | — | 屏幕 → GMR（截图） |
| 7 | SVGA_CMD_DEFINE_CURSOR | — | 硬件光标 |
| 8 | SVGA_CMD_DISPLAY_CURSOR | on/off | 显示/隐藏光标 |
| 9 | SVGA_CMD_MOVE_CURSOR | x,y | 移动光标 |

> `RECT_FILL`/`RECT_COPY` 是核心 2D 加速；`GMRFB_TO_SCREEN` 用于内核帧缓冲上屏。

## 5. 初始化流程

```
svga_init():
  1. pci_find(VID=15AD, DID=0405) → 00:0F.0
  2. 读 BAR0/BAR1 → 解码 MMIO 基址、VRAM 基址
  3. pci_write16(CMD, IO|MEM|BM)  // 使能
  4. 读 SVGA_REG_ID 验证设备
  5. 读 SVGA_REG_CAPABILITIES 确认 RECT_FILL/RECT_COPY/GMR
  6. 设 SVGA_REG_ENABLE = 1       // 进入 SVGA 模式（脱离 VGA/GOP）
  7. 设 SVGA_REG_WIDTH/HEIGHT/BPP = 1024/768/32
  8. 设 SVGA_REG_GUEST_ID          // 标识客户机
  9. 映射 BAR1 VRAM 到内核地址空间（页表）
  10. 初始化 FIFO（写 FIFO_START/NEXT/STOP）
  11. 定义 GMR 0 = 内核帧缓冲物理页
  12. DEFINE_GMRFB(gmr_id=0, offset=0, pitch=4096)
  13. 首帧 GMRFB_TO_SCREEN blit
```

## 6. 集成方案

### 6.1 双路径 fb 层

`kernel/fb/fb.c` 新增 SVGA 路径，与 GOP 软渲染并存：

```
fb_init():
  if (svga_init() == 0) {
      g_render_mode = RENDER_SVGA;    // 硬件加速
      g_fb = svga_vram_ptr;            // CPU 写 VRAM（BAR1）
  } else {
      g_render_mode = RENDER_GOP_SOFT; // 现状：CPU 写 GOP fb
      g_fb = gop_fb;
  }
```

- `RENDER_GOP_SOFT`：现状不变（兼容回退，无 GPU 环境）
- `RENDER_SVGA`：CPU 仍写 VRAM（BAR1），但 `fb_flip` 用 SVGA `GMRFB_TO_SCREEN` 命令上屏；窗口移动/背景用 `RECT_COPY`/`RECT_FILL`

### 6.2 加速点映射

| 现状 CPU 操作 | SVGA 加速替代 |
|--------------|--------------|
| `wm_paint_window`（整窗底色） | `RECT_FILL` |
| 窗口移动（保存+恢复背景） | `RECT_COPY`（源=旧位，目标=新位） |
| 桌面背景重绘 | `RECT_FILL`（全屏） |
| 字体绘制 | 仍 CPU 光栅化到帧缓冲，`GMRFB_TO_SCREEN` 上屏 |
| 鼠标光标 | `DEFINE_CURSOR` + `MOVE_CURSOR`（硬件光标，免 CPU 软绘） |

### 6.3 文件清单（实施时新增）

```
kernel/drivers/svga.c   # SVGA II 驱动 (init/FIFO/命令)
kernel/drivers/svga.h   # 寄存器定义 + API
```

`fb.c` 改 `fb_init`/`fb_flip` 双路径；`wm.c` 窗口操作加 SVGA 命令快路径。

## 7. 实施步骤与验收

| 步 | 内容 | 验收 |
|----|------|------|
| S1 | PCI 读 BAR0/BAR1，读 SVGA_REG_ID | 串口打印 ID + 能力位 |
| S2 | 使能 SVGA + 设 1024×768×32 模式 | 屏幕切到 SVGA 模式（黑屏可控） |
| S3 | 映射 BAR1 VRAM，CPU 写测试图案 | 屏幕显示测试图案 |
| S4 | FIFO 初始化 + `RECT_FILL` 全屏填色 | 屏幕填色（硬件加速） |
| S5 | `RECT_COPY` 区域拷贝 | 窗口移动用硬件 blit |
| S6 | GMR 定义 + `GMRFB_TO_SCREEN` | 内核帧缓冲上屏 |
| S7 | 硬件光标 `DEFINE_CURSOR`/`MOVE_CURSOR` | 鼠标光标硬件渲染 |
| S8 | fb.c 双路径集成，wm.c 快路径 | 全系统 SVGA 加速运行 |

## 8. 风险与限制

1. **UEFI GOP 失效**：进入 SVGA 模式后 GOP 帧缓冲可能不再显示；需在 SVGA 初始化成功后才切，失败回退 GOP
2. **VRAM 映射**：BAR1 256MB 需在内核页表建映射（vmm.c），高半区共享
3. **FIFO 同步**：写 FIFO_NEXT 前需确保设备已消费（FIFO_STOP），否则溢出；需 `fifo_reserve`/`fifo_commit` 机制
4. **分辨率运行时不可改**：SVGA 模式设定后改分辨率需重新初始化（同 GOP 限制）
5. **3D 加速（SVGA3D）**：VMX 配置显示 SM5/GL43 能力，但 3D 驱动工程量再×3，本文不涉及
6. **实体机**：无 SVGA II 的实体 GPU 需另写驱动（VESA/EDID/具体厂商）；VMware 优先

## 9. 工作量评估

| 模块 | 行数估 | 复杂度 |
|------|--------|--------|
| svga.c 初始化+寄存器 | ~400 | 中 |
| FIFO 命令队列 | ~300 | 中高（同步） |
| GMR 管理 | ~200 | 中 |
| fb.c 双路径集成 | ~150 | 低 |
| wm.c 加速点改写 | ~300 | 中（逐操作替换） |
| 硬件光标 | ~150 | 低 |
| **合计** | **~1500** | **≈ 阶段 7 字体引擎** |

> 建议作为独立阶段（如 9 或 10）实施，先 SSD 磁盘已就绪（8.6 完成）后，GPU 加速是纯性能优化，不阻塞功能。

## 10. 参考资料

- VMware SVGA II 规范：open-vm-tools `lib/include/svga_reg.h` / `svga_types.h`
- FIFO 命令：`svga3d_reg.h` 的 `SVGA_FIFO_CMD_*`
- Linux 驱动参考：`drivers/gpu/drm/vmwgfx/`（vmwgfx）
- PCI 枚举：本项目 `kernel/drivers/pci.c`（阶段 8.6 已就绪）

---

**结论**：SVGA II 2D 加速方案可行，设备已枚举，规范清晰。实施为独立阶段，核心收益是窗口移动/背景填充硬件 blit + 硬件光标，CPU 渲染负担显著降低。当前 GOP 软渲染作为回退路径保留，无 GPU 环境仍可运行。

> AI生成
