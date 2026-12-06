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

#ifndef KERNEL_FB_FONT_H
#define KERNEL_FB_FONT_H

/* TTF 矢量字体引擎 (阶段 7)
 *
 * font_init() 在 kmain (ramfs_mount + fb_init 之后) 调用, 从 initramfs
 * /boot/font.ttf 解析表目录。渲染在 SYS_win_poll 切内核 CR3 后进行
 * (poll 不碰用户内存), 字体数据用原始物理指针直访 —— 内核页表 0-4GB
 * 身份映射覆盖整个 initramfs, 故无需 ramfs 窗口转换。
 *
 * 支持: TTC 集合 (取 face 0) / 单 TTF; cmap 格式 4 与 12; composite 字形
 *       (递归展开 + 2x2/xy/scale 变换); 4x4 超采样抗锯齿; 字形缓存。
 * 跳过: hinting / kerning / GSUB / GPOS。 */

#include "../../include/handoff.h"   /* u8/u16/u32/u64 */

int font_init(void);          /* 0=成功; <0=失败(调用方回落 hzk16) */
int font_ready(void);         /* 1=字体已加载可用 */

/* 在 (x,y) 画一行 UTF-8 文本, 字号 px。
 * fg/bg 为 0xRRGGBB; bg=0xFFFFFFFF(FB_TRANSPARENT) 时逐像素读回帧缓冲混合。
 * 返回绘制结束后的 x 坐标。font 未就绪时回落 fb_draw_text(hzk16, 仅 ASCII 正确)。 */
int font_draw_text_sz(int x, int y, const char *utf8, u32 fg, u32 bg, int px);

/* 阶段 8.15: 带阴影文字 —— 先 8 方向偏移画阴影色再原位画前景 (透明底)。
 * 白色文字直接画壁纸上/亮背景看不清, 用户要求"四周加个阴影"。
 * sh=0x000000 时阴影边缘由字形 alpha 自然过渡 (半透明感)。 */
int font_draw_text_shadow(int x, int y, const char *utf8, u32 fg, u32 sh, int px);

/* UTF-8 文本在字号 px 下的像素宽度 (布局用) */
int font_text_width_sz(const char *utf8, int px);

/* 行高 = ceil(px * 1.25) */
int font_line_height(int px);

#endif
