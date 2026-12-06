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

#ifndef KERNEL_FB_WALLPAPER_H
#define KERNEL_FB_WALLPAPER_H

/* ============================================================
 * GRND Kernel - 开机锁屏壁纸 (10-16)
 *
 * 素材: initramfs /boot/lockscreen.jpg (baseline JPEG, 1024x768, 4:2:0)
 * 流程: wp_init() 开机解码一次 -> Y/Cb/Cr 平面 -> 一次性转 g_wp_rgb
 *       (0x00RRGGBB); 之后每帧只做 blit, 不再解码/转换。
 * 降级: 素材缺失或解码失败时 g_wp_ok=0, wp_blit() 退回 fb_clear(0x101010),
 *       与 8.23d 安全模式原有纯黑锁屏完全一致。
 * 内存: 全部静态 BSS (kheap 只有 2MB 且 kfree 不合并, 不能 kmalloc)
 *       Y 786432 + Cb 196608 + Cr 196608 + RGB 3145728 = ~4.1MB
 * ============================================================ */
#include "../../include/handoff.h"

/* 开机解码一次。成功 0, 失败 -1 (静默降级, 仅串口 printk)。
 * ramfs_path 形如 "/boot/lockscreen.jpg"。 */
int  wp_init(const char *ramfs_path);

/* 安全模式每帧画壁纸; 未就绪则 fb_clear(0x101010)。
 * 居中贴图: 图比屏大裁中间, 比屏小居中留黑边; 尊重 g_target (双缓冲)。 */
void wp_blit(void);

/* 在壁纸上画时钟 (HH:MM 大字 + YYYY-MM-DD 小字), 水平居中。
 * 时钟走 RTC (drivers/rtc.c), 时区偏移在 wp_init 里读 /etc/时区.cfg。 */
void wp_draw_clock(void);

/* 10-17: 导出时区偏移 (任务栏时钟与锁屏时钟同源, 不再各配一套) */
int  wp_tz_hour(void);

#endif /* KERNEL_FB_WALLPAPER_H */
