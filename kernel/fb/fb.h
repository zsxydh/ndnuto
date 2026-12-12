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

#ifndef KERNEL_FB_H
#define KERNEL_FB_H

#include "../../include/handoff.h"

/* hzk16 字库由 fb.c 内部使用 (不在头文件引入, 避免 font.o 等其它包含 fb.h
 * 的单元重复编入 267KB 字库数据); 阶段 7 font.c 仅需 fb 绘制原语。 */

#define FB_FONT_W 16
#define FB_FONT_H 16

/* 颜色为 0xRRGGBB; 驱动内部按 GOP 像素格式打包成帧缓冲值 */
#define FB_TRANSPARENT 0xFFFFFFFFu   /* 画字时表示"不绘制背景" */

void fb_init(handoff_t *h);
void fb_clear(u32 rgb);
void fb_put_pixel(int x, int y, u32 rgb);
u32  fb_get_pixel(int x, int y);   /* 读回像素为 0xRRGGBB (AA 混合透明背景用) */
void fb_draw_rect(int x, int y, int w, int h, u32 rgb);
void fb_draw_rect_round(int x, int y, int w, int h, int r, u32 rgb); /* 9a: JUI radius 圆角 */

/* 画一个 16x16 点阵字模 (每行 2 字节, 高位在左, 与 HZK16 相同) */
void fb_draw_glyph(int x, int y, const u8 *glyph, u32 fg_rgb, u32 bg_rgb);

/* GB2312/ASCII 混排文本 (源码中用 GB2312 字节数组), 每字符 16px 步进
 * 返回绘制结束后的 x 坐标 */
int  fb_draw_text(int x, int y, const char *s, u32 fg_rgb, u32 bg_rgb);

/* 取 s 中从字节 *pi 起的一个字符的字模 (GB2312/ASCII 混排):
 * *pi 前进相应字节数, 返回字模指针; 结束时 *pi 不动并返回 0。
 * 供 UI 逐字符渲染 (选区变色/光标定位等) */
const u8 *fb_glyph_at(const char *s, int *pi);

/* 文本像素宽度 (字符数 * 16) */
int  fb_text_width(const char *s);

void fb_draw_cursor_arrow(int x, int y, u32 rgb);   /* 鼠标箭头 */
void fb_draw_cursor_nwse(int x, int y, u32 rgb);    /* 8.17: ↖↘ 双向箭头 (缩放区光标) */

/* 画 ARGB 位图 (每像素 0xAARRGGBB, A=0 透明保留背景), 自顶向下行序
 * 用于渲染 .cur 提取的光标形状 (beam 等) */
void fb_draw_bitmap(int x, int y, const u32 *px, int w, int h);

/* 10-16: RGB32 位图整块贴图 (锁屏壁纸; 每行 w 个 0x00RRGGBB, 行距 = w)
 * 逐像素按 GOP 像素格式打包, 尊重 fb_set_target 重定向, 越界自动裁剪。 */
void fb_blit_rgb32(int x, int y, const u32 *rgb, int w, int h);

/* ---- 矩形背景保存/恢复 (鼠标层渲染用) ----
 * buf 由调用者提供, 大小 = w*h 个 u32
 * 保存的是原始帧缓冲值 (已按 GOP 格式打包), 恢复时原样写回
 * 越界部分自动裁剪, 保存/恢复采用相同裁剪规则, 一一对应 */
void fb_save_rect(int x, int y, int w, int h, u32 *buf);
void fb_restore_rect(int x, int y, int w, int h, const u32 *buf);

int  fb_width(void);
int  fb_height(void);
u64  fb_phys(void);   /* 帧缓冲物理地址 (proc.c 用户映射用) */
u64  fb_span(void);   /* 帧缓冲大小字节数 */

/* ---- 阶段 7: 双缓冲 (消除拖动闪烁) ----
 * fb_set_target(buf): 设绘制目标 (0=直写帧缓冲, 非0=离屏缓冲)
 * fb_flip(): 把离屏缓冲一次性拷到帧缓冲
 * 用法: fb_set_target(offscreen) → 全部绘制 → fb_flip() → fb_set_target(0) */
void fb_set_target(u32 *buf);
void fb_flip(void);
int  fb_can_flip(void);   /* 1=分辨率支持双缓冲 (pitch==w 且 ≤1024×768) */
u32  *fb_offscreen(void); /* 离屏缓冲指针 (fb_can_flip()==1 时有效) */
u32  *fb_screen(void);   /* 屏幕帧缓冲指针 (直写真实屏) */

/* ---- 8.20 第四批: virtio-gpu 显示接管 ----
 * virtio-gpu 探测成功后由驱动调用: g_fb 从 GOP 物理帧缓冲切到驱动映射的
 * 高半区窗口 (= 2D 资源 backing), GOP 帧缓冲弃用 (不再扫描输出)。
 * 同时注册 present 钩子: fb_flip 尾部 / 光标直写尾部 / fb_present() 时
 * 驱动自动 TRANSFER+FLUSH 上屏。wm.c 无需感知, GOP 路径 (无钩子) 零变化。 */
void fb_switch_to_virtio(u32 *win, int w, int h);
void fb_set_present_hook(void (*fn)(int x, int y, int w, int h));
void fb_present(void);   /* 把直写累积的脏盒上屏 (无接管/空盒时 no-op) */

/* ---- 12-12 X11 DAMAGE 式脏矩形 (离屏→真屏只拷变化区) ----
 * 场景一律画离屏 (Composite); 本表记录"离屏哪些区变了"。
 * fb_damage_blit() 是唯一提交者: 逐矩形拷 offscreen→真屏 (+virtio 逐段上屏)。
 * 取代 fb_flip 整屏 3MB 拷贝 —— 光标闪烁/掉帧的根治点。
 * 单核内核 + 只在 syscall 上下文调用: 无需锁。 */
void fb_damage_add(int x, int y, int w, int h);  /* 自动裁剪; 相交/相邻矩形合并; 超额升级满屏 */
void fb_damage_all(void);                        /* 满屏脏 (整帧重绘后) */
int  fb_damage_active(void);                     /* 1=有未提交脏区 */
int  fb_damage_hits(int x, int y, int w, int h); /* 1=脏区与该矩形相交 (光标求交用) */
void fb_damage_blit(void);                       /* 消费脏区: 只拷脏矩形上屏; 完清空 */

#endif
