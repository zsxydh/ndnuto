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

#ifndef KERNEL_VIRTIO_GPU_H
#define KERNEL_VIRTIO_GPU_H

/* ============================================================
 * GRND Kernel - virtio-gpu 驱动接口 (阶段 8.19-8.20)
 * 规范: OASIS virtio v1.3 §4.1 (PCI) + §5.7 (GPU Device)
 * ============================================================ */
#include "../../include/handoff.h"

/* 探测 + capability 解析 + 初始化到 FEATURES_OK (第一批)
 * 返回 0=成功, -1=未发现/不支持 */
int virtio_gpu_probe(void);

/* 探测是否成功 (virtio_gpu_probe == 0) */
int virtio_gpu_ok(void);

/* 最大 scanout 数 (探测成功后有效; GPU device config) */
u32 virtio_gpu_scanouts(void);

/* 第二批 (8.19-2): 发 GET_DISPLAY_INFO 命令, 读回 scanout0 分辨率
 * w/h/en 填 scanout0 的宽/高/启用; 返回 0=成功, -1=失败 */
int virtio_gpu_get_display_info(u32 *w, u32 *h, u32 *enabled);

/* 第四批 (8.20): 渲染接管 —— 建 1024x768 2D 资源 + 768 分散物理页映射
 * 到高半区窗口 0xFFFFFFFF40000000 + fb 切换 + 注册 present 钩子。
 * 成功后 wm/fb 全部绘制经 fb_flip/光标尾部自动 TRANSFER+FLUSH 上屏;
 * 失败 fb 保持 GOP 模式。返回 0=成功, -1=失败 */
int virtio_gpu_init_render(void);

/* 8.21 第五批: 硬件光标 —— cursorq(队列1) + 两个 64x64 B8G8R8A8 资源
 * (arrow/nwse) + UPDATE_CURSOR(0x0300)/MOVE_CURSOR(0x0301)。
 * 光标由设备侧叠加层渲染: 纯移动帧不再 TRANSFER, wm 跳过软件
 * save/restore/draw。失败自动回退软件光标。返回 0=成功, -1=失败 */
int virtio_gpu_init_cursor(void);

/* 硬件光标是否就绪 (wm 据此跳过软件光标绘制; VMware/GOP 恒为 0) */
int virtio_gpu_hw_cursor_active(void);

/* wm 光标流入口: 位置/形状去重, 变化才发 UPDATE/MOVE_CURSOR。
 * nwse: 1=↖↘ 缩放光标 0=普通箭头; x/y = 热点 (位图左上角) 屏幕坐标 */
void virtio_gpu_cursor_update(int x, int y, int nwse);

#endif /* KERNEL_VIRTIO_GPU_H */
