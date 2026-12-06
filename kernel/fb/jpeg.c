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
 * GRND Bootloader - baseline JPEG 解码器实现 (8.22 开机动画)
 *
 * 解码链: marker 扫描(DQT/DHT/SOF/SOS/DRI) -> 熵解码(直流差分 +
 * 交流游程, huffman 规范码逐位匹配) -> 反量化(之字序->自然序) ->
 * 整型 IDCT (Q12 余弦表两 pass 分离变换, DC 校验 V/8+128 精确) ->
 * 写入采样平面。
 *
 * 设计约束: freestanding 无 libc —— 不用局部聚合零初始化
 * (防 gcc -O2 展开 memset 调用), 数组清零全部显式循环。
 * 数学: 2D IDCT s = 1/4*C(u)C(v)*S*cos*cos;
 *   COS 表 Q12 含 C(v)/sqrt(2); pass1 移位 12, pass2 移位 14。
 * ============================================================ */
#include "jpeg.h"

/* ---- 常量表 (Python 生成, 规范校验通过) ---- */

/* 之字序 k -> 自然序索引 (规范 A.6 全 64 项核对一致) */
static const u8 ZAG[64] = {
     0, 1, 8,16, 9, 2, 3,10,
    17,24,32,25,18,11, 4, 5,
    12,19,26,33,40,48,41,34,
    27,20,13, 6, 7,14,21,28,
    35,42,49,56,57,50,43,36,
    29,22,15,23,30,37,44,51,
    58,59,52,45,38,31,39,46,
    53,60,61,54,47,55,62,63,
};

/* Q12 余弦表, C(v) 并入 (C(0)=1/sqrt(2)); 两 pass 共用
 * 纯 DC 校验: V=64 -> 输出 136 = 64/8+128 精确命中 */
static const s32 COS[8][8] = {
    { 2896, 2896, 2896, 2896, 2896, 2896, 2896, 2896},
    { 4017, 3406, 2276,  799, -799,-2276,-3406,-4017},
    { 3784, 1567,-1567,-3784,-3784,-1567, 1567, 3784},
    { 3406, -799,-4017,-2276, 2276, 4017,  799,-3406},
    { 2896,-2896,-2896, 2896, 2896,-2896,-2896, 2896},
    { 2276,-4017,  799, 3406,-3406, -799, 4017,-2276},
    { 1567,-3784, 3784,-1567,-1567, 3784,-3784, 1567},
    {  799,-2276, 3406,-4017, 4017,-3406, 2276, -799},
};

/* ---- 解码器状态 (单线程单帧, 全部经 jd_t 传递) ---- */
typedef struct {
    const u8 *buf;          /* JPEG 数据 */
    u32 len;                /* 总长 */
    u32 pos;                /* 熵流读取位置 (marker 解析后指向 SOS 段尾) */

    /* 位读取器 */
    u32 bitbuf;
    int bitcnt;
    int eoi;                /* 熵流已遇 marker 终止, 余位补 0 */

    /* 分量 */
    int nc;                               /* 分量数 (3) */
    struct { u8 id, h, v, tq, td, ta; } comp[3];
    int hmax, vmax;
    u32 mcux, mcuy;

    s32 pred[3];             /* DC 差分预测 */
    u32 dri;                 /* restart 间隔 (0=无) */

    u16 qtab[4][64];         /* 量化表 (自然序) */
    struct {
        u8 bits[17];         /* 每码长码字数 (1..16) */
        u8 vals[256];
        s32 mincode[17], maxcode[17], valptr[17];
    } huff_dc[4], huff_ac[4];
} jd_t;

/* 全局状态: mingw 对 >4KB 局部结构体会插入 __chkstk_ms 栈探测
 * (bootloader -nostdlib 无 libgcc); 单线程单帧, static 化即避开 */
static jd_t g_jd;

/* ---- 位读取 ---- */

/* 取 1 位; EOI 后补 0。遇 FF: FF00=字面 FF / RSTn=吃标记+清 DC 预测 /
 * 其他 marker=熵流结束 */
static int jbit(jd_t *j) {
    if (j->bitcnt == 0) {
        while (1) {
            if (j->pos >= j->len) { j->eoi = 1; return 0; }
            u8 c = j->buf[j->pos];
            if (c != 0xFF) { j->pos++; j->bitbuf = c; j->bitcnt = 8; break; }
            u8 n = (j->pos + 1 < j->len) ? j->buf[j->pos + 1] : 0xD9;
            if (n == 0x00) { j->pos += 2; j->bitbuf = 0xFF; j->bitcnt = 8; break; }
            if (n >= 0xD0 && n <= 0xD7) {
                j->pos += 2;
                j->pred[0] = j->pred[1] = j->pred[2] = 0;
                continue;                 /* 吃掉 RST, 取下一字节 */
            }
            j->eoi = 1;
            return 0;
        }
    }
    j->bitcnt--;
    return (j->bitbuf >> j->bitcnt) & 1;
}

/* 读 s 位 (s <= 15) 原值 */
static int jgetn(jd_t *j, int s) {
    int v = 0;
    while (s--) v = (v << 1) | jbit(j);
    return v;
}

/* huffman 表构建 (规范码: 逐位匹配法, jpeg-6b 同构) */
static void huff_build(u8 *bits, const u8 *vals,
                       s32 *mincode, s32 *maxcode, s32 *valptr) {
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        mincode[l] = code;
        code += bits[l];
        maxcode[l] = code - 1;   /* bits[l]==0 时 maxcode<mincode 拒绝 */
        valptr[l] = k;
        k += bits[l];
        code <<= 1;
    }
}

static int huff_decode(jd_t *j, u8 *bits, const u8 *vals,
                       s32 *mincode, s32 *maxcode, s32 *valptr) {
    int code = jbit(j);
    for (int l = 1; l <= 16; l++) {
        if (code <= maxcode[l])
            return vals[valptr[l] + code - mincode[l]];
        code = (code << 1) | jbit(j);
    }
    return 0;                     /* 损坏: 按零处理 */
}

/* 交流幅值扩展: 高位补符号 */
static int jextend(jd_t *j, int s) {
    int v = jgetn(j, s);
    if (v < (1 << (s - 1)))
        v += (-1 << s) + 1;
    return v;
}

/* ---- 整型 IDCT: 系数 blk[64] (自然序) -> dst 8x8 像素 ---- */
static void idct8x8(const s32 *blk, u8 *dst, u32 stride) {
    s32 tmp[64];
    /* pass1 (行, 频率 u -> 空间 x); s64 累加防最坏溢出 */
    for (int v = 0; v < 8; v++) {
        const s32 *row = blk + v * 8;
        s32 *out = tmp + v * 8;
        for (int x = 0; x < 8; x++) {
            s64 a = 0;
            for (int u = 0; u < 8; u++)
                a += (s64)COS[u][x] * row[u];
            out[x] = (s32)((a + 2048) >> 12);
        }
    }
    /* pass2 (列, 频率 v -> 空间 y) + 平移 128 + 饱和 */
    for (int y = 0; y < 8; y++) {
        u8 *drow = dst + (u32)y * stride;
        for (int x = 0; x < 8; x++) {
            s64 a = 0;
            for (int v = 0; v < 8; v++)
                a += (s64)COS[v][y] * tmp[v * 8 + x];
            s32 s = (s32)((a + 8192) >> 14) + 128;
            drow[x] = (u8)(s < 0 ? 0 : (s > 255 ? 255 : s));
        }
    }
}

/* ---- 单块熵解码: 反量化按自然序写 blk ---- */
static void decode_block(jd_t *j, int dc_slot, int ac_slot, const u16 *qt,
                          s32 *predv, s32 *blk) {
    for (int i = 0; i < 64; i++) blk[i] = 0;

    int t = huff_decode(j, j->huff_dc[dc_slot].bits, j->huff_dc[dc_slot].vals,
                        j->huff_dc[dc_slot].mincode, j->huff_dc[dc_slot].maxcode,
                        j->huff_dc[dc_slot].valptr);
    *predv += t ? jextend(j, t) : 0;
    blk[0] = *predv * qt[0];

    int k = 1;
    while (k < 64) {
        int rs = huff_decode(j, j->huff_ac[ac_slot].bits, j->huff_ac[ac_slot].vals,
                             j->huff_ac[ac_slot].mincode, j->huff_ac[ac_slot].maxcode,
                             j->huff_ac[ac_slot].valptr);
        int r = rs >> 4, s = rs & 15;
        if (s == 0) {
            if (r == 15) { k += 16; continue; }   /* ZRL */
            break;                                 /* EOB */
        }
        k += r;
        if (k > 63) break;                         /* 损坏防御 */
        int zz = ZAG[k];
        blk[zz] = jextend(j, s) * (s32)qt[zz];
        k++;
    }
}

/* ---- marker 解析 ---- */

static u16 seg16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }

static int parse_dqt(jd_t *j, const u8 *p, u32 datalen) {
    while (datalen >= 1) {
        u8 pq = p[0] >> 4, tq = p[0] & 15;
        p++; datalen--;
        if (tq > 3) return -1;
        if (pq) {                       /* 16-bit 精度 */
            if (datalen < 128) return -2;
            for (int i = 0; i < 64; i++)
                j->qtab[tq][ZAG[i]] = seg16(p + i * 2);
            p += 128; datalen -= 128;
        } else {                        /* 8-bit 精度 */
            if (datalen < 64) return -2;
            for (int i = 0; i < 64; i++)
                j->qtab[tq][ZAG[i]] = p[i];
            p += 64; datalen -= 64;
        }
    }
    return 0;
}

static int parse_dht(jd_t *j, const u8 *p, u32 seglen) {
    u32 left = seglen;
    while (left >= 17) {
        u8 tc = p[0] >> 4, th = p[0] & 15;
        if (th > 3 || tc > 1) return -1;
        u8 *bits;
        u8 *vals;
        s32 *mincode, *maxcode, *valptr;
        if (tc == 0) {
            bits = j->huff_dc[th].bits; vals = j->huff_dc[th].vals;
            mincode = j->huff_dc[th].mincode;
            maxcode = j->huff_dc[th].maxcode; valptr = j->huff_dc[th].valptr;
        } else {
            bits = j->huff_ac[th].bits; vals = j->huff_ac[th].vals;
            mincode = j->huff_ac[th].mincode;
            maxcode = j->huff_ac[th].maxcode; valptr = j->huff_ac[th].valptr;
        }
        int total = 0;
        for (int l = 1; l <= 16; l++) { bits[l] = p[l]; total += p[l]; }
        if (total > 256 || left < (u32)(17 + total)) return -1;
        for (int i = 0; i < total; i++) vals[i] = p[17 + i];
        huff_build(bits, vals, mincode, maxcode, valptr);
        p += 17 + total;
        left -= 17 + total;
    }
    return 0;
}

/* ---- 主入口 ---- */
int jpeg_decode(const u8 *jpg, u32 len,
                u8 *y_plane, u8 *cb_plane, u8 *cr_plane,
                jpeg_info_t *info) {
    if (!jpg || len < 4 || jpg[0] != 0xFF || jpg[1] != 0xD8)
        return -3;

    jd_t *j = &g_jd;
    for (u32 i = 0; i < sizeof(*j); i++) ((u8 *)j)[i] = 0;
    j->buf = jpg;
    j->len = len;
    j->nc = 0;

    /* 1. marker 扫描: 处理 DQT/DHT/SOF/DRI, 到 SOS 停 (熵流起点) */
    u32 p = 2;
    int sof_ok = 0, sos_seen = 0;
    u32 entropy_off = 0;
    while (p + 4 <= len) {
        if (jpg[p] != 0xFF) { p++; continue; }
        u8 m = jpg[p + 1];
        if (m == 0xFF) { p++; continue; }                        /* 填充 */
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { p += 2; continue; }
        if (m == 0xD9) break;                                    /* EOI */
        u32 seglen = seg16(jpg + p + 2);
        if (p + 2 + seglen > len || seglen < 2) return -2;
        const u8 *sp = jpg + p + 4;                              /* 段数据 */
        u32 datalen = seglen - 2;
        if (m == 0xC0 || m == 0xC1) {                            /* SOF0/1 baseline */
            if (datalen < 6 + 3 * 3) return -2;
            u8 prec = sp[0];
            if (prec != 8) return -1;                            /* 仅 8-bit */
            info->h = seg16(sp + 1);
            info->w = seg16(sp + 3);
            j->nc = sp[5];
            if (j->nc != 3) return -1;                           /* 仅 3 分量 */
            int hm = 1, vm = 1;
            for (int c = 0; c < 3; c++) {
                const u8 *cp = sp + 6 + c * 3;
                j->comp[c].id = cp[0];
                j->comp[c].h = cp[1] >> 4;
                j->comp[c].v = cp[1] & 15;
                j->comp[c].tq = cp[2];
                /* 10-16: qtab 只有 [4][64], tq 未校验会越界读进 huff_dc */
                if (j->comp[c].tq > 3) return -1;
                if (j->comp[c].h < 1 || j->comp[c].h > 2 ||
                    j->comp[c].v < 1 || j->comp[c].v > 2) return -1;
                if (j->comp[c].h > hm) hm = j->comp[c].h;
                if (j->comp[c].v > vm) vm = j->comp[c].v;
            }
            j->hmax = hm; j->vmax = vm;
            info->mcux = (info->w + hm * 8 - 1) / (hm * 8);
            info->mcuy = (info->h + vm * 8 - 1) / (vm * 8);
            info->hmax = hm; info->vmax = vm;
            sof_ok = 1;
        } else if (m == 0xDB) {                                  /* DQT */
            if (parse_dqt(j, sp, datalen)) return -2;
        } else if (m == 0xC4) {                                  /* DHT */
            if (parse_dht(j, sp, datalen)) return -2;
        } else if (m == 0xDD) {                                  /* DRI */
            if (datalen >= 2) j->dri = seg16(sp);
        } else if (m == 0xDA) {                                  /* SOS */
            if (!sof_ok) return -2;
            if (datalen < 1 + 2 * 3 + 3) return -2;
            u8 ns = sp[0];
            if (ns != 3) return -1;                              /* baseline 单扫描全分量 */
            for (int s = 0; s < 3; s++) {
                u8 cs = sp[1 + s * 2], tab = sp[2 + s * 2];
                for (int c = 0; c < 3; c++)
                    if (j->comp[c].id == cs) {
                        /* 10-16: huff_dc/huff_ac 只有 4 项; td/ta 取值 0..15
                         * (来自文件 Td/Ta 半字节), 不校验会越过 g_jd 尾部读 */
                        u8 td = tab >> 4, ta = tab & 15;
                        if (td > 3 || ta > 3) return -1;
                        j->comp[c].td = td;
                        j->comp[c].ta = ta;
                        break;
                    }
            }
            sos_seen = 1;
            entropy_off = p + 2 + seglen;                        /* 熵流起点 */
            break;
        }
        /* APPn/COM/其余: 跳过 */
        p += 2 + seglen;
    }
    if (!sof_ok || !sos_seen) return -2;

    /* 2. 平面几何 + 校验容量上限 (调用方静态平面按 1024x576 grid 预留) */
    info->ystride = info->mcux * j->hmax * 8;
    info->cstride = info->mcux * j->comp[1].h * 8;
    info->cheight = info->mcuy * j->comp[1].v * 8;
    /* 上限由 jpeg.h 的 JPEG_CAP_Y / JPEG_CAP_C 定义 (内核锁屏壁纸 1024x768)。
     * 色度按 4:2:2 最坏情况预留: (W/2) * H —— 素材 lockscreen.jpg 就是 4:2:2,
     * 色度垂直是满高 (768), 不是 4:2:0 的半高 (384)。 */
    if (info->ystride * (u64)(info->mcuy * j->vmax * 8) > (u64)JPEG_CAP_Y)
        return -1;                          /* 超出预留平面 (锁屏壁纸 1024x768) */
    if (info->cstride * (u64)info->cheight > (u64)JPEG_CAP_C)
        return -1;

    /* 3. 熵解码主循环: 逐 MCU 逐分量逐块 */
    j->pos = entropy_off;
    u32 ystride = info->ystride, cstride = info->cstride;
    for (u32 my = 0; my < info->mcuy; my++) {
        for (u32 mx = 0; mx < info->mcux; mx++) {
            for (int c = 0; c < 3; c++) {
                u8 *plane = c == 0 ? y_plane : (c == 1 ? cb_plane : cr_plane);
                u32 stride = c == 0 ? ystride : cstride;
                for (u8 by = 0; by < j->comp[c].v; by++) {
                    for (u8 bx = 0; bx < j->comp[c].h; bx++) {
                        s32 blk[64];
                        u32 gx = mx * j->comp[c].h + bx;
                        u32 gy = my * j->comp[c].v + by;
                        u8 *dst = plane + (u64)(gy * 8) * stride + gx * 8;
                        decode_block(j, j->comp[c].td, j->comp[c].ta,
                                     j->qtab[j->comp[c].tq],
                                     &j->pred[c], blk);
                        idct8x8(blk, dst, stride);
                        if (j->eoi) break;   /* EOI: 尾部残块按已解内容输出 */
                    }
                    if (j->eoi) break;
                }
                if (j->eoi) break;
            }
            if (j->eoi) break;
        }
        if (j->eoi) break;
    }
    return 0;
}
