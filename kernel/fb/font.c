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
 * GRND Kernel - TTF 矢量字体引擎 (阶段 7)
 *
 * 解析 TTF/TTC 字体: head/maxp/cmap(4+12)/loca/glyf/hmtx(+hhea)。
 * 光栅化: 轮廓提取(含 composite 递归) -> 扫描线非零绕数填充 +
 *         4 次垂直子采样抗锯齿 -> 8bit alpha -> 与帧缓冲混合。
 * 字形缓存: direct-mapped by (gid,px), 内核 BSS ~1.6MB。
 *
 * 访问: g_font 为 initramfs 内字体原始物理指针, 调用点均在内核 CR3
 * (kmain 身份映射 / SYS_win_poll 切内核 CR3), 0-4GB 覆盖, 直访即可。
 * ============================================================ */
#include "font.h"
#include "../fs/ramfs.h"
#include "../lib/string.h"
#include "../lib/print.h"
#include "fb.h"

/* ---- 大端读取 ---- */
static u16 be16(const u8 *p){ return (u16)(((u32)p[0]<<8)|p[1]); }
static u32 be32(const u8 *p){ return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3]; }
static int be16s(const u8 *p){ return (int)(short)be16(p); }

/* ---- 字体全局 (font_init 填充) ---- */
static const u8 *g_font = 0;       /* 字体数据基址 (initramfs 内, 原始物理指针) */
static u32 g_font_size = 0;
static int g_ok = 0;
static u16 g_upem;                 /* unitsPerEm */
static u16 g_nglyphs;
static u16 g_nhmtx;
static int g_asc, g_desc, g_lgap;  /* hhea ascender/descender/lineGap (字体单位) */
static int g_loc_long;             /* indexToLocFormat: 0=short,1=long */

static u32 o_head, o_maxp, o_cmap, o_loca, o_glyf, o_hmtx, o_hhea;
static u32 l_loca, l_glyf;

/* cmap: 选定的子表 */
static u32 o_cmap_sub = 0;         /* 子表在字体中的绝对偏移 */
static int g_cmap_fmt = 0;         /* 4 或 12 */
static u32 g_cmap_n = 0;           /* format12: nGroups; format4: segCount */

/* ---- 表目录查找 ---- */
static int find_table(u32 base, const char *tag, u32 *out_off, u32 *out_len) {
    const u8 *sf = g_font + base;
    u16 ntab = be16(sf + 4);
    for (u16 i = 0; i < ntab; i++) {
        const u8 *e = sf + 12 + (u32)i * 16;   /* sfnt 头 12 字节 */
        if (e[0]==(u8)tag[0] && e[1]==(u8)tag[1] && e[2]==(u8)tag[2] && e[3]==(u8)tag[3]) {
            *out_off = be32(e + 8);   /* 表偏移: 从文件起始算 (TTC 里是绝对偏移, 非 face 相对) */
            if (out_len) *out_len = be32(e + 12);
            return 1;
        }
    }
    return 0;
}

int font_init(void) {
    g_ok = 0; g_font = 0;
    const ramfs_entry_t *f = ramfs_lookup("/boot/font.ttf");
    if (!f) { printk("[font] WARN: /boot/font.ttf not found, fallback hzk16\n"); return -1; }
    g_font = f->data;
    g_font_size = (u32)f->size;
    if (g_font_size < 16) return -1;

    /* TTC 集合? 'ttcf' -> 取 face 0 偏移 */
    u32 base = 0;
    if (g_font[0]=='t' && g_font[1]=='t' && g_font[2]=='c' && g_font[3]=='f') {
        u32 numf = be32(g_font + 8);
        if (numf == 0) return -1;
        base = be32(g_font + 12);   /* 第 1 个字体的表目录偏移 */
    }
    /* 校验 sfnt 魔数 (00 01 00 00 / 'true' / 'OTTO') */
    {
        u32 m = be32(g_font + base);
        if (m != 0x00010000u && m != 0x74727565u && m != 0x4F54544Fu) {
            printk("[font] WARN: bad sfnt magic %x, fallback\n", m); return -1;
        }
    }
    if (!find_table(base, "head", &o_head, 0) ||
        !find_table(base, "maxp", &o_maxp, 0) ||
        !find_table(base, "cmap", &o_cmap, 0) ||
        !find_table(base, "loca", &o_loca, &l_loca) ||
        !find_table(base, "glyf", &o_glyf, &l_glyf) ||
        !find_table(base, "hmtx", &o_hmtx, 0) ||
        !find_table(base, "hhea", &o_hhea, 0)) {
        printk("[font] WARN: missing required table, fallback\n"); return -1;
    }
    g_upem   = be16(g_font + o_head + 18);
    g_loc_long = be16(g_font + o_head + 50);   /* int16, 0/1 */
    g_nglyphs = be16(g_font + o_maxp + 4);
    g_nhmtx  = be16(g_font + o_hhea + 34);
    g_asc  = be16s(g_font + o_hhea + 4);
    g_desc = be16s(g_font + o_hhea + 6);
    g_lgap = be16s(g_font + o_hhea + 8);
    if (g_upem == 0) g_upem = 1000;

    /* cmap: 找 (3,10)->fmt12 优先, (3,1)->fmt4 次之, (0,*) 兜底 */
    {
        u16 nsub = be16(g_font + o_cmap + 2);
        u32 best4 = 0, best12 = 0;
        for (u16 i = 0; i < nsub; i++) {
            const u8 *r = g_font + o_cmap + 4 + (u32)i * 8;
            u16 plat = be16(r), enc = be16(r+2);
            u32 off = be32(r+4);
            u32 sub = o_cmap + off;
            if (sub + 2 > g_font_size) continue;
            u16 fmt = be16(g_font + sub);
            if (fmt == 12 && (plat==3 && enc==10)) { best12 = sub; break; }
            if (fmt == 4 && (plat==3 && enc==1) && !best4) best4 = sub;
            if (fmt == 4 && (plat==0) && !best4) best4 = sub;
        }
        if (best12) {
            g_cmap_fmt = 12; o_cmap_sub = best12;
            g_cmap_n = be32(g_font + best12 + 12);   /* numGroups */
        } else if (best4) {
            g_cmap_fmt = 4; o_cmap_sub = best4;
            g_cmap_n = (u32)(be16(g_font + best4 + 6) / 2);  /* segCount */
        } else { printk("[font] WARN: no usable cmap subtable\n"); return -1; }
    }

    g_ok = 1;
    printk("[font] OK: upem=%u glyphs=%u hmtx=%u asc=%d cmap=fmt%d loca=%s\n",
           g_upem, g_nglyphs, g_nhmtx, g_asc, g_cmap_fmt,
           g_loc_long ? "long" : "short");
    return 0;
}

int font_ready(void) { return g_ok; }

/* ---- cmap 查询: codepoint -> gid ---- */
static u16 cmap_lookup(u32 cp) {
    if (!g_ok) return 0;
    if (g_cmap_fmt == 12) {
        u32 ng = g_cmap_n;
        const u8 *g = g_font + o_cmap_sub + 16;   /* groups[] */
        u32 lo = 0, hi = ng;
        while (lo < hi) {
            u32 mid = (lo + hi) / 2;
            const u8 *e = g + (u64)mid * 12;
            u32 s = be32(e), ee = be32(e+4), sg = be32(e+8);
            if (cp < s) hi = mid;
            else if (cp > ee) lo = mid + 1;
            else return (u16)(sg + (cp - s));
        }
        return 0;
    }
    /* format 4 */
    u32 seg = g_cmap_n;
    const u8 *endC  = g_font + o_cmap_sub + 14;
    const u8 *startC = endC + seg * 2 + 2;          /* +reservedPad */
    const u8 *delta  = startC + seg * 2;
    const u8 *rangeOff = delta + seg * 2;
    for (u32 i = 0; i < seg; i++) {
        u16 e = be16(endC + i*2);
        if (cp > e) continue;        /* 段按 endCode 升序 */
        u16 s = be16(startC + i*2);
        if (cp < s) break;
        u16 d = be16(delta + i*2);
        u16 ro = be16(rangeOff + i*2);
        if (ro == 0) return (u16)((cp + d) & 0xFFFF);
        /* glyphIdArray 寻址: &rangeOff[i] + ro + 2*(cp-s) */
        u32 addr = (u32)(rangeOff - g_font) + (u32)i*2 + (u32)ro + (u32)(cp - s)*2;
        u16 gid = be16(g_font + addr);
        if (gid == 0) return 0;
        return (u16)((gid + d) & 0xFFFF);
    }
    return 0;
}

/* ---- loca: gid -> glyf 内偏移 (及长度) ---- */
static u32 loca_off(u16 gid, u32 *len) {
    if (g_loc_long) {
        u32 a = o_loca + (u32)gid * 4;
        u32 b = o_loca + (u32)(gid + 1) * 4;
        u32 s = be32(g_font + a) * 1;
        u32 e = be32(g_font + b) * 1;
        *len = e - s; return o_glyf + s;
    }
    u32 a = o_loca + (u32)gid * 2;
    u32 b = o_loca + (u32)(gid + 1) * 2;
    u32 s = (u32)be16(g_font + a) * 2;
    u32 e = (u32)be16(g_font + b) * 2;
    *len = e - s; return o_glyf + s;
}

/* ---- hmtx: gid -> advance (字体单位) ---- */
static u16 hmtx_adv(u16 gid) {
    if (gid < g_nhmtx)
        return be16(g_font + o_hmtx + (u32)gid * 4);
    if (g_nhmtx > 0)
        return be16(g_font + o_hmtx + (u32)(g_nhmtx - 1) * 4);
    return g_upem;
}

/* ---- 轮廓提取 (写入全局缓冲) ----
 * 坐标用 double (字体单位, 含隐式中点的小数); g_on=1 在曲线点。
 * 复合字形递归展开到同一缓冲, 深度上限防环。 */
#define MAX_PTS 4096
#define MAX_CONT 256
static double g_x[MAX_PTS], g_y[MAX_PTS];
static int    g_on[MAX_PTS];
static int    g_npts;
static int    g_cend[MAX_CONT];
static int    g_ncont;
/* 当前字形 bbox (字体单位) */
static int g_bx_min, g_by_min, g_bx_max, g_by_max;

/* extract_simple 的大缓冲放文件级 static (内核栈仅 16KB, 不能放大数组) */
static u16  es_endp[256];
static u8   es_fl[4096];
static int  es_rx[4096];
static int  es_ry[4096];
static double es_cx[2048], es_cy[2048];
static int  es_co[2048];
static double es_nx[4096], es_ny[4096];
static int  es_no[4096];

static void outline_reset(void) { g_npts = 0; g_ncont = 0; }

/* 把一个简单字形的轮廓(展开隐式中点后)追加到全局缓冲 */
static void extract_simple(u32 gp, u32 glen, u16 gid) {
    if (glen < 12) return;     /* 空/退化字形 */
    const u8 *p = g_font + gp;
    int nc = be16s(p);         /* numberOfContours */
    if (nc < 0) return;        /* 复合, 不在此处理 */
    if (nc == 0) return;
    /* bbox */
    g_bx_min = be16s(p+2); g_by_min = be16s(p+4); g_bx_max = be16s(p+6); g_by_max = be16s(p+8);
    int q = 10;
    if (nc > 256) nc = 256;
    for (int i = 0; i < nc; i++) es_endp[i] = be16(p + q + i*2);
    q += nc * 2;
    int npts = (int)es_endp[nc-1] + 1;
    if (npts > 4096) return;   /* 超大字形保护: es_fl/es_rx/es_ry 上限 4096 */
    q += 2;   /* instructionLength */
    u16 ilen = be16(p + q - 2);
    q += ilen;
    /* flags (含 repeat) */
    int fi = 0;
    while (fi < npts && q < (int)glen) {
        u8 f = p[q++];
        es_fl[fi++] = f;
        if (f & 0x08) { if (q >= (int)glen) break; u8 rep = p[q++]; while (rep && fi < npts) { es_fl[fi++] = f; rep--; } }
    }
    /* x 坐标 */
    int x = 0;
    for (int i = 0; i < npts; i++) {
        if (es_fl[i] & 0x02) { u8 v = p[q++]; x += (es_fl[i] & 0x10) ? (int)v : -(int)v; }
        else if (!(es_fl[i] & 0x10)) { x += be16s(p + q); q += 2; }
        es_rx[i] = x;
    }
    /* y 坐标 */
    int y = 0;
    for (int i = 0; i < npts; i++) {
        if (es_fl[i] & 0x04) { u8 v = p[q++]; y += (es_fl[i] & 0x20) ? (int)v : -(int)v; }
        else if (!(es_fl[i] & 0x20)) { y += be16s(p + q); q += 2; }
        es_ry[i] = y;
    }
    /* 逐轮廓: 展开 off-curve 隐式中点, 追加到全局缓冲 */
    int start = 0;
    for (int c = 0; c < nc; c++) {
        int end = es_endp[c];
        int cnt = end - start + 1;
        if (cnt > 2048) cnt = 2048;
        for (int i = 0; i < cnt; i++) {
            es_cx[i] = (double)es_rx[start + i];
            es_cy[i] = (double)es_ry[start + i];
            es_co[i] = es_fl[start + i] & 1;
        }
        /* 简化展开: 构造新点列 (相邻 off-off 之间插中点) */
        int nn = 0;
        for (int i = 0; i < cnt; i++) {
            int j = (i + 1) % cnt;
            if (nn >= 4090) break;
            es_nx[nn] = es_cx[i]; es_ny[nn] = es_cy[i]; es_no[nn] = es_co[i]; nn++;
            if (!es_co[i] && !es_co[j]) {
                es_nx[nn] = (es_cx[i]+es_cx[j])*0.5; es_ny[nn] = (es_cy[i]+es_cy[j])*0.5; es_no[nn] = 1; nn++;
            }
        }
        /* 追加到全局 */
        for (int i = 0; i < nn && g_npts < MAX_PTS; i++) {
            g_x[g_npts] = es_nx[i]; g_y[g_npts] = es_ny[i]; g_on[g_npts] = es_no[i]; g_npts++;
        }
        if (g_ncont < MAX_CONT) g_cend[g_ncont++] = g_npts - 1;
        start = end + 1;
    }
}

/* 复合字形: 递归展开各 component, 应用 offset+scale 变换 */
static void extract_glyph(u16 gid, int depth);

static void extract_composite(u32 gp, u32 glen, int depth) {
    const u8 *p = g_font + gp;
    int q = 10;   /* 跳过 numberOfContours(int16,-1) + bbox(8) */
    while (q + 4 <= (int)glen) {
        u16 flags = be16(p + q);
        u16 cgid  = be16(p + q + 2);
        q += 4;
        int arg1, arg2;
        if (flags & 0x0001) {   /* ARG_1_AND_2_ARE_WORDS: 2 字节 each */
            arg1 = be16s(p + q); arg2 = be16s(p + q + 2); q += 4;
        } else {               /* 1 字节 each */
            arg1 = (int)(signed char)p[q]; arg2 = (int)(signed char)p[q+1]; q += 2;
        }
        double a=1, b=0, c=0, d=1;   /* 变换矩阵 (列主序: x'=a*x+c*y+e, y'=b*x+d*y+f) */
        if (flags & 0x0008) {            /* WE_HAVE_A_SCALE: 2.14 定点 a=d */
            double s = be16(p + q) / 16384.0; q += 2; a = d = s;
        } else if (flags & 0x0040) {     /* WE_HAVE_X_Y_SCALE */
            a = be16(p + q) / 16384.0; d = be16(p + q + 2) / 16384.0; q += 4;
        } else if (flags & 0x0080) {     /* WE_HAVE_TWO_BY_TWO */
            a = be16(p + q) / 16384.0; b = be16(p + q + 2) / 16384.0;
            c = be16(p + q + 4) / 16384.0; d = be16(p + q + 6) / 16384.0; q += 8;
        }
        double dx, dy;
        if (flags & 0x0002) { dx = (double)arg1; dy = (double)arg2; }  /* ARGS_ARE_XY_VALUES */
        else { dx = 0; dy = 0; }   /* 点匹配不实现, 作 0 偏移 */
        int start = g_npts;
        int scont = g_ncont;
        extract_glyph(cgid, depth + 1);
        /* 变换本轮新增的点 */
        for (int i = start; i < g_npts; i++) {
            double x = g_x[i], y = g_y[i];
            g_x[i] = a*x + c*y + dx;
            g_y[i] = b*x + d*y + dy;
        }
        /* 更新 bbox: 取所有新增点极值 */
        for (int i = start; i < g_npts; i++) {
            int xv = (int)(g_x[i] + (g_x[i] < 0 ? -0.5 : 0.5));
            int yv = (int)(g_y[i] + (g_y[i] < 0 ? -0.5 : 0.5));
            if (i == start) { g_bx_min = g_bx_max = xv; g_by_min = g_by_max = yv; }
            else {
                if (xv < g_bx_min) g_bx_min = xv; if (xv > g_bx_max) g_bx_max = xv;
                if (yv < g_by_min) g_by_min = yv; if (yv > g_by_max) g_by_max = yv;
            }
        }
        if (!(flags & 0x0020)) break;    /* MORE_COMPONENTS 未置: 结束 */
    }
}

static void extract_glyph(u16 gid, int depth) {
    if (depth > 8) return;
    u32 glen; u32 gp = loca_off(gid, &glen);
    if (glen == 0) return;     /* 空字形 (空格等) */
    int nc = be16s(g_font + gp);
    if (nc >= 0) extract_simple(gp, glen, gid);
    else extract_composite(gp, glen, depth);
}

/* ---- 光栅化: 扫描线非零绕数 + 4 次垂直子采样 AA ---- */
#define FC_SLOTS 1024
#define FC_MAX 40
struct fc_slot {
    u32 key;            /* (gid<<8)|px */
    u8  w, h;
    int yoff;           /* 绘制 y 偏移 = (asc - yMax)*scale (缓存命中时复用) */
    u8  alpha[FC_MAX * FC_MAX];
};
static struct fc_slot g_cache[FC_SLOTS];

static int iclamp(int v, int lo, int hi){ return v < lo ? lo : (v > hi ? hi : v); }

/* 把 gid 在字号 px 下光栅化进 out(w,h,alpha); 返回 w/h, 0=空字形 */
static int rasterize(u16 gid, int px, int *outw, int *outh, u8 *alpha, int capw, int caph) {
    outline_reset();
    /* 初始 bbox 用字形自己的; 简单字形 extract_simple 会设, 复合 extract_composite 会设 */
    g_bx_min = g_by_min = g_by_max = g_bx_max = 0;
    extract_glyph(gid, 0);
    if (g_npts == 0) { *outw = 0; *outh = 0; return 0; }
    double scale = (double)px / (double)g_upem;
    /* 像素坐标: 原点在 bbox 左上, y 向下 (翻转) */
    double bx0 = (double)g_bx_min, by0 = (double)g_by_max;  /* y 翻转基准 = yMax */
    int w = (int)((g_bx_max - g_bx_min) * scale + 0.999);
    int h = (int)((g_by_max - g_by_min) * scale + 0.999);
    if (w <= 0 || h <= 0) { *outw = 0; *outh = 0; return 0; }
    if (w > capw) w = capw;
    if (h > caph) h = caph;
    *outw = w; *outh = h;
    /* 边表 (屏幕坐标) */
    struct edge { double ymin, ymax, x0, slope; int dir; };
    static struct edge E[MAX_PTS];
    int ne = 0;
    int cs = 0;
    for (int ci = 0; ci < g_ncont; ci++) {
        int ce = g_cend[ci];
        for (int i = cs; i <= ce; i++) {
            int j = (i == ce) ? cs : i + 1;
            double ax = (g_x[i] - bx0) * scale;
            double ay = (by0 - g_y[i]) * scale;
            double bx = (g_x[j] - bx0) * scale;
            double by = (by0 - g_y[j]) * scale;
            if (ay == by) continue;
            if (ay < by) { E[ne].ymin = ay; E[ne].ymax = by; E[ne].x0 = ax; E[ne].slope = (bx - ax) / (by - ay); E[ne].dir = 1; }
            else         { E[ne].ymin = by; E[ne].ymax = ay; E[ne].x0 = bx; E[ne].slope = (ax - bx) / (ay - by); E[ne].dir = -1; }
            ne++;
            if (ne >= MAX_PTS) break;
        }
        cs = ce + 1;
        if (ne >= MAX_PTS) break;
    }
    /* int 累加器 (4 子样本各自 0..255, 合计 0..1020, 末尾 /4); u8 会溢出故用 int */
    static int rcov[FC_MAX * FC_MAX];
    for (int i = 0; i < w * h; i++) rcov[i] = 0;
    /* 4 次垂直子采样 */
    static double xs[MAX_PTS * 2];
    static int    xd[MAX_PTS * 2];
    for (int sub = 0; sub < 4; sub++) {
        double sy = 0.125 + sub * 0.25;   /* 行内子采样 y */
        for (int row = 0; row < h; row++) {
            double yy = row + sy;
            int nc = 0;
            for (int e = 0; e < ne; e++) {
                if (E[e].ymin <= yy && yy < E[e].ymax) {
                    double xv = E[e].x0 + (yy - E[e].ymin) * E[e].slope;
                    int k = nc;
                    while (k > 0 && xs[k-1] > xv) { xs[k] = xs[k-1]; xd[k] = xd[k-1]; k--; }
                    xs[k] = xv; xd[k] = E[e].dir; nc++;
                    if (nc >= MAX_PTS * 2) break;
                }
            }
            /* 非零绕数填充: 累加 dir, wind 非 0 区间为内部 */
            int wind = 0, span_on = 0; double spanL = 0;
            for (int p = 0; p < nc; p++) {
                wind += xd[p];
                if (wind != 0 && !span_on) { spanL = xs[p]; span_on = 1; }
                else if (wind == 0 && span_on) {
                    double xL = spanL, xR = xs[p];
                    span_on = 0;
                    if (xR <= 0 || xL >= w) continue;
                    if (xL < 0) xL = 0;
                    if (xR > w) xR = w;
                    int i0 = (int)xL, i1 = (int)xR;
                    if (i1 > w - 1) i1 = w - 1;
                    if (i0 < 0) i0 = 0;
                    for (int i = i0; i <= i1; i++) {
                        double cov = (xR < (double)(i+1) ? xR : (double)(i+1)) -
                                     (xL > (double)i ? xL : (double)i);
                        if (cov <= 0) continue;
                        rcov[row * w + i] += (int)(cov * 255);
                    }
                }
            }
        }
    }
    for (int i = 0; i < w * h; i++) alpha[i] = (u8)iclamp(rcov[i] / 4, 0, 255);
    return 1;
}

/* 取字形 alpha 位图 (优先缓存), 返回槽指针 (w/h 写出) */
static struct fc_slot *get_bitmap(u16 gid, int px) {
    u32 key = ((u32)gid << 8) | (u32)px;
    u32 slot = key & (FC_SLOTS - 1);
    struct fc_slot *s = &g_cache[slot];
    if (s->key == key && s->w > 0) return s;
    int w, h;
    if (!rasterize(gid, px, &w, &h, s->alpha, FC_MAX, FC_MAX)) {
        s->key = 0; s->w = 0; s->h = 0; s->yoff = 0; return 0;
    }
    s->key = key; s->w = (u8)w; s->h = (u8)h;
    double scale = (double)px / (double)g_upem;
    s->yoff = (int)((g_asc - g_by_max) * scale);   /* 记录该字形垂直偏移, 供缓存命中复用 */
    return s;
}

/* ---- UTF-8 解码: *pi 前进, 返回 codepoint; 0=结束 ---- */
static u32 utf8_next(const char *s, int *pi) {
    u8 b0 = (u8)s[*pi];
    if (b0 == 0) return 0;
    if (b0 < 0x80) { (*pi)++; return b0; }
    if ((b0 & 0xE0) == 0xC0) {
        u32 cp = ((u32)(b0 & 0x1F) << 6) | (u32)(s[*pi+1] & 0x3F); (*pi) += 2; return cp;
    }
    if ((b0 & 0xF0) == 0xE0) {
        u32 cp = ((u32)(b0 & 0x0F) << 12) | ((u32)(s[*pi+1] & 0x3F) << 6) | (u32)(s[*pi+2] & 0x3F); (*pi) += 3; return cp;
    }
    if ((b0 & 0xF8) == 0xF0) {
        u32 cp = ((u32)(b0 & 0x07) << 18) | ((u32)(s[*pi+1] & 0x3F) << 12) | ((u32)(s[*pi+2] & 0x3F) << 6) | (u32)(s[*pi+3] & 0x3F); (*pi) += 4; return cp;
    }
    (*pi)++; return 0xFFFD;   /* 非法字节: 替换字符 */
}

/* 画一个字形位图到 (dx, dy), 与帧缓冲混合 */
static void blit_glyph(int dx, int dy, struct fc_slot *s, u32 fg, u32 bg) {
    if (!s || s->w == 0) return;
    int opaque = (bg != FB_TRANSPARENT);
    for (int r = 0; r < s->h; r++) {
        int py = dy + r;
        for (int c = 0; c < s->w; c++) {
            int a = s->alpha[r * s->w + c];
            if (a == 0) continue;
            int px = dx + c;
            u32 out;
            if (opaque && a == 255) {
                out = fg;
            } else {
                u32 cur = opaque ? bg : fb_get_pixel(px, py);
                u8 cr = (cur >> 16) & 0xFF, cg = (cur >> 8) & 0xFF, cb = cur & 0xFF;
                u8 fr = (fg >> 16) & 0xFF, fg2 = (fg >> 8) & 0xFF, fb2 = fg & 0xFF;
                u8 rr = (u8)((fr * a + cr * (255 - a)) / 255);
                u8 gg = (u8)((fg2 * a + cg * (255 - a)) / 255);
                u8 bb = (u8)((fb2 * a + cb * (255 - a)) / 255);
                out = ((u32)rr << 16) | ((u32)gg << 8) | bb;
            }
            fb_put_pixel(px, py, out);
        }
    }
}

int font_draw_text_sz(int x, int y, const char *utf8, u32 fg, u32 bg, int px) {
    if (!utf8) return x;
    if (!g_ok) return fb_draw_text(x, y, utf8, fg, bg);   /* 回落 hzk16 (ASCII 正确) */
    if (px < 4) px = 4; if (px > 64) px = 64;
    double scale = (double)px / (double)g_upem;
    int cx = x, i = 0;
    while (1) {
        int oi = i;
        u32 cp = utf8_next(utf8, &i);
        if (i == oi) break;
        u16 gid = cmap_lookup(cp);
        if (gid == 0 && cp >= 0x80) {
            /* 缺字: 画 .notdef 仍可能空白; 推进一个 em 宽度 */
            cx += (int)(g_upem * scale + 0.5);
            continue;
        }
        struct fc_slot *s = get_bitmap(gid, px);
        int adv = (int)(hmtx_adv(gid) * scale + 0.5);
        if (s && s->w > 0) {
            int gly_top = y + s->yoff;   /* 垂直偏移由缓存槽保存 (缓存命中也正确) */
            blit_glyph(cx, gly_top, s, fg, bg);
        }
        cx += adv;
    }
    return cx;
}

/* 阶段 8.15: 带阴影文字 —— 8 方向偏移画阴影色 + 原位画前景 (透明底)。
 * 白字直画壁纸/亮背景看不清; 阴影边缘由字形 alpha 自然过渡。 */
int font_draw_text_shadow(int x, int y, const char *utf8, u32 fg, u32 sh, int px) {
    static const int offs[8][2] = {
        {-1,0},{1,0},{0,-1},{0,1},{-1,-1},{1,-1},{-1,1},{1,1}
    };
    for (int i = 0; i < 8; i++)
        font_draw_text_sz(x + offs[i][0], y + offs[i][1], utf8, sh, FB_TRANSPARENT, px);
    return font_draw_text_sz(x, y, utf8, fg, FB_TRANSPARENT, px);
}

int font_text_width_sz(const char *utf8, int px) {
    if (!utf8) return 0;
    if (!g_ok) return fb_text_width(utf8);
    if (px < 4) px = 4; if (px > 64) px = 64;
    double scale = (double)px / (double)g_upem;
    int w = 0, i = 0;
    while (1) {
        int oi = i;
        u32 cp = utf8_next(utf8, &i);
        if (i == oi) break;
        u16 gid = cmap_lookup(cp);
        w += (int)(hmtx_adv(gid) * scale + 0.5);
    }
    return w;
}

int font_line_height(int px) {
    int lh = (int)((double)px * 1.25 + 0.999);
    return lh;
}
