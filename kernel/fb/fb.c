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
 * GRND Kernel - 帧缓冲显示驱动 (GOP 帧缓冲, 内核模式)
 *
 * UEFI ConOut 在 ExitBootServices 后失效, 内核必须自己写帧缓冲。
 * 字体方案: HZK16 完整 GB2312 字库 (hzk16.h, 与 bootloader 同源),
 *   ASCII/GB2312 混排, 每字符 16x16 点阵, 16px 步进。
 * 支持清屏/像素/矩形/文本/鼠标箭头, 以及矩形背景保存/恢复
 * (三层渲染架构: 静态层 画一次, 文字层 局部重绘, 鼠标层 背景恢复)。
 * ============================================================ */
#include "fb.h"
#include "hzk16.h"   /* hzk16 字库 (回落路径 + gui_main 编辑器); 阶段 7 起主路径走 font.c */
#include "../lib/string.h"
#include "../lib/print.h"

static u32 *g_fb = 0;          /* 帧缓冲虚拟地址 (= 物理地址, 已身份映射) */
static int  g_fb_w = 0;
static int  g_fb_h = 0;
static int  g_fb_pitch_px = 0; /* 每行像素数 = pitch(字节) / 4 */
static int  g_fb_fmt = 0;      /* 0=RGBResv8Bit, 1=BGRResv8Bit */
static u64  g_fb_physaddr = 0; /* 阶段 6: 物理基址 (用户页表窗口映射用) */
static u64  g_fb_spanbytes = 0;

/* ---- 双缓冲 (阶段 7: 消除拖动闪烁) ----
 * 离屏缓冲与帧缓冲同分辨率; 所有绘制可重定向到离屏, 完成后 fb_flip
 * 一次性拷到帧缓冲, 中间帧不出现在屏幕上。仅在 pitch==w 且 ≤1024×768 时启用。 */
#define OFF_W 1024
#define OFF_H 768
static u32 g_offscreen[OFF_W * OFF_H];   /* 3MB BSS; 编译时分配, loader 清零 */
static u32 *g_target = 0;                  /* 0=直写fb, 非0=离屏 */
static int  g_can_flip = 0;

void fb_set_target(u32 *buf) { g_target = buf; }
int  fb_can_flip(void) { return g_can_flip; }
u32  *fb_offscreen(void) { return g_offscreen; }
u32  *fb_screen(void) { return g_fb; }

/* ---- 8.20 第四批: 呈现钩子 (virtio-gpu 显示接管用) ----
 * GOP 路径 (VMware): 不注册钩子, 直写 fb 即显示, 行为零变化。
 * virtio 路径 (QEMU): fb_switch_to_virtio 后 g_fb 指向驱动高半区窗口
 *   (= 2D 资源 backing), CPU 写入不直接上屏, 须 TRANSFER+FLUSH。
 *   直写类绘制 (光标 save/restore/draw、启动桌面、红屏横幅) 累积进
 *   脏盒, 由 fb_flip 尾部(全屏) / 光标绘制尾部 / fb_present() 上屏。
 *   wm.c 无需感知: dirty 帧 offscreen 重绘+flip, 纯移动帧局部直写。 */
static void (*g_present)(int x, int y, int w, int h) = 0;
static int g_pd_x0, g_pd_y0, g_pd_x1, g_pd_y1;    /* 直写脏盒 (空: x0>x1) */

void fb_set_present_hook(void (*fn)(int x, int y, int w, int h)) {
    g_present = fn;
    g_pd_x0 = g_fb_w; g_pd_y0 = g_fb_h; g_pd_x1 = -1; g_pd_y1 = -1;
}

/* 直写 g_fb 时累积脏盒 (target 非 0 = 画离屏, 由 fb_flip 统一上屏) */
static void fb_dirty(int x, int y, int w, int h) {
    if (!g_present || g_target || !g_fb || w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g_fb_w) w = g_fb_w - x;
    if (y + h > g_fb_h) h = g_fb_h - y;
    if (w <= 0 || h <= 0) return;
    if (x < g_pd_x0) g_pd_x0 = x;
    if (y < g_pd_y0) g_pd_y0 = y;
    if (x + w - 1 > g_pd_x1) g_pd_x1 = x + w - 1;
    if (y + h - 1 > g_pd_y1) g_pd_y1 = y + h - 1;
}

/* 上屏: all=1 全屏 (fb_flip 后), 否则脏盒 (直写后); 上屏后清盒 */
static void fb_present_box(int all) {
    if (!g_present || !g_fb) return;
    if (all) {
        g_present(0, 0, g_fb_w, g_fb_h);
    } else if (g_pd_x0 <= g_pd_x1 && g_pd_y0 <= g_pd_y1) {
        g_present(g_pd_x0, g_pd_y0,
                  g_pd_x1 - g_pd_x0 + 1, g_pd_y1 - g_pd_y0 + 1);
    } else {
        return;
    }
    g_pd_x0 = g_fb_w; g_pd_y0 = g_fb_h; g_pd_x1 = -1; g_pd_y1 = -1;
}

/* 8.20: 把直写累积的脏盒上屏 (无接管/空盒时 no-op)。
 * 启动桌面 (main.c)、红屏横幅 (kernel_suicide) 等一次性直绘后调用。 */
void fb_present(void) { fb_present_box(0); }

void fb_flip(void) {
    if (!g_fb || !g_can_flip) return;
    u32 *d = g_fb, *s = g_offscreen;
    int n = g_fb_w * g_fb_h;
    while (n--) *d++ = *s++;               /* u32 拷贝 (比 kmemcpy 字节拷贝快 4×) */
    fb_present_box(1);                      /* 8.20: virtio 接管时全屏 TRANSFER+FLUSH */
}

/* ---- 12-12 X11 DAMAGE 式脏矩形 ---- */
#define FB_DMG_MAX 24
static int g_dmg_n = 0;
static int g_dmg_full = 0;
static int g_dmg[FB_DMG_MAX][4];

void fb_damage_all(void) { g_dmg_full = 1; }

void fb_damage_add(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g_fb_w) w = g_fb_w - x;
    if (y + h > g_fb_h) h = g_fb_h - y;
    if (w <= 0 || h <= 0) return;
    if (g_dmg_full) return;
    if (x == 0 && y == 0 && w >= g_fb_w && h >= g_fb_h) {
        g_dmg_full = 1; g_dmg_n = 0; return;
    }
    /* 相交/紧邻 (±16px) 合并 —— 减碎片, 防表爆 */
    for (int i = 0; i < g_dmg_n; i++) {
        int *d = g_dmg[i];
        if (x < d[0] + d[2] + 16 && x + w + 16 > d[0] &&
            y < d[1] + d[3] + 16 && y + h + 16 > d[1]) {
            int nx0 = x < d[0] ? x : d[0];
            int ny0 = y < d[1] ? y : d[1];
            int nx1 = x + w > d[0] + d[2] ? x + w : d[0] + d[2];
            int ny1 = y + h > d[1] + d[3] ? y + h : d[1] + d[3];
            d[0] = nx0; d[1] = ny0; d[2] = nx1 - nx0; d[3] = ny1 - ny0;
            return;
        }
    }
    if (g_dmg_n >= FB_DMG_MAX) { g_dmg_full = 1; g_dmg_n = 0; return; }
    g_dmg[g_dmg_n][0] = x; g_dmg[g_dmg_n][1] = y;
    g_dmg[g_dmg_n][2] = w; g_dmg[g_dmg_n][3] = h;
    g_dmg_n++;
}

int fb_damage_active(void) { return g_dmg_full || g_dmg_n > 0; }

int fb_damage_hits(int x, int y, int w, int h) {
    if (!fb_damage_active()) return 0;
    if (g_dmg_full) return 1;
    for (int i = 0; i < g_dmg_n; i++) {
        int *d = g_dmg[i];
        if (x < d[0] + d[2] && x + w > d[0] && y < d[1] + d[3] && y + h > d[1])
            return 1;
    }
    return 0;
}

/* 唯一提交者: 逐脏矩形 offscreen→真屏 (can_flip 时两者 pitch 相同) */
void fb_damage_blit(void) {
    if (!g_dmg_full && g_dmg_n == 0) return;
    if (!g_fb || !g_can_flip) { g_dmg_full = 0; g_dmg_n = 0; return; }
    if (g_dmg_full) {
        g_dmg_full = 0; g_dmg_n = 0;
        fb_flip();                     /* 满屏退化: 经验证的整拷路径 */
        return;
    }
    for (int i = 0; i < g_dmg_n; i++) {
        int x = g_dmg[i][0], y = g_dmg[i][1];
        int w = g_dmg[i][2], h = g_dmg[i][3];
        for (int r = 0; r < h; r++) {
            u32 *dst = g_fb + (y + r) * g_fb_pitch_px + x;
            u32 *src = g_offscreen + (y + r) * g_fb_w + x;
            for (int c = 0; c < w; c++) dst[c] = src[c];
        }
        if (g_present) g_present(x, y, w, h);   /* virtio: 逐段 TRANSFER 上屏 */
    }
    g_dmg_n = 0;
}

/* 当前绘制目标和行步进 (offscreen pitch=w, fb pitch=g_fb_pitch_px; can_flip 时两者相等) */
#define FB_ROW(y) ((g_target ? g_target : g_fb) + (y) * g_fb_pitch_px)

void fb_init(handoff_t *h) {
    if (!h) return;
    g_fb          = (u32 *)(u64)h->fb_phys;
    g_fb_w        = (int)h->fb_width;
    g_fb_h        = (int)h->fb_height;
    g_fb_pitch_px = (int)(h->fb_pitch / 4);
    g_fb_fmt      = (int)h->fb_pixel_format;
    g_fb_physaddr = (u64)h->fb_phys;
    g_fb_spanbytes = (u64)h->fb_size;
    g_can_flip = (g_fb_pitch_px == g_fb_w) && (g_fb_w <= OFF_W) && (g_fb_h <= OFF_H);
    printk("[fb] GOP fb=%p %dx%d pitch=%u fmt=%u flip=%d\n",
           g_fb, g_fb_w, g_fb_h, h->fb_pitch, h->fb_pixel_format, g_can_flip);
}

u64 fb_phys(void) { return g_fb_physaddr; }
u64 fb_span(void) { return g_fb_spanbytes; }

/* 8.20 第四批: virtio-gpu 接管显示。g_fb 从 GOP 物理帧缓冲切到驱动映射的
 * 高半区窗口 (窗口内存 = 2D 资源 backing); GOP 帧缓冲弃用, 不再扫描输出。
 * fmt=1: virtio B8G8R8X8 字节序 [B][G][R][X] 与 GOP BGRResv8Bit 同序,
 * pack_rgb 路径复用。分辨率与内核 offscreen 一致 (1024x768), 双缓冲启用。
 * fb_phys/span 清零: 用户态不再映射旧 GOP fb (proc.c L1087 守卫为 0 跳过)。 */
void fb_switch_to_virtio(u32 *win, int w, int h) {
    g_fb = win;
    g_fb_w = w;
    g_fb_h = h;
    g_fb_pitch_px = w;
    g_fb_fmt = 1;                       /* B8G8R8X8 = BGRResv8Bit 字节序 */
    g_fb_physaddr = 0;
    g_fb_spanbytes = 0;
    g_can_flip = (w <= OFF_W && h <= OFF_H);
    g_target = 0;
    g_pd_x0 = w; g_pd_y0 = h; g_pd_x1 = -1; g_pd_y1 = -1;   /* 脏盒空 */
    printk("[fb] virtio 接管: fb=%p %dx%d flip=%d\n", g_fb, w, h, g_can_flip);
}

/* 0xRRGGBB -> 帧缓冲 32-bit 值 (按像素格式调整字节序) */
static inline u32 pack_rgb(u32 rgb) {
    u8 r = (u8)((rgb >> 16) & 0xFF);
    u8 g = (u8)((rgb >> 8)  & 0xFF);
    u8 b = (u8)( rgb        & 0xFF);
    if (g_fb_fmt == 1) /* BGRResv8Bit: 内存字节序 B,G,R,X */
        return (u32)b | ((u32)g << 8) | ((u32)r << 16);
    /* RGBResv8Bit: 内存字节序 R,G,B,X */
    return (u32)r | ((u32)g << 8) | ((u32)b << 16);
}

void fb_put_pixel(int x, int y, u32 rgb) {
    if (!g_fb || x < 0 || y < 0 || x >= g_fb_w || y >= g_fb_h) return;
    if (!g_target) fb_dirty(x, y, 1, 1);   /* 8.20: 直写累积脏盒 (离屏不管) */
    FB_ROW(y)[x] = pack_rgb(rgb);
}

/* 读回像素 -> 0xRRGGBB (pack_rgb 的逆; 供字体 AA 透明背景混合) */
u32 fb_get_pixel(int x, int y) {
    if (!g_fb || x < 0 || y < 0 || x >= g_fb_w || y >= g_fb_h) return 0;
    u32 v = FB_ROW(y)[x];
    u8 r, g, b;
    if (g_fb_fmt == 1) { r = (v >> 16) & 0xFF; g = (v >> 8) & 0xFF; b = v & 0xFF; }
    else               { r = v & 0xFF;          g = (v >> 8) & 0xFF; b = (v >> 16) & 0xFF; }
    return ((u32)r << 16) | ((u32)g << 8) | b;
}

void fb_clear(u32 rgb) {
    if (!g_fb) return;
    u32 v = pack_rgb(rgb);
    u32 *dst = g_target ? g_target : g_fb;
    if (!g_target) fb_dirty(0, 0, g_fb_w, g_fb_h);   /* 8.20 */
    for (int y = 0; y < g_fb_h; y++)
        for (int x = 0; x < g_fb_w; x++)
            dst[y * g_fb_pitch_px + x] = v;
}

void fb_draw_rect(int x, int y, int w, int h, u32 rgb) {
    if (!g_fb) return;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > g_fb_w) x2 = g_fb_w;
    if (y2 > g_fb_h) y2 = g_fb_h;
    u32 v = pack_rgb(rgb);
    u32 *dst = g_target ? g_target : g_fb;
    if (!g_target) fb_dirty(x1, y1, x2 - x1, y2 - y1);   /* 8.20 */
    for (int yy = y1; yy < y2; yy++)
        for (int xx = x1; xx < x2; xx++)
            dst[yy * g_fb_pitch_px + xx] = v;
}

/* ---- 9a (8.23): 圆角矩形 (JUI radius; 扫描线 + 四角 1/4 圆裁剪) ---- */
static int isqrt_floor(int v) {   /* 整数开方下取整 (r<=64 用) */
    if (v <= 0) return 0;
    int s = 0, i = 1;
    while (s + i <= v) { s += i; i += 2; }
    return (i - 1) / 2;
}
void fb_draw_rect_round(int x, int y, int w, int h, int r, u32 rgb) {
    if (!g_fb || w <= 0 || h <= 0) return;
    if (r < 0) r = 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    u32 v = pack_rgb(rgb);
    u32 *dst = g_target ? g_target : g_fb;
    if (!g_target) fb_dirty(x < 0 ? 0 : x, y < 0 ? 0 : y, w, h);
    for (int yy = 0; yy < h; yy++) {
        int dy = -1;                    /* 行圆心距 (负=中段直边) */
        if (yy < r) dy = (r - 1) - yy;                 /* 上角区 */
        else if (yy >= h - r) dy = yy - (h - r);       /* 下角区 */
        int rx0 = 0, rx1 = w;
        if (dy >= 0) {
            int off = r - isqrt_floor(r * r - dy * dy);
            if (off < 0) off = 0;
            rx0 = off;
            rx1 = w - off;
        }
        int sy = y + yy;
        if (sy < 0 || sy >= g_fb_h) continue;
        for (int xx = rx0; xx < rx1; xx++) {
            int sx = x + xx;
            if (sx < 0 || sx >= g_fb_w) continue;
            dst[sy * g_fb_pitch_px + sx] = v;
        }
    }
}

/* ---- 文本渲染 (HZK16, GB2312/ASCII 混排) ---- */

/* 画一个 16x16 点阵字模: 每行 2 字节, 高位在左 */
void fb_draw_glyph(int x, int y, const u8 *glyph, u32 fg_rgb, u32 bg_rgb) {
    if (!g_fb || !glyph) return;
    int draw_bg = (bg_rgb != FB_TRANSPARENT);
    for (int r = 0; r < 16; r++) {
        u8 b0 = glyph[r * 2];
        u8 b1 = glyph[r * 2 + 1];
        for (int c = 0; c < 16; c++) {
            int bit = (c < 8) ? ((b0 >> (7 - c)) & 1) : ((b1 >> (7 - (c - 8))) & 1);
            if (bit) fb_put_pixel(x + c, y + r, fg_rgb);
            else if (draw_bg) fb_put_pixel(x + c, y + r, bg_rgb);
        }
    }
}

static const u8 fb_blank_glyph[32] = {0};   /* 空格/无效字符: 空白字模 */

/* 取下一个字符的字模: ASCII 单字节, GB2312 双字节。
 * *pi 前进相应字节数; 返回 0 表示字符串结束 (i 不动时) */
static const u8 *fb_glyph_lookup(const char *s, int *pi) {
    u8 b1 = (u8)s[*pi];
    if (b1 == 0) return 0;                       /* 结束 */

    if (b1 < 0x80) {                             /* ASCII */
        *pi += 1;
        if (b1 == 0x20) return fb_blank_glyph;   /* 空格 */
        int off = hzk16_ascii_offset(b1);
        return (off >= 0) ? &hzk16_data[off] : fb_blank_glyph;
    }

    u8 b2 = (u8)s[*pi + 1];                      /* GB2312 双字节 */
    if (b2 == 0) return 0;                       /* 悬空高位字节: 结束 */
    *pi += 2;
    int off = hzk16_gb2312_offset(b1, b2);
    return (off >= 0) ? &hzk16_data[off] : fb_blank_glyph;
}

const u8 *fb_glyph_at(const char *s, int *pi) {
    return fb_glyph_lookup(s, pi);
}

int fb_draw_text(int x, int y, const char *s, u32 fg_rgb, u32 bg_rgb) {
    if (!s) return x;
    int cx = x, i = 0;
    while (1) {
        int oi = i;
        const u8 *g = fb_glyph_lookup(s, &i);
        if (i == oi) break;                      /* 没前进 => 结束 */
        fb_draw_glyph(cx, y, g, fg_rgb, bg_rgb);
        cx += 16;
    }
    return cx;
}

int fb_text_width(const char *s) {
    if (!s) return 0;
    int n = 0, i = 0;
    while (1) {
        int oi = i;
        (void)fb_glyph_lookup(s, &i);
        if (i == oi) break;
        n++;
    }
    return n * 16;
}

/* ---- 鼠标层: 矩形背景保存/恢复 ---- */

void fb_save_rect(int x, int y, int w, int h, u32 *buf) {
    if (!g_fb || !buf) return;
    u32 *src = g_target ? g_target : g_fb;
    for (int r = 0; r < h; r++) {
        int sy = y + r;
        if (sy < 0 || sy >= g_fb_h) continue;
        for (int c = 0; c < w; c++) {
            int sx = x + c;
            if (sx < 0 || sx >= g_fb_w) continue;
            buf[r * w + c] = src[sy * g_fb_pitch_px + sx];
        }
    }
}

void fb_restore_rect(int x, int y, int w, int h, const u32 *buf) {
    if (!g_fb || !buf) return;
    u32 *dst = g_target ? g_target : g_fb;
    if (!g_target) fb_dirty(x, y, w, h);   /* 8.20 */
    for (int r = 0; r < h; r++) {
        int sy = y + r;
        if (sy < 0 || sy >= g_fb_h) continue;
        for (int c = 0; c < w; c++) {
            int sx = x + c;
            if (sx < 0 || sx >= g_fb_w) continue;
            dst[sy * g_fb_pitch_px + sx] = buf[r * w + c];
        }
    }
}

/* 鼠标箭头形状本体 (18×18: 三角主体 + 收窄尾部) */
static void arrow_shape(int x, int y, u32 c) {
    for (int r = 0; r <= 11; r++)
        for (int cc = 0; cc <= r; cc++)
            fb_put_pixel(x + cc, y + r, c);
    for (int r = 12; r <= 17; r++) {
        int len = 18 - r;
        for (int cc = 0; cc < len; cc++)
            fb_put_pixel(x + cc, y + r, c);
    }
}

/* 鼠标箭头 (白色填充 + 四周黑描边, 任意背景上可见)
 * 8.15: 原实现只向 (1,1) 单方向偏移描边 —— 左上方向无边, 浅色/亮背景上
 * 白色箭头一大块糊在一起看不清。用户要求"光标也加下阴影": 改 8 方向
 * 完整描边, 形成四周均匀阴影。fb_put_pixel 自带越界保护, 边缘安全。 */
void fb_draw_cursor_arrow(int x, int y, u32 rgb) {
    if (!g_fb) return;
    static const int offs[8][2] = {
        {-1,0},{1,0},{0,-1},{0,1},{-1,-1},{1,-1},{-1,1},{1,1}
    };
    for (int i = 0; i < 8; i++)
        arrow_shape(x + offs[i][0], y + offs[i][1], 0x000000u);
    arrow_shape(x, y, rgb);
    fb_present_box(0);                    /* 8.20: 光标直写完即上屏 (纯移动帧唯一上屏点) */
}

/* 8.17: ↖↘ 双向箭头光标 (鼠标在可拉伸窗口右下角缩放区时显示)。
 * 18×18: 两端实心三角 + 中间 2px 斜线, 8 方向黑描边 (同箭头风格)。 */
static void nwse_shape(int x, int y, u32 c) {
    /* 上左三角 (顶点 (x+1,y+1), 翼朝 ↘): i+j<=5 的三角区 */
    for (int i = 0; i <= 5; i++)
        for (int j = 0; j <= 5 - i; j++)
            fb_put_pixel(x + 1 + i, y + 1 + j, c);
    /* 下右三角 (顶点 (x+16,y+16), 翼朝 ↖) */
    for (int i = 0; i <= 5; i++)
        for (int j = 0; j <= 5 - i; j++)
            fb_put_pixel(x + 16 - i, y + 16 - j, c);
    /* 中间 2px 粗斜线 (连接两三角) */
    for (int i = 6; i <= 11; i++) {
        fb_put_pixel(x + i, y + i, c);
        fb_put_pixel(x + i + 1, y + i, c);
    }
}
void fb_draw_cursor_nwse(int x, int y, u32 rgb) {
    if (!g_fb) return;
    static const int offs[8][2] = {
        {-1,0},{1,0},{0,-1},{0,1},{-1,-1},{1,-1},{-1,1},{1,1}
    };
    for (int i = 0; i < 8; i++)
        nwse_shape(x + offs[i][0], y + offs[i][1], 0x000000u);
    nwse_shape(x, y, rgb);
    fb_present_box(0);                    /* 8.20: 光标直写完即上屏 */
}

/* ARGB 位图 (A=0 透明保留背景) - 渲染 .cur 提取的光标形状 */
void fb_draw_bitmap(int x, int y, const u32 *px, int w, int h) {
    if (!g_fb || !px) return;
    for (int r = 0; r < h; r++)
        for (int c = 0; c < w; c++) {
            u32 p = px[r * w + c];
            if ((p >> 24) == 0) continue;              /* 透明 */
            fb_put_pixel(x + c, y + r, p & 0xFFFFFF);  /* 丢 A, 保留 RGB */
        }
}

/* ---- 10-16: RGB32 位图整块贴图 (锁屏壁纸) ----
 * rgb 每行 w 个 0x00RRGGBB, 共 h 行 (行距 = w, 无额外 padding)。
 * 逐像素过 pack_rgb 按 g_fb_fmt 打包; 尊重 g_target (双缓冲时画离屏,
 * 由 fb_flip 统一上屏); 越界部分按 fb 边界裁剪。 */
void fb_blit_rgb32(int x, int y, const u32 *rgb, int w, int h) {
    if (!g_fb || !rgb || w <= 0 || h <= 0) return;

    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    int sx0 = 0, sy0 = 0;                 /* 源图内偏移 (负起点裁剪) */
    if (x1 < 0) { sx0 = -x1; x1 = 0; }
    if (y1 < 0) { sy0 = -y1; y1 = 0; }
    if (x2 > g_fb_w) x2 = g_fb_w;
    if (y2 > g_fb_h) y2 = g_fb_h;
    if (x1 >= x2 || y1 >= y2) return;

    u32 *dst = g_target ? g_target : g_fb;
    if (!g_target) fb_dirty(x1, y1, x2 - x1, y2 - y1);   /* 8.20: 直写累积脏盒 */
    for (int r = y1; r < y2; r++) {
        const u32 *s = rgb + (u64)(sy0 + (r - y1)) * (u64)w + (u64)sx0;
        u32 *d = dst + (u64)r * (u64)g_fb_pitch_px + (u64)x1;
        for (int c = x1; c < x2; c++)
            *d++ = pack_rgb(*s++);
    }
}

int fb_width(void)  { return g_fb_w; }
int fb_height(void) { return g_fb_h; }
