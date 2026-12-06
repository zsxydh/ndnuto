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

#ifndef GRND_BOOTLOADER_ANIM_H
#define GRND_BOOTLOADER_ANIM_H

/* ============================================================
 * GRND Bootloader - 开机动画播放器 (8.22)
 *
 * 替代已删除的老启动界面 (菜单+倒计时+文字动画)。发布版 ISO 含
 * \boot\anim.tar (113 帧 baseline JPEG 1024x576, USTAR 顺序打包):
 * 播完才进内核; 开发版不打包该文件, loader 打不开即瞬间跳过。
 *
 * 帧从 tar 顺序读 (无索引开销) -> jpeg.c 解码到采样平面 ->
 * 居中 blit 到 GOP 帧缓冲 (逐像素 YCbCr->RGB + 最近邻上采样),
 * 每帧 gBS->Stall(~30ms) 节拍。
 * ============================================================ */
#include "../include/handoff.h"

/* fb: GOP 帧缓冲基址; fbw/fbh: 分辨率; pitch: 行距(字节)
 * bgr: 1=BGRResv8BitPerPel 字节序 [B][G][R][X]
 * GOP 无效时不调用本函数 (kmain 走 text_mode 回退) */
void anim_play(u8 *fb, u32 fbw, u32 fbh, u32 pitch, u32 bgr);

#endif /* GRND_BOOTLOADER_ANIM_H */
