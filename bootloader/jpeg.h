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

#ifndef GRND_BOOTLOADER_JPEG_H
#define GRND_BOOTLOADER_JPEG_H

/* ============================================================
 * GRND Bootloader - baseline JPEG 解码器 (8.22 开机动画)
 *
 * 支持: baseline sequential (SOF0/SOF1), 3 分量 YCbCr,
 *       采样因子 h/v ∈ {1,2} (含 4:2:0), 标准 huffman,
 *       DRI + RSTn (restart), 8-bit 精度量化表
 * 输出: 三个交错平面 (Y 全分辨率 / Cb / Cr 按自身采样率)
 * 环境: freestanding (无 libc, 纯整数运算; mingw-PE 与
 *       宿主 gcc 双环境编译验证对拍 PIL)
 * ============================================================ */
#include "../include/handoff.h"

typedef struct {
    u32 w, h;            /* 图像像素尺寸 */
    u32 mcux, mcuy;      /* MCU 网格数 */
    u32 hmax, vmax;      /* 采样因子最大值 */
    u32 ystride;         /* Y 平面行距 = mcux*hmax*8 */
    u32 cstride;         /* 色度平面行距 = mcux*h1*8 */
    u32 cheight;         /* 色度平面高 = mcuy*v1*8 */
} jpeg_info_t;

/* 解码一帧。平面容量要求:
 *   Y:  ystride * (mcuy*vmax*8)
 *   Cb/Cr: cstride * cheight
 * 平面按 MCU 网格分配 (可能略大于 w/h), 调用方 blit 时按 w/h 裁剪。
 * 返回 0=成功; -1=格式不支持; -2=数据损坏/EOF; -3=参数错 */
int jpeg_decode(const u8 *jpg, u32 len,
                u8 *y_plane, u8 *cb_plane, u8 *cr_plane,
                jpeg_info_t *info);

#endif /* GRND_BOOTLOADER_JPEG_H */
