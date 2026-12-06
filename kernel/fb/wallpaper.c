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
 * GRND Kernel - 开机锁屏壁纸实现 (10-16)
 *
 * 解码链: ramfs_lookup(/boot/lockscreen.jpg) -> jpeg_decode(三平面)
 *         -> 一次性 YCbCr->RGB (最近邻上采样, BT.601 Q12 整数)
 *         -> 每帧 fb_blit_rgb32 贴图
 *
 * 上采样/色彩转换算法抄自 bootloader/anim.c:52-79 的 anim_blit()
 * (已与 PIL/libjpeg 对拍: 平滑图 PSNR 56.4dB, 高频图差异仅来自
 *  最近邻 vs fancy 上采样), 仅把"写 GOP 帧缓冲"换成"写 g_wp_rgb"。
 * ============================================================ */
#include "wallpaper.h"
#include "fb.h"
#include "font.h"
#include "jpeg.h"
#include "../fs/ramfs.h"
#include "../lib/print.h"
#include "../lib/string.h"
#include "../proc/proc.h"      /* proc_tick_total (解码耗时计时) */
#include "../drivers/rtc.h"

/* ---- 静态 BSS 平面 (不放 kheap: 2MB 且不回收) ----
 * 尺寸与 jpeg.c 的容量校验同源 (JPEG_CAP_Y / JPEG_CAP_C), 改素材只改 jpeg.h。
 * 4:2:2 素材 (lockscreen.jpg 实测): Y 786432 + Cb 393216 + Cr 393216 = 1.5MB
 * (4:2:0 素材只用一半色度, 预留按更坏的 4:2:2 给) */
static u8  g_wp_y[JPEG_CAP_Y];
static u8  g_wp_cb[JPEG_CAP_C];
static u8  g_wp_cr[JPEG_CAP_C];
static u32 g_wp_rgb[JPEG_MAX_W * JPEG_MAX_H];   /* 0x00RRGGBB, 开机转一次 */

static int g_wp_ok = 0;
static u32 g_wp_w = 0, g_wp_h = 0;
static u32 g_wp_hmax = 1, g_wp_vmax = 1;
static u32 g_wp_ystride = 0, g_wp_cstride = 0, g_wp_cheight = 0;
static int g_tz_hour = 8;      /* 时区偏移 (小时); 默认 +8 中国标准时间 */

/* ---- 时区: /etc/时区.cfg 开头的整数小时 (可带 +/-); 缺失用默认 +8 ---- */
static void wp_load_tz(void) {
    const ramfs_entry_t *e = ramfs_lookup("/etc/时区.cfg");
    if (!e || !e->data || e->size == 0) return;
    const char *p = (const char *)e->data;
    u64 n = e->size;
    if (n > 16) n = 16;
    int sign = 1, v = 0, got = 0;
    for (u64 i = 0; i < n; i++) {
        char c = p[i];
        if (c == '-') { if (!got) sign = -1; else break; }
        else if (c == '+') { /* 忽略 */ }
        else if (c >= '0' && c <= '9') { v = v * 10 + (c - '0'); got = 1; }
        else if (got) break;
        if (v > 14) { v = 14; break; }
    }
    if (!got) return;
    g_tz_hour = sign * v;
    /* 注意: 内核 printk 不支持 %+d 之类的 flag, 正负号手工拼 */
    if (g_tz_hour < 0) printk("[wp] 时区偏移 -%d 小时 (/etc/时区.cfg)\n", -g_tz_hour);
    else               printk("[wp] 时区偏移 +%d 小时 (/etc/时区.cfg)\n", g_tz_hour);
}

/* ---- YCbCr 平面 -> g_wp_rgb (0x00RRGGBB), 最近邻上采样 ---- */
static void wp_build_rgb(void) {
    u32 sh = g_wp_hmax ? g_wp_hmax : 1;
    u32 sv = g_wp_vmax ? g_wp_vmax : 1;
    for (u32 y = 0; y < g_wp_h; y++) {
        const u8 *yr  = g_wp_y  + (u64)y * g_wp_ystride;
        const u8 *cbr = g_wp_cb + (u64)(y / sv) * g_wp_cstride;
        const u8 *crr = g_wp_cr + (u64)(y / sv) * g_wp_cstride;
        u32 *dst = g_wp_rgb + (u64)y * g_wp_w;
        for (u32 x = 0; x < g_wp_w; x++) {
            s32 Y  = (s32)yr[x];
            s32 cb = (s32)cbr[x / sh] - 128;
            s32 cr = (s32)crr[x / sh] - 128;
            /* BT.601, Q12 定点 (同 anim.c) */
            s32 r = Y + ((5743 * cr + 2048) >> 12);
            s32 g = Y - ((1410 * cb + 2925 * cr + 2048) >> 12);
            s32 b = Y + ((7256 * cb + 2048) >> 12);
            r = r < 0 ? 0 : (r > 255 ? 255 : r);
            g = g < 0 ? 0 : (g > 255 ? 255 : g);
            b = b < 0 ? 0 : (b > 255 ? 255 : b);
            dst[x] = ((u32)r << 16) | ((u32)g << 8) | (u32)b;
        }
    }
}

int wp_init(const char *ramfs_path) {
    g_wp_ok = 0;
    g_wp_w = g_wp_h = 0;

    wp_load_tz();

    if (!ramfs_path) { printk("[wp] 壁纸路径为空\n"); return -1; }

    const ramfs_entry_t *e = ramfs_lookup(ramfs_path);
    if (!e || !e->data || e->size == 0) {
        printk("[wp] 壁纸缺失: %s\n", ramfs_path);
        return -1;
    }

    /* 显式清零 (freestanding: 不用 memset, 防 gcc 展开成 memset 调用) */
    jpeg_info_t info;
    for (u32 i = 0; i < sizeof(info); i++) ((u8 *)&info)[i] = 0;

    u64 t0 = proc_tick_total();
    int rc = jpeg_decode(e->data, (u32)e->size,
                         g_wp_y, g_wp_cb, g_wp_cr, &info);
    u64 t1 = proc_tick_total();
    if (rc < 0) {
        printk("[wp] 解码失败 rc=%d (%s)\n", rc, ramfs_path);
        return -1;
    }

    g_wp_w      = info.w;
    g_wp_h      = info.h;
    g_wp_hmax   = info.hmax ? info.hmax : 1;
    g_wp_vmax   = info.vmax ? info.vmax : 1;
    g_wp_ystride = info.ystride;
    g_wp_cstride = info.cstride;
    g_wp_cheight = info.cheight;

    /* 防御: 图像尺寸不得超过平面容量 (jpeg_decode 已按 MCU 网格校验,
     * 这里再按像素钳一次, 保证 wp_build_rgb 不越界写 g_wp_rgb) */
    if (g_wp_w > (u32)JPEG_MAX_W) g_wp_w = (u32)JPEG_MAX_W;
    if (g_wp_h > (u32)JPEG_MAX_H) g_wp_h = (u32)JPEG_MAX_H;
    if (g_wp_w == 0 || g_wp_h == 0) {
        printk("[wp] 尺寸非法\n");
        return -1;
    }

    wp_build_rgb();
    g_wp_ok = 1;
    printk("[wp] 壁纸就绪 %ux%u hmax=%u vmax=%u 文件=%uB 解码=%u tick\n",
           g_wp_w, g_wp_h, g_wp_hmax, g_wp_vmax,
           (u32)e->size, (u32)(t1 - t0));
    return 0;
}

void wp_blit(void) {
    if (!g_wp_ok) { fb_clear(0x101010); return; }

    int sw = fb_width(), sh = fb_height();
    if (sw <= 0 || sh <= 0) { fb_clear(0x101010); return; }

    /* 先铺黑底: 图比屏小时留出黑边, 同时清掉上一帧残影 */
    fb_clear(0x101010);

    /* 居中: 图比屏大则裁中间, 比屏小则居中留黑边 */
    int sx = 0, sy = 0;
    int cw = (int)g_wp_w, ch = (int)g_wp_h;
    if (cw > sw) { sx = (cw - sw) / 2; cw = sw; }
    if (ch > sh) { sy = (ch - sh) / 2; ch = sh; }
    int dx = (sw - cw) / 2;
    int dy = (sh - ch) / 2;
    if (cw <= 0 || ch <= 0) return;

    if (sx == 0 && cw == (int)g_wp_w) {
        /* 整行连续: 一次 blit */
        fb_blit_rgb32(dx, dy, g_wp_rgb, cw, ch);
    } else {
        /* 裁了左右: 逐行 blit (源行距 = g_wp_w) */
        for (int r = 0; r < ch; r++)
            fb_blit_rgb32(dx, dy + r,
                          g_wp_rgb + (u64)(sy + r) * g_wp_w + (u64)sx,
                          cw, 1);
    }
}

/* ---- 时钟 ---- */
static void wp_2dig(char *out, int v) {
    if (v < 0) v = 0;
    out[0] = (char)('0' + (v / 10) % 10);
    out[1] = (char)('0' + (v % 10));
}

/* 10-17: 导出时区 (任务栏/锁屏两处时钟同源) */
int wp_tz_hour(void) { return g_tz_hour; }

void wp_draw_clock(void) {
    if (fb_width() <= 0 || fb_height() <= 0) return;

    rtc_time_t t;
    rtc_read(&t);

    int hour = t.hour + g_tz_hour;
    int day  = t.day;
    int mon  = t.mon;
    int year = t.year;

    /* 跨日进位 (负偏移回退同理); 月末按 31 天近似, 月份 clamp 防越界 */
    while (hour >= 24) { hour -= 24; day++; }
    while (hour < 0)   { hour += 24; day--; }
    if (day > 31) { day -= 31; mon++; if (mon > 12) { mon = 1;  year++; } }
    if (day < 1)  { day += 31; mon--; if (mon < 1)  { mon = 12; year--; } }
    if (mon < 1)  mon = 1;
    if (mon > 12) mon = 12;
    if (year < 1970) year = 1970;
    if (year > 9999) year = 9999;

    char hhmm[8];
    wp_2dig(hhmm + 0, hour);
    hhmm[2] = ':';
    wp_2dig(hhmm + 3, t.min);
    hhmm[5] = 0;

    /* 日期用 YYYY-MM-DD: 纯 ASCII 字形 (年月日 三个汉字在部分字库/字号下
     * 未必有覆盖, 不冒险) */
    char date[16];
    int i = 0;
    int y4 = year;
    date[i++] = (char)('0' + (y4 / 1000) % 10);
    date[i++] = (char)('0' + (y4 / 100) % 10);
    date[i++] = (char)('0' + (y4 / 10) % 10);
    date[i++] = (char)('0' + (y4 % 10));
    date[i++] = '-';
    wp_2dig(date + i, mon); i += 2;
    date[i++] = '-';
    wp_2dig(date + i, day); i += 2;
    date[i] = 0;

    int px = 48;
    int cy = fb_height() / 2 - 200;
    if (cy < 8) cy = 8;

    int w1 = font_text_width_sz(hhmm, px);
    int x1 = (fb_width() - w1) / 2;
    if (x1 < 0) x1 = 0;
    /* 照片上白字看不清 -> 用带阴影版本 (font.c 8.15 专为壁纸上白字加的) */
    font_draw_text_shadow(x1, cy, hhmm, 0xFFFFFF, 0x000000, px);

    int dy2 = cy + font_line_height(px) + 8;
    int w2 = font_text_width_sz(date, 16);
    int x2 = (fb_width() - w2) / 2;
    if (x2 < 0) x2 = 0;
    font_draw_text_shadow(x2, dy2, date, 0xD8E4F0, 0x000000, 16);
}
