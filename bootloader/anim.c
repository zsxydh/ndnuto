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
 * GRND Bootloader - 开机动画播放器实现 (8.22)
 *
 * 素材: 113 帧 1024x576 baseline JPEG (4:2:0), USTAR tar 打包,
 *       帧名 frame_00000000.jpg 起字典序 = 播放序 (无索引依赖)。
 * 平面: 静态 BSS 预留 1024x576 网格 (Y 576KB + Cb/Cr 各 144KB)。
 * ============================================================ */
#include "anim.h"
#include "bootloader_internal.h"
#include "jpeg.h"

/* ---- 采样平面 (按素材最大网格 1024x576 / 420 预留) ---- */
#define ANIM_MAX_Y   (1024u * 576u)
#define ANIM_MAX_C   (512u * 288u)
static u8 g_yp[ANIM_MAX_Y];
static u8 g_cbp[ANIM_MAX_C];
static u8 g_crp[ANIM_MAX_C];

/* ---- UEFI Stall (BootServices 表; 与 internal.h 实测偏移组同源,
 *      EBS=0xE8 (标准0xD0+0x18) => Stall=0xE0+0x18=0xF8) ---- */
typedef void (__attribute__((ms_abi)) *stall_fn)(u64 us);
static void anim_stall(u64 us) {
    u64 *bs = (u64 *)boot_ptr;
    if (!bs) return;
    stall_fn s = (stall_fn)bs[0xF8 / 8];
    s(us);
}

/* tar 头 12 字节八进制尺寸 */
static u64 tar_octs(const u8 *p) {
    u64 v = 0;
    for (int i = 0; i < 12 && p[i] && p[i] != ' '; i++) {
        if (p[i] < '0' || p[i] > '7') return 0;
        v = v * 8 + (u64)(p[i] - '0');
    }
    return v;
}

/* 帧名以 ".jpg" 结尾 (大小写不敏感) */
static int name_is_jpg(const u8 *name) {
    u32 i = 0;
    while (name[i] && i < 100) i++;
    if (i < 5) return 0;
    const u8 *e = name + i - 4;
    return (e[0] == '.' && (e[1] | 32) == 'j' && (e[2] | 32) == 'p' && (e[3] | 32) == 'g');
}

/* 解码平面 -> 居中 blit 到 GOP (逐像素 YCbCr->RGB + 最近邻上采样)
 * BT.601: R = Y+1.402Cr; G = Y-0.344Cb-0.714Cr; B = Y+1.772Cb (Q12) */
static void anim_blit(u8 *fb, u32 fbw, u32 fbh, u32 pitch, u32 bgr,
                      const jpeg_info_t *ji) {
    u32 offx = fbw > ji->w ? (fbw - ji->w) / 2 : 0;
    u32 offy = fbh > ji->h ? (fbh - ji->h) / 2 : 0;
    s32 sh = (s32)ji->hmax, sv = (s32)ji->vmax;   /* 采样步进 (1 或 2) */

    for (u32 y = 0; y < ji->h; y++) {
        if (offy + y >= fbh) break;
        u8 *dst = fb + (u64)(offy + y) * pitch + (u64)offx * 4;
        const u8 *yr = g_yp + (u64)y * ji->ystride;
        const u8 *cbr = g_cbp + (u64)(y / sv) * ji->cstride;
        const u8 *crr = g_crp + (u64)(y / sv) * ji->cstride;
        u32 xmax = fbw > offx + ji->w ? ji->w : fbw - offx;
        for (u32 x = 0; x < xmax; x++) {
            s32 Y = yr[x];
            s32 cb = (s32)cbr[x / sh] - 128;
            s32 cr = (s32)crr[x / sh] - 128;
            s32 r = Y + ((5743 * cr + 2048) >> 12);
            s32 g = Y - ((1410 * cb + 2925 * cr + 2048) >> 12);
            s32 b = Y + ((7256 * cb + 2048) >> 12);
            r = r < 0 ? 0 : (r > 255 ? 255 : r);
            g = g < 0 ? 0 : (g > 255 ? 255 : g);
            b = b < 0 ? 0 : (b > 255 ? 255 : b);
            u8 *p = dst + (u64)x * 4;
            if (bgr) { p[0] = (u8)b; p[1] = (u8)g; p[2] = (u8)r; p[3] = 0xFF; }
            else     { p[0] = (u8)r; p[1] = (u8)g; p[2] = (u8)b; p[3] = 0xFF; }
        }
    }
}

void anim_play(u8 *fb, u32 fbw, u32 fbh, u32 pitch, u32 bgr) {
    u8 *tar;
    u64 sz;

    /* 发布版 ISO 带 \boot\anim.tar; 开发版没有 -> 秒过 */
    if (loader_read_file_inplace("\\boot\\anim.tar", &tar, &sz)) {
        dprintln("[anim] no anim.tar (dev build), skip");
        return;
    }
    dprint("[anim] anim.tar: "); dprint_dec(sz); dprintln(" B");

    u64 off = 0;
    u32 frames = 0, errs = 0;
    while (off + 512 <= sz) {
        const u8 *hdr = tar + off;
        if (hdr[0] == 0) break;                        /* 结尾零块 */
        u64 fsz = tar_octs(hdr + 124);
        off += 512;
        if (hdr[156] == '0' && fsz > 0 && fsz <= 1024u * 1024u && name_is_jpg(hdr)) {
            jpeg_info_t ji;
            int rc = jpeg_decode(tar + off, (u32)fsz, g_yp, g_cbp, g_crp, &ji);
            if (rc == 0) {
                anim_blit(fb, fbw, fbh, pitch, bgr, &ji);
                frames++;
            } else {
                errs++;
                if (errs <= 3) {
                    dprint("[anim] frame "); dprint_dec(frames);
                    dprint(" decode err="); dprint_dec((u64)rc); dnl();
                }
            }
            anim_stall(30000);                         /* ~30fps 上限 (解码另计) */
        }
        off += (fsz + 511) & ~511ULL;
    }
    dprint("[anim] done: "); dprint_dec(frames);
    dprint(" frames"); if (errs) { dprint(" ("); dprint_dec(errs); dprint(" err)"); }
    dnl();
}
