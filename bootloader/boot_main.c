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

// ============================================================
// GRND 内核 v3.3 - 全面扫描 BootServices
// ============================================================

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long long u64;
typedef signed int    s32;
typedef signed long long s64;

extern volatile u64 conout_ptr;
extern volatile u64 conin_ptr;
extern volatile u64 boot_ptr;
extern volatile u64 sys_ptr;
extern volatile u64 image_handle;

// 全局变量 (由 kernel.c 定义, 不再依赖汇编)
volatile u64  gop_fb_base = 0;
volatile u64  gop_fb_size = 0;
volatile u32  gop_width = 0;
volatile u32  gop_height = 0;
volatile u32  gop_pitch = 0;
volatile u32  gop_bgr_flag = 0;
volatile u32 gop_ok = 0;

// UGA Draw Protocol (VMware UEFI 回退方案)
static void* uga_ptr = 0;
static u32 uga_width = 0, uga_height = 0;
static u32 g_uga_mode = 0;  // 0=GOP, 1=UGA

extern void  efi_print_utf16(const u16* str);
extern void  efi_print_cstr(const char* str);
extern u32   efi_read_key(void);
extern void  serial_putc(char c);
extern void  serial_print_cstr(const char* str);

#include "bootloader_internal.h"
#include "anim.h"
#include "hzk16.h"
#include "cursor_data.h"

// ---- 颜色 ----
#define COLOR_BLACK   0xFF000000
#define COLOR_WHITE   0xFFFFFFFF
#define COLOR_LGRAY   0xFFC0C0C0
#define COLOR_RED     0xFFFF0000
#define COLOR_YELLOW  0xFFFFFF00
#define COLOR_BG      0xFF1E1E1E
#define COLOR_HL      0xFFFFD700

// ---- 诊断输出 (同时输出到 ConOut 和串口) ----
/* 去掉 static: loader.c / handoff.c 需要链接这些符号 */
void dprint(const char* s) {
    efi_print_cstr(s);
    serial_print_cstr(s);
}
void dprintln(const char* s) {
    efi_print_cstr(s);
    serial_print_cstr(s);
    u16 crlf[] = {0x000D, 0x000A, 0};
    efi_print_utf16(crlf);
    serial_putc('\r');
    serial_putc('\n');
}
void dnl(void) {
    u16 crlf[] = {0x000D, 0x000A, 0};
    efi_print_utf16(crlf);
    serial_putc('\r');
    serial_putc('\n');
}
void dprint_hex(u64 v) {
    u8 buf[20];
    buf[0]='0'; buf[1]='x';
    u32 ti=2;
    int leading=1;
    for (u32 i=0;i<16;i++) {
        u8 d=(u8)((v>>(60-i*4))&0xF);
        if (d||!leading) { buf[ti++]=(d<10)?('0'+d):('A'+d-10); leading=0; }
    }
    if (ti==2) buf[ti++]='0';
    buf[ti]=0;
    dprint((const char*)buf);
}
void dprint_dec(u64 v) {
    u8 buf[24]; u32 p=0;
    if (!v) buf[p++]='0';
    while (v) { buf[p++]=(u8)('0'+v%10); v/=10; }
    for (u32 k=0;k<p/2;k++) { u8 t=buf[k];buf[k]=buf[p-1-k];buf[p-1-k]=t; }
    buf[p]=0;
    dprint((const char*)buf);
}

// ---- 启动内核: loader + handoff (供 text/graphic 模式菜单调用) ----
static int boot_kernel_action(void) {
    u64 entry, pstart, pend, vstart;
    dprintln("> Loading kernel.elf...");
    int rc = loader_load_kernel(&entry, &pstart, &pend, &vstart);
    if (rc) { dprint("  ERR loader code="); dprint_dec(rc); dnl(); return rc; }
    dprint("  OK: entry="); dprint_hex(entry);
    dprint(" phys["); dprint_hex(pstart); dprint("-"); dprint_hex(pend); dprint("]"); dnl();
    dprintln("> Handoff to kernel (ExitBootServices)...");
    handoff_jump_kernel(entry, pstart, pend, vstart, 0, 0);
    /* 不应到达 */
    return -1;
}

// ============================================================
// GOP 诊断 (菜单选项 5)
// ============================================================
static void gop_diagnose(void) {
    dprintln("========================================");
    dprintln("=== GOP DIAGNOSE (loop, Ctrl+C stop) ===");
    dprintln("========================================");

    u64* bs = (u64*)boot_ptr;
    if (!bs) { dprintln("FATAL: BootServices is NULL"); return; }

    typedef u64 (__attribute__((ms_abi)) *locate_handle_buf_fn)(u32, void*, void*, u64*, u64**);
    typedef u64 (__attribute__((ms_abi)) *connect_ctrl_fn)(u64, u64*, void*, u8);
    typedef u64 (__attribute__((ms_abi)) *free_pool_fn)(void*);
    typedef u64 (__attribute__((ms_abi)) *locate_proto_fn)(void*, void*, void**);
    typedef u64 (__attribute__((ms_abi)) *handle_proto_fn)(u64, void*, void**);

    locate_handle_buf_fn lhb = (locate_handle_buf_fn)bs[0x138/8];
    connect_ctrl_fn cc = (connect_ctrl_fn)bs[0x108/8];
    free_pool_fn fp = (free_pool_fn)bs[0x30/8];
    locate_proto_fn lp = (locate_proto_fn)bs[0x140/8];
    handle_proto_fn hp = (handle_proto_fn)bs[0x98/8];

    static u8 gop_guid_local[16] = {
        0xDE, 0xA9, 0x42, 0x90, 0xDC, 0x23, 0x38, 0x4A,
        0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A
    };

    int round = 0;
    while (1) {
        dprint("---- Round "); dprint_dec(round); dprintln(" ----");

        // 1. 列出所有 handle 数量
        u64 num_handles = 0;
        u64* handles = 0;
        u64 s = lhb(0, 0, 0, &num_handles, &handles);
        dprint("LocateHandleBuffer(AllHandles): status=");
        dprint_hex(s);
        dprint(" count=");
        dprint_dec(num_handles);
        dnl();

        // 2. 对每个 handle 尝试 HandleProtocol(GOP)
        if (s == 0 && handles && num_handles > 0) {
            int gop_found = 0;
            for (u64 i = 0; i < num_handles; i++) {
                void* proto = 0;
                u64 hs = hp(handles[i], (void*)gop_guid_local, &proto);
                if (hs == 0 && proto) {
                    dprint("  handle[");
                    dprint_dec(i);
                    dprint("] HAS GOP! ptr=");
                    dprint_hex((u64)proto);
                    dnl();
                    gop_found = 1;
                }
            }
            if (!gop_found) {
                dprint("  No handle has GOP via HandleProtocol (checked ");
                dprint_dec(num_handles);
                dprintln(" handles)");
            }
            fp(handles);
        }

        // 3. LocateProtocol GOP
        void* gop_ptr_local = 0;
        u64 ls = lp((void*)gop_guid_local, 0, &gop_ptr_local);
        dprint("LocateProtocol(GOP): status=");
        dprint_hex(ls);
        dprint(" ptr=");
        dprint_hex((u64)gop_ptr_local);
        dnl();

        // 4. 连接所有控制器 (递归)
        s = lhb(0, 0, 0, &num_handles, &handles);
        if (s == 0 && handles && num_handles > 0) {
            dprint("ConnectController(recursive) on ");
            dprint_dec(num_handles);
            dprintln(" handles...");
            for (u64 i = 0; i < num_handles; i++) {
                cc(handles[i], 0, 0, 1);
            }
            fp(handles);
        }

        // 5. 再查一次 LocateProtocol
        gop_ptr_local = 0;
        ls = lp((void*)gop_guid_local, 0, &gop_ptr_local);
        dprint("LocateProtocol(GOP) after Connect: status=");
        dprint_hex(ls);
        dprint(" ptr=");
        dprint_hex((u64)gop_ptr_local);
        dnl();

        if (gop_ptr_local) {
            dprintln("*** GOP FOUND! ***");
            dprint("GOP ptr=");
            dprint_hex((u64)gop_ptr_local);
            dnl();
        }

        dnl();
        round++;

        // 延时, 避免刷屏太快
        for (volatile u64 d = 0; d < 50000000ULL; d++) __asm__ volatile("pause");
    }
}

// ============================================================
// 文本模式 (ConOut)
// ============================================================
static void text_mode(void) {
    dprintln("GRND EFI Kernel - Text Mode");
    dprintln("GOP not available, using UEFI ConOut.");
    dnl();
    dprintln("Menu:");
    dprintln("  [1] Boot kernel");
    dprintln("  [2] System info");
    dprintln("  [3] Reboot");
    dprintln("  [4] Shutdown");
    dprintln("  [5] GOP diagnose (loop, Ctrl+C stop)");
    dnl();
    dprint("Choice: ");

    while (1) {
        u32 key = efi_read_key();
        if (key == 0) { __asm__ volatile("pause"); continue; }
        u16 ch = key & 0xFFFF;
        if (ch >= 0x20 && ch < 0x7F) {
            u16 ech[] = {ch, 0};
            efi_print_utf16(ech);
        }
        dnl();
        switch (ch) {
            case '1': (void)boot_kernel_action(); break;   /* 启动 GRND 内核 */
            case '2': dprintln("> System info:");
                      dprint("  GOP="); if (gop_ok) dprintln("available"); else dprintln("not available");
                      break;
            case '3': dprintln("> Rebooting... (not implemented)"); break;
            case '4': dprintln("> Shutting down... (not implemented)"); break;
            case '5': dprintln("> GOP diagnose (looping, check serial log)...");
                      gop_diagnose();
                      break;
        }
        dprint("Choice: ");
    }
}

// ============================================================
// 图形模式 (GOP / UGA)
// ============================================================
static u8* g_fb;
static u32 g_w, g_h, g_pit, g_bgr;

// UGA Draw Protocol 函数指针类型 (MS x64 ABI, 编译器处理 shadow space 和栈对齐)
typedef u64 (__attribute__((ms_abi)) *uga_get_mode_fn)(void*, u32*, u32*, u32*, u32*);
typedef u64 (__attribute__((ms_abi)) *uga_blt_fn)(void*, void*, u32, u32, u32, u32, u32, u32, u32, u32);

// 颜色转换: 0xBBGGRRFF → EFI_UGA_PIXEL (Blue, Green, Red, Reserved)
static void color_to_uga_pixel(u32 color, u8* pixel) {
    pixel[0] = (u8)((color >> 16) & 0xFF);  // Blue
    pixel[1] = (u8)((color >> 8) & 0xFF);   // Green
    pixel[2] = (u8)(color & 0xFF);           // Red
    pixel[3] = (u8)((color >> 24) & 0xFF);   // Reserved
}

// UGA Blt 调用 (10 参数, Delta=0 表示自动计算行间距)
static u64 uga_blt_call(void* blt_buffer, u32 op, u32 sx, u32 sy,
                        u32 dx, u32 dy, u32 w, u32 h, u32 delta) {
    if (!uga_ptr) return 0xFFFFFFFF;
    u64* proto = (u64*)uga_ptr;
    uga_blt_fn blt = (uga_blt_fn)proto[2];
    return blt(uga_ptr, blt_buffer, op, sx, sy, dx, dy, w, h, delta);
}

static void set_pixel(u32 x, u32 y, u32 c) {
    if (x >= g_w || y >= g_h) return;
    if (g_uga_mode) {
        u8 pixel[4];
        color_to_uga_pixel(c, pixel);
        uga_blt_call(pixel, 0 /*EfiUgaVideoFill*/, 0, 0, x, y, 1, 1, 0);
    } else {
        u8* p = g_fb + y * g_pit + x * 4;
        if (g_bgr) {
            p[0] = (u8)c; p[1] = (u8)(c>>8); p[2] = (u8)(c>>16); p[3] = (u8)(c>>24);
        } else {
            p[0] = (u8)(c>>16); p[1] = (u8)(c>>8); p[2] = (u8)c; p[3] = (u8)(c>>24);
        }
    }
}
static void fill(u32 x, u32 y, u32 w, u32 h, u32 c) {
    if (g_uga_mode) {
        u8 pixel[4];
        color_to_uga_pixel(c, pixel);
        uga_blt_call(pixel, 0 /*EfiUgaVideoFill*/, 0, 0, x, y, w, h, 0);
    } else {
        for (u32 yy = 0; yy < h; yy++) for (u32 xx = 0; xx < w; xx++) set_pixel(x+xx, y+yy, c);
    }
}
static void hline(u32 x, u32 y, u32 w, u32 c) { fill(x, y, w, 1, c); }
static void rect(u32 x, u32 y, u32 w, u32 h, u32 c) {
    fill(x, y, w, 1, c);
    fill(x, y+h-1, w, 1, c);
    fill(x, y, 1, h, c);
    fill(x+w-1, y, 1, h, c);
}

static int glyph_draw(u32 x, u32 y, const u8* b, u32 fg, u32 bg) {
    if (!b) return -1;
    if (g_uga_mode) {
        // 构建 16x16 像素缓冲区, 用 EfiUgaBufferToVideo 写到屏幕
        static u8 buf[16*16*4];
        u8 fg_pix[4], bg_pix[4];
        color_to_uga_pixel(fg, fg_pix);
        color_to_uga_pixel(bg, bg_pix);
        // bg==0 (透明): 先读取当前屏幕内容到缓冲区
        if (!bg) {
            uga_blt_call(buf, 1 /*EfiUgaVideoToBltBuffer*/, x, y, 0, 0, 16, 16, 0);
        }
        for (u32 r=0; r<16; r++) {
            u16 line = (u16)((b[r*2]<<8)|b[r*2+1]);
            for (u32 c=0; c<16; c++) {
                u8* px = &buf[(r*16+c)*4];
                if (line & (1<<(15-c))) {
                    px[0]=fg_pix[0]; px[1]=fg_pix[1]; px[2]=fg_pix[2]; px[3]=fg_pix[3];
                } else if (bg) {
                    px[0]=bg_pix[0]; px[1]=bg_pix[1]; px[2]=bg_pix[2]; px[3]=bg_pix[3];
                }
                // else: 保留读回的像素 (透明背景)
            }
        }
        uga_blt_call(buf, 2 /*EfiUgaBufferToVideo*/, 0, 0, x, y, 16, 16, 0);
    } else {
        for (u32 r=0; r<16; r++) {
            u16 line = (u16)((b[r*2]<<8)|b[r*2+1]);
            for (u32 c=0; c<16; c++) {
                if (line & (1<<(15-c))) set_pixel(x+c, y+r, fg);
                else if (bg) set_pixel(x+c, y+r, bg);
            }
        }
    }
    return 0;
}

// 空白字模 (用于空格)
static const u8 blank_glyph[32] = {0};

// GB2312 / ASCII 混合编码字模查找
static const u8* glyph_lookup(const u8* s, u32* pi) {
    u8 b1 = s[*pi];
    if (b1 == 0) return 0; // 字符串结束

    if (b1 < 0x80) {
        // ASCII 单字节
        if (b1 == 0x20) {
            *pi += 1;
            return blank_glyph; // 空格
        }
        int off = hzk16_ascii_offset(b1);
        *pi += 1;
        return (off >= 0) ? &hzk16_data[off] : 0;
    }

    // GB2312 双字节
    u8 b2 = s[*pi + 1];
    if (b2 == 0) return 0;
    int off = hzk16_gb2312_offset(b1, b2);
    *pi += 2;
    return (off >= 0) ? &hzk16_data[off] : 0;
}

// 计算 UTF-16 LE 字符串的像素宽度
static u32 text_w(const u8* s) {
    u32 n = 0, i = 0;
    while (1) {
        u32 oi = i;
        (void)glyph_lookup(s, &i);
        if (i == oi) break; // 没前进, 说明结束
        n++;
    }
    return n * 16;
}

// 绘制 UTF-16 LE 字符串
static u32 draw_text(u32 x, u32 y, const u8* s, u32 fg, u32 bg) {
    u32 cx = x, i = 0;
    while (1) {
        u32 oi = i;
        const u8* g = glyph_lookup(s, &i);
        if (g) {
            glyph_draw(cx, y, g, fg, bg);
            cx += 16;
        } else if (i == oi) {
            // 没前进, 说明到字符串末尾
            break;
        } else {
            // 无法识别的字符, 画红色方块
            rect(cx, y, 16, 16, COLOR_RED);
            cx += 16;
        }
    }
    return cx - x;
}

// ============================================================
// 启动动画支持函数
// ============================================================

// 颜色插值: t=0 -> c1, t=255 -> c2
static u32 color_lerp(u32 c1, u32 c2, u32 t) {
    if (t > 255) t = 255;
    u32 r1=(c1>>16)&0xFF, g1=(c1>>8)&0xFF, b1=c1&0xFF;
    u32 r2=(c2>>16)&0xFF, g2=(c2>>8)&0xFF, b2=c2&0xFF;
    u32 r = (r1*(255-t) + r2*t)/255;
    u32 g = (g1*(255-t) + g2*t)/255;
    u32 b = (b1*(255-t) + b2*t)/255;
    return 0xFF000000 | (r<<16) | (g<<8) | b;
}

// 定点数缩放绘制字模 (scale_q8: 256=1.0x, 512=2.0x, 768=3.0x, 1024=4.0x)
static void glyph_draw_scaled_q8(u32 x, u32 y, const u8* b, u32 fg, u32 scale_q8) {
    if (!b || scale_q8 == 0) return;
    u32 dh = (16 * scale_q8) / 256; // 目标高度
    u32 dw = (16 * scale_q8) / 256; // 目标宽度 (字模16x16)
    for (u32 dy = 0; dy < dh; dy++) {
        u32 src_r = (dy * 256) / scale_q8;
        if (src_r >= 16) src_r = 15;
        u16 line = (u16)((b[src_r*2]<<8)|b[src_r*2+1]);
        for (u32 dx = 0; dx < dw; dx++) {
            u32 src_c = (dx * 256) / scale_q8;
            if (src_c >= 16) src_c = 15;
            if (line & (1<<(15-src_c))) {
                set_pixel(x+dx, y+dy, fg);
            }
        }
    }
}

// 整数缩放绘制字模 (scale=1: 16x16, scale=2: 32x32, ...)
static void glyph_draw_scaled(u32 x, u32 y, const u8* b, u32 fg, u32 scale) {
    if (!b || scale == 0) return;
    for (u32 r = 0; r < 16; r++) {
        u16 line = (u16)((b[r*2]<<8)|b[r*2+1]);
        for (u32 c = 0; c < 16; c++) {
            if (line & (1<<(15-c))) {
                u32 px = x + c * scale;
                u32 py = y + r * scale;
                for (u32 dy = 0; dy < scale; dy++)
                    for (u32 dx = 0; dx < scale; dx++)
                        set_pixel(px+dx, py+dy, fg);
            }
        }
    }
}

// 定点数缩放绘制文本
static void draw_text_scaled_q8(u32 x, u32 y, const u8* s, u32 fg, u32 scale_q8) {
    u32 cx = x, i = 0;
    u32 char_w = (16 * scale_q8) / 256;
    while (1) {
        u32 oi = i;
        const u8* g = glyph_lookup(s, &i);
        if (g) {
            glyph_draw_scaled_q8(cx, y, g, fg, scale_q8);
            cx += char_w;
        } else if (i == oi) {
            break;
        } else {
            cx += char_w;
        }
    }
}

// 缩放绘制文本
static void draw_text_scaled(u32 x, u32 y, const u8* s, u32 fg, u32 scale) {
    u32 cx = x, i = 0;
    while (1) {
        u32 oi = i;
        const u8* g = glyph_lookup(s, &i);
        if (g) {
            glyph_draw_scaled(cx, y, g, fg, scale);
            cx += 16 * scale;
        } else if (i == oi) {
            break;
        } else {
            cx += 16 * scale;
        }
    }
}

// 快速全屏渐变填充 (直接写帧缓冲, 比fill快很多)
static void fast_gradient(u32 c1, u32 c2) {
    if (g_uga_mode) { fill(0, 0, g_w, g_h, c1); return; }
    for (u32 y = 0; y < g_h; y++) {
        u32 t = (y * 255) / g_h;
        u32 c = color_lerp(c1, c2, t);
        u8* row = g_fb + y * g_pit;
        if (g_bgr) {
            u8 b=(u8)c, g=(u8)(c>>8), r=(u8)(c>>16);
            for (u32 x = 0; x < g_w; x++) {
                u8* p = row + x*4;
                p[0]=b; p[1]=g; p[2]=r; p[3]=0xFF;
            }
        } else {
            for (u32 x = 0; x < g_w; x++)
                *(u32*)(row + x*4) = c;
        }
    }
}

// 快速全屏纯色填充
static void fast_fill_all(u32 c) {
    if (g_uga_mode) { fill(0, 0, g_w, g_h, c); return; }
    for (u32 y = 0; y < g_h; y++) {
        u8* row = g_fb + y * g_pit;
        if (g_bgr) {
            u8 b=(u8)c, g=(u8)(c>>8), r=(u8)(c>>16);
            for (u32 x = 0; x < g_w; x++) {
                u8* p = row + x*4;
                p[0]=b; p[1]=g; p[2]=r; p[3]=0xFF;
            }
        } else {
            for (u32 x = 0; x < g_w; x++)
                *(u32*)(row + x*4) = c;
        }
    }
}

static void draw_dec(u32 x, u32 y, u32 v, u32 fg) {
    u8 buf[16]; u32 p=0;
    if (!v) buf[p++]='0';
    while (v) { buf[p++]=(u8)('0'+v%10); v/=10; }
    for (u32 k=0;k<p/2;k++) { u8 t=buf[k];buf[k]=buf[p-1-k];buf[p-1-k]=t; }
    buf[p]=0;
    draw_text(x,y,buf,fg,0);
}

static void draw_hex(u32 x, u32 y, u64 v, u32 fg) {
    u8 buf[24]; buf[0]='0';buf[1]='x';
    u32 ti=2;
    int leading=1;
    for (u32 i=0;i<16;i++) {
        u8 d=(u8)((v>>(60-i*4))&0xF);
        if (d||!leading) { buf[ti++]=(d<10)?('0'+d):('A'+d-10); leading=0; }
    }
    if (ti==2) { buf[ti++]='0'; }
    buf[ti]=0;
    draw_text(x,y,buf,fg,0);
}

// ============================================================
// 鼠标双层渲染 (底层不动, 只重绘鼠标层)
// ============================================================
// SimplePointerProtocol GUID: {31878C87-0B75E-11D2-9E9F-00A0C969723B}
static u8 mouse_proto_guid[16] = {
    0x87, 0x8C, 0x87, 0x31, 0x5E, 0xB7, 0xD2, 0x11,
    0x9E, 0x9F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B
};
// AbsolutePointerProtocol GUID: {8D59D92F-A6F3-11D2-9E9F-00A0C969723B}
static u8 abs_mouse_guid[16] = {
    0x2F, 0xD9, 0x59, 0x8D, 0xF3, 0xA6, 0xD2, 0x11,
    0x9E, 0x9F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B
};
static u64 g_mouse_proto = 0;    // 鼠标协议指针
static u32 g_mouse_abs = 0;      // 0=SimplePointer, 1=AbsolutePointer
static u32 g_mouse_ps2 = 0;      // 1=使用 PS/2 硬件鼠标
static u32 g_mx = 0, g_my = 0;   // 当前鼠标屏幕坐标 (hotspot)
static u32 g_omx = 0xFFFFFFFF, g_omy = 0xFFFFFFFF; // 上次绘制坐标
static u32 g_mouse_backup[CURSOR_W * CURSOR_H];     // 鼠标下底层像素备份
static u32 g_mouse_ok = 0;
static u32 g_mouse_left = 0;    // 左键按下
static u32 g_mouse_right = 0;   // 右键按下

// 从帧缓冲读取像素 (用于保存鼠标下底层)
static u32 fb_get_pixel(u32 x, u32 y) {
    if (x >= g_w || y >= g_h) return 0;
    if (g_uga_mode) return 0; // UGA 下直接返回, 暂不备份
    u8* p = g_fb + y * g_pit + x * 4;
    if (g_bgr) {
        return 0xFF000000 | ((u32)p[2] << 16) | ((u32)p[1] << 8) | p[0]; // ABGR -> ARGB
    } else {
        return *(u32*)p;
    }
}
// 直接写帧缓冲 (不绕 set_pixel, 保持透明像素)
static void fb_put_pixel_raw(u32 x, u32 y, u32 color) {
    if (x >= g_w || y >= g_h) return;
    if (g_uga_mode) { set_pixel(x, y, color); return; }
    u8* p = g_fb + y * g_pit + x * 4;
    if (g_bgr) {
        p[0] = (u8)color;
        p[1] = (u8)(color >> 8);
        p[2] = (u8)(color >> 16);
        p[3] = (u8)(color >> 24);
    } else {
        *(u32*)p = color;
    }
}

// 恢复底层像素 (擦掉光标)
static void mouse_restore_under(void) {
    if (g_omx == 0xFFFFFFFF) return;
    u32 bx = g_omx - CURSOR_HOT_X;
    u32 by = g_omy - CURSOR_HOT_Y;
    u32 bi = 0;
    for (u32 y = 0; y < CURSOR_H; y++) {
        for (u32 x = 0; x < CURSOR_W; x++) {
            u32 sx = bx + x, sy = by + y;
            if (sx < g_w && sy < g_h) {
                fb_put_pixel_raw(sx, sy, g_mouse_backup[bi]);
            }
            bi++;
        }
    }
    g_omx = 0xFFFFFFFF;
}

// 保存新位置底层像素 + 画光标
static void mouse_save_and_draw(void) {
    u32 bx = g_mx - CURSOR_HOT_X;
    u32 by = g_my - CURSOR_HOT_Y;
    // 1. 保存底层
    u32 bi = 0;
    for (u32 y = 0; y < CURSOR_H; y++) {
        for (u32 x = 0; x < CURSOR_W; x++) {
            u32 sx = bx + x, sy = by + y;
            if (sx < g_w && sy < g_h) {
                g_mouse_backup[bi] = fb_get_pixel(sx, sy);
            } else {
                g_mouse_backup[bi] = 0;
            }
            bi++;
        }
    }
    // 2. 画光标 (按 alpha 混合)
    bi = 0;
    for (u32 y = 0; y < CURSOR_H; y++) {
        for (u32 x = 0; x < CURSOR_W; x++) {
            u32 pix = cursor_bgra[y][x]; // BGRA
            u8 a = (u8)(pix >> 24);
            if (a > 0) {
                u32 sx = bx + x, sy = by + y;
                if (sx < g_w && sy < g_h) {
                    if (a == 0xFF) {
                        // 不透明: 直接写 (转为 ARGB, fb_put_pixel_raw 会自动处理 BGR)
                        u8 b = (u8)pix, g = (u8)(pix >> 8), r = (u8)(pix >> 16);
                        u32 argb = 0xFF000000 | ((u32)r << 16) | ((u32)g << 8) | b;
                        fb_put_pixel_raw(sx, sy, argb);
                    } else {
                        // 半透明 alpha 混合 (和底层备份像素混合)
                        u32 bg = g_mouse_backup[bi];
                        u8 br = (u8)(bg >> 16), bg2 = (u8)(bg >> 8), bb = (u8)bg;
                        u8 cr = (u8)(pix >> 16), cg = (u8)(pix >> 8), cb = (u8)pix;
                        u32 nr = (cr * a + br * (255 - a)) / 255;
                        u32 ng = (cg * a + bg2 * (255 - a)) / 255;
                        u32 nb = (cb * a + bb * (255 - a)) / 255;
                        u32 argb = 0xFF000000 | (nr << 16) | (ng << 8) | nb;
                        fb_put_pixel_raw(sx, sy, argb);
                    }
                }
            }
            bi++;
        }
    }
    g_omx = g_mx;
    g_omy = g_my;
}

// ==================== PS/2 硬件鼠标驱动 ====================
#define PS2_DATA    0x60
#define PS2_STATUS  0x64
#define PS2_CMD     0x64

static inline u8 inb(u16 port) {
    u8 ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
static inline void outb(u16 port, u8 val) {
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline void ps2_wait_write(void) {
    for (u32 i = 0; i < 100000; i++) {
        if (!(inb(PS2_STATUS) & 0x02)) return;
        __asm__ volatile("pause");
    }
}
static inline void ps2_wait_read(void) {
    for (u32 i = 0; i < 100000; i++) {
        if (inb(PS2_STATUS) & 0x01) return;
        __asm__ volatile("pause");
    }
}
static void ps2_mouse_write(u8 val) {
    ps2_wait_write(); outb(PS2_CMD, 0xD4);
    ps2_wait_write(); outb(PS2_DATA, val);
    ps2_wait_read();  inb(PS2_DATA); // ACK
}
static u8 ps2_cycle = 0;
static u8 ps2_buf[3];

static void ps2_mouse_init(void) {
    // 1. 启用辅助设备 (鼠标)
    ps2_wait_write(); outb(PS2_CMD, 0xA8);
    // 2. 读取控制器配置字节
    ps2_wait_write(); outb(PS2_CMD, 0x20);
    ps2_wait_read();
    u8 cfg = inb(PS2_DATA);
    // 3. 设置配置: 启用鼠标中断 (bit 1) 和键盘中断 (bit 0)
    cfg |= 0x03;
    ps2_wait_write(); outb(PS2_CMD, 0x60);
    ps2_wait_write(); outb(PS2_DATA, cfg);
    // 4. 设置默认参数
    ps2_mouse_write(0xF6);
    // 5. 启用数据报告
    ps2_mouse_write(0xF4);
    dprintln("PS/2 mouse initialized");
}

static void ps2_mouse_poll(void) {
    // 读取所有可用的数据
    for (u32 limit = 0; limit < 16; limit++) {
        u8 st = inb(PS2_STATUS);
        if (!(st & 0x01)) break;  // 无数据
        u8 data = inb(PS2_DATA);
        if (!(st & 0x20)) continue;  // 键盘数据，跳过

        switch (ps2_cycle) {
            case 0:
                if (!(data & 0x08)) break; // 无效包 (bit3 必须为1)
                ps2_buf[0] = data;
                ps2_cycle = 1;
                break;
            case 1:
                ps2_buf[1] = data;
                ps2_cycle = 2;
                break;
            case 2:
                ps2_buf[2] = data;
                ps2_cycle = 0;
                // 处理数据包
                g_mouse_left = (ps2_buf[0] & 0x01) ? 1 : 0;
                g_mouse_right = (ps2_buf[0] & 0x02) ? 1 : 0;
                if (!(ps2_buf[0] & 0x40) && !(ps2_buf[0] & 0x80)) {
                    s32 dx = (s32)(signed char)ps2_buf[1];
                    s32 dy = -(s32)(signed char)ps2_buf[2]; // PS/2 Y 反向
                    if (dx != 0 || dy != 0) {
                        s32 nx = (s32)g_mx + dx;
                        s32 ny = (s32)g_my + dy;
                        if (nx < 0) nx = 0;
                        if ((u32)nx >= g_w) nx = g_w - 1;
                        if (ny < 0) ny = 0;
                        if ((u32)ny >= g_h) ny = g_h - 1;
                        g_mx = (u32)nx;
                        g_my = (u32)ny;
                    }
                }
                break;
        }
    }
}

// 定位鼠标协议 (先试 SimplePointer, 再试 AbsolutePointer, 最后 PS/2)
static void mouse_init(void) {
    g_mouse_ok = 0;
    g_mx = g_w / 2;
    g_my = g_h / 2;
    u64* bs = (u64*)boot_ptr;
    if (!bs) return;
    typedef __attribute__((ms_abi)) u64 (*locate_proto_fn)(void*, void*, void**);
    locate_proto_fn lp = (locate_proto_fn)bs[0x140/8];

    // 1. 先试 SimplePointerProtocol
    void* ptr = 0;
    u64 s = lp((void*)mouse_proto_guid, 0, &ptr);
    dprint("SimplePtr LocateProto: status="); dprint_hex(s);
    dprint(" ptr="); dprint_hex((u64)ptr); dnl();
    if (s == 0 && ptr) {
        g_mouse_proto = (u64)ptr;
        g_mouse_abs = 0;
        g_mouse_ok = 1;
    } else {
        // 2. 再试 AbsolutePointerProtocol
        ptr = 0;
        s = lp((void*)abs_mouse_guid, 0, &ptr);
        dprint("AbsPtr LocateProto: status="); dprint_hex(s);
        dprint(" ptr="); dprint_hex((u64)ptr); dnl();
        if (s == 0 && ptr) {
            g_mouse_proto = (u64)ptr;
            g_mouse_abs = 1;
            g_mouse_ok = 1;
        }
    }

    if (g_mouse_ok) {
        u64* proto = (u64*)g_mouse_proto;
        dprint("  Mouse type: "); dprint(g_mouse_abs ? "Absolute" : "Simple"); dnl();
        dprint("  Reset="); dprint_hex(proto[0]); dnl();
        dprint("  GetState="); dprint_hex(proto[1]); dnl();
        dprint("  Mode="); dprint_hex(proto[3]); dnl();
        // 调用 Reset
        typedef __attribute__((ms_abi)) u64 (*reset_fn)(void*, u8);
        reset_fn rf = (reset_fn)proto[0x00];
        if (rf) {
            u64 rs = rf((void*)g_mouse_proto, 0);
            dprint("  Reset status="); dprint_hex(rs); dnl();
        }
        // 打印 Mode
        if (proto[3]) {
            if (g_mouse_abs) {
                // EFI_ABSOLUTE_POINTER_MODE: UINT32 AbsoluteMinX, MinY, MinZ, MaxX, MaxY, MaxZ, UINT8 Attributes
                u32 minx = *(u32*)((u8*)proto[3] + 0);
                u32 miny = *(u32*)((u8*)proto[3] + 4);
                u32 maxx = *(u32*)((u8*)proto[3] + 8);
                u32 maxy = *(u32*)((u8*)proto[3] + 12);
                dprint("  AbsRange: "); dprint_dec(minx); dprint(","); dprint_dec(miny);
                dprint(" - "); dprint_dec(maxx); dprint(","); dprint_dec(maxy); dnl();
            } else {
                u32 rx = *(u32*)((u8*)proto[3] + 0);
                u32 ry = *(u32*)((u8*)proto[3] + 4);
                dprint("  ResX="); dprint_dec(rx); dprint(" ResY="); dprint_dec(ry); dnl();
            }
        }
    } else {
        // 3. UEFI 无鼠标协议, 回退到 PS/2 硬件鼠标
        dprintln("No UEFI mouse proto, trying PS/2...");
        ps2_mouse_init();
        // 验证 PS/2 是否工作: 读取状态端口
        u8 st = inb(PS2_STATUS);
        dprint("  PS/2 status=0x"); dprint_hex(st); dnl();
        g_mouse_ps2 = 1;
        g_mouse_ok = 1;
    }
}

// 刷新鼠标 (非阻塞: 读一次鼠标, 若移动则重绘)
// 注意: PS/2 inb/outb 很耗 CPU, 为不阻断键盘, 每 MOUSE_POLL_INTERVAL 次调用才轮询一次
#define MOUSE_POLL_INTERVAL 35
static void mouse_refresh(void) {
    if (!gop_ok || !g_fb) return; // 文本模式不画鼠标
    if (!g_mouse_ok) return;

    static u32 poll_ctr = 0;
    if (++poll_ctr < MOUSE_POLL_INTERVAL) {
        // 不读鼠标, 但保留一次按键状态避免卡死; 下次到点再刷新位置
        return;
    }
    poll_ctr = 0;

    if (g_mouse_ps2) {
        // PS/2 硬件鼠标轮询
        u32 old_mx = g_mx, old_my = g_my;
        ps2_mouse_poll();
        if (g_mx != old_mx || g_my != old_my) {
            mouse_restore_under();
            mouse_save_and_draw();
        }
        return;
    }

    if (!g_mouse_proto) return;
    u64* proto = (u64*)g_mouse_proto;
    typedef __attribute__((ms_abi)) u64 (*get_state_fn)(void*, void*);
    get_state_fn gs = (get_state_fn)proto[0x08/8]; // GetState @ offset 0x08

    u8 state[32];
    for (u32 i = 0; i < 32; i++) state[i] = 0;
    u64 s = gs((void*)g_mouse_proto, state);
    if (s != 0) return; // EFI_NOT_READY 或错误, 忽略

    if (g_mouse_abs) {
        // AbsolutePointer: EFI_ABSOLUTE_POINTER_STATE { UINTN CurrentX, CurrentY, CurrentZ, UINT32 ActiveButtons }
        // x64: X@0, Y@8, Z@16, Buttons@24
        u64 ax = *(u64*)(state + 0);
        u64 ay = *(u64*)(state + 8);
        u32 btn = *(u32*)(state + 24);
        // 获取范围并映射到屏幕
        u64* mode = (u64*)proto[3]; // Mode @ offset 0x18
        if (mode) {
            u32 maxx = *(u32*)((u8*)mode + 8);
            u32 maxy = *(u32*)((u8*)mode + 12);
            if (maxx > 0) g_mx = (u32)(ax * g_w / maxx);
            if (maxy > 0) g_my = (u32)(ay * g_h / maxy);
            if (g_mx >= g_w) g_mx = g_w - 1;
            if (g_my >= g_h) g_my = g_h - 1;
        }
        g_mouse_left = (btn & 1) ? 1 : 0;
        g_mouse_right = (btn & 2) ? 1 : 0;
    } else {
        // SimplePointer: INT32 X, Y, Z, BOOLEAN L, R
        s32 dx = *(s32*)state;
        s32 dy = *(s32*)(state + 4);
        u8 lb = state[12];
        u8 rb = state[13];
        if (dx != 0 || dy != 0) {
            s32 nx = (s32)g_mx + dx;
            s32 ny = (s32)g_my + dy;
            if (nx < 0) nx = 0;
            if ((u32)nx >= g_w) nx = g_w - 1;
            if (ny < 0) ny = 0;
            if ((u32)ny >= g_h) ny = g_h - 1;
            g_mx = (u32)nx;
            g_my = (u32)ny;
        }
        g_mouse_left = lb ? 1 : 0;
        g_mouse_right = rb ? 1 : 0;
    }

    // 判断是否需要重绘 (移动了)
    if (g_mx != g_omx || g_my != g_omy) {
        mouse_restore_under();
        mouse_save_and_draw();
    }
}

// 简单字符串比较

// ============================================================
// 主入口
// ============================================================

// GOP GUID (来自 EDK2 官方头文件 GraphicsOutput.h, 权威来源):
// { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } }
// 小端字节序存储 (前 3 段 UEFI GUID 是小端, 最后 8 字节是大端)
static u8 gop_guid[16] = {
    0xDE, 0xA9, 0x42, 0x90, 0xDC, 0x23, 0x38, 0x4A,
    0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A
};

// ============================================================
// OpenProtocol 显式寄存器约束调用 (不依赖 ms_abi, 避免 GCC 坑)
// MS x64 ABI: RCX=arg1, RDX=arg2, R8=arg3, R9=arg4,
//             [RSP+0x28]=arg5, [RSP+0x30]=arg6, shadow space [RSP+0x00..0x1F]
// 用 "c"/"d" 约束 + register asm("r8"/"r9") 绑定, GCC 直接放好值
// ============================================================
static u64 open_protocol_call(u64 fn_ptr, u64 handle, void* guid,
                              void** interface, u64 agent, u64 controller, u32 attr) {
    register u64 r8_val asm("r8") = (u64)interface;   // arg3: Interface
    register u64 r9_val asm("r9") = agent;            // arg4: AgentHandle
    u64 status = 0;
    __asm__ volatile(
        "subq $0x40, %%rsp\n\t"              // 64 字节: shadow(32) + arg5(8) + arg6(8) + 对齐(16)
        "movq %5, 0x28(%%rsp)\n\t"          // arg5: ControllerHandle
        "movq %6, 0x30(%%rsp)\n\t"          // arg6: Attributes (u32 扩展到 u64)
        "call *%7\n\t"
        "movq %%rax, %0\n\t"                // 返回值 status
        "addq $0x40, %%rsp\n\t"
        : "=r"(status)
        : "c"(handle),                       // arg1: RCX = Handle
          "d"((u64)guid),                    // arg2: RDX = Protocol GUID
          "r"(r8_val),                       // arg3: R8 = Interface
          "r"(r9_val),                       // arg4: R9 = AgentHandle
          "r"(controller),                   // arg5: [RSP+0x28]
          "r"((u64)attr),                    // arg6: [RSP+0x30]
          "r"(fn_ptr)                        // 函数指针
        : "rax", "r10", "r11", "memory", "cc"
    );
    return status;
}

void kmain(void) {
    dprintln("=== NDNUTO Boot (GRND loader) ===");


    u64* bs = (u64*)boot_ptr;
    if (!bs) {
        dprintln("FATAL: BootServices is NULL");
        goto text_mode_path;
    }
    
    // 1. 验证 BootServices
    dprint("BS sig="); dprint_hex(bs[0]); dnl();
    dprint("BS rev="); dprint_hex(bs[1]); dnl();
    
    // UEFI 2.x x64 BootServices 函数偏移 (EDK2 标准):
    //   0x18 RaiseTPL
    //   0x20 RestoreTPL
    //   0x28 AllocatePool
    //   0x30 FreePool
    //   0x38 AllocatePages
    //   0x40 FreePages
    //   0x48 GetMemoryMap
    //   0x50 CreateEvent
    //   0x58 SetTimer
    //   0x60 WaitForEvent
    //   0x68 SignalEvent
    //   0x70 CloseEvent
    //   0x78 CheckEvent
    //   0x80 InstallProtocolInterface
    //   0x88 ReinstallProtocolInterface
    //   0x90 UninstallProtocolInterface
    //   0x98 HandleProtocol
    //   0xA0 Reserved
    //   0xA8 RegisterProtocolNotify
    //   0xB0 LocateHandle
    //   0xB8 LocateDevicePath
    //   0xC0 InstallConfigurationTable
    //   0xC8 LoadImage
    //   0xD0 StartImage
    //   0xD8 Exit
    //   0xE0 UnloadImage
    //   0xE8 ExitBootServices
    //   0xF0 GetNextMonotonicCount
    //   0xF8 Stall
    //   0x100 SetWatchdogTimer
    //   0x108 ConnectController
    //   0x110 DisconnectController
    //   0x118 OpenProtocol
    //   0x120 CloseProtocol
    //   0x128 OpenProtocolInformation
    //   0x130 ProtocolsPerHandle
    //   0x138 LocateHandleBuffer
    //   0x140 LocateProtocol  ← 正确!
    //   0x148 InstallMultipleProtocolInterfaces
    //   0x150 UninstallMultipleProtocolInterfaces
    //   0x158 CalculateCrc32
    //   0x160 CopyMem
    //   0x168 SetMem
    //   0x170 CreateEventEx
    dprint("BS@0x30(FreePool)="); dprint_hex(bs[0x30/8]); dnl();
    dprint("BS@0x98(HandleProto)="); dprint_hex(bs[0x98/8]); dnl();
    dprint("BS@0xB0(LocHandle)="); dprint_hex(bs[0xB0/8]); dnl();
    dprint("BS@0x108(ConnectCtrl)="); dprint_hex(bs[0x108/8]); dnl();
    dprint("BS@0x140(LocProto)="); dprint_hex(bs[0x140/8]); dnl();

    // 1.5 关键诊断: 用 SimpleTextOutput 协议验证 gBS + LocateProtocol 调用链
    //    SimpleTextOutput GUID {0x387477C2, 0x69C7, 0x11D2, {0x8E,0x39,0x00,0xA0,0xC9,0x69,0x72,0x3B}}
    //    小端字节序: C2 77 74 38 | C7 69 | D2 11 | 8E 39 00 A0 C9 69 72 3B
    {
        static u8 conout_guid[16] = {
            0xC2, 0x77, 0x74, 0x38, 0xC7, 0x69, 0xD2, 0x11,
            0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B
        };
        typedef u64 (__attribute__((ms_abi)) *locate_proto_test_fn)(void*, void*, void**);
        locate_proto_test_fn lpt = (locate_proto_test_fn)bs[0x140/8];
        void* conout_test = 0;
        u64 st = lpt((void*)conout_guid, 0, &conout_test);
        dprint("SimpleTextOut LocateProto: status=");
        dprint_hex(st);
        dprint(" ptr=");
        dprint_hex((u64)conout_test);
        dnl();
        if (conout_test == 0) {
            dprintln("ERROR: SimpleTextOutput not found! gBS or LocateProtocol offset is WRONG!");
        } else {
            dprintln("SimpleTextOutput found OK -> gBS + offset 0x140 is correct!");
        }
    }

    // 2. 先 ConnectController 加载所有驱动, 再 LocateProtocol
    //    UEFI 2.x x64 偏移:
    //      LocateHandleBuffer @ 0x138
    //      ConnectController   @ 0x108
    //      FreePool            @ 0x30
    //      LocateProtocol      @ 0x140
    
    typedef u64 (__attribute__((ms_abi)) *locate_handle_buf_fn)(u32, void*, void*, u64*, u64**);
    typedef u64 (__attribute__((ms_abi)) *connect_ctrl_fn)(u64, u64*, void*, u8);
    typedef u64 (__attribute__((ms_abi)) *free_pool_fn)(void*);
    typedef u64 (__attribute__((ms_abi)) *locate_proto_fn)(void*, void*, void**);
    
    void* gop_ptr = 0;
    
    // --- 连接所有控制器, 多轮确保驱动全部加载 ---
    {
        locate_handle_buf_fn lhb = (locate_handle_buf_fn)bs[0x138/8];
        connect_ctrl_fn cc = (connect_ctrl_fn)bs[0x108/8];
        free_pool_fn fp = (free_pool_fn)bs[0x30/8];
        locate_proto_fn lp = (locate_proto_fn)bs[0x140/8];
        
        // 第一轮: ConnectController 所有 handle
        for (int round = 0; round < 3; round++) {
            u64 num_handles = 0;
            u64* handles = 0;
            u64 s = lhb(0, 0, 0, &num_handles, &handles);
            dprint("Connect round "); dprint_dec(round);
            dprint(" handles="); dprint_dec(num_handles); dnl();
            
            if (s == 0 && handles && num_handles > 0) {
                for (u64 i = 0; i < num_handles; i++) {
                    cc(handles[i], 0, 0, 1);  // Recursive=TRUE
                }
                if (fp) fp(handles);
            }
            
            // 每轮后检查 GOP 是否已可用
            void* check = 0;
            lp((void*)gop_guid, 0, &check);
            dprint("  GOP check="); dprint_hex((u64)check); dnl();
            if (check) {
                gop_ptr = check;
                dprintln("GOP found after ConnectController!");
                break;
            }
        }
    }
    
    // --- LocateProtocol GOP (最终检查 + PE重定位诊断) ---
    if (!gop_ptr) dprintln("Trying LocateProtocol @ 0x140...");
    {
        locate_proto_fn fn = (locate_proto_fn)bs[0x140/8];
        dprint("  fn ptr="); dprint_hex((u64)fn); dnl();
        dprint("  &gop_guid (symbol addr)="); dprint_hex((u64)&gop_guid); dnl();
        dprint("  gop_guid (pointer value)="); dprint_hex((u64)gop_guid); dnl();

        // 预期 GOP GUID 字节: DE A9 42 90 DC 23 42 4A B4 DB B7 AB 2E ED E8 43
        static const u8 expected_gop[16] = {
            0xDE, 0xA9, 0x42, 0x90, 0xDC, 0x23, 0x42, 0x4A,
            0xB4, 0xDB, 0xB7, 0xAB, 0x2E, 0xED, 0xE8, 0x43
        };
        dprint("  guid bytes (actual)  =");
        for (int i = 0; i < 16; i++) {
            u8 b = gop_guid[i];
            u8 hex[3];
            hex[0] = (b >> 4 < 10) ? '0' + (b >> 4) : 'A' + (b >> 4) - 10;
            hex[1] = ((b & 0xF) < 10) ? '0' + (b & 0xF) : 'A' + (b & 0xF) - 10;
            hex[2] = 0;
            dprint((const char*)hex);
            dprint(" ");
        }
        dnl();
        dprint("  guid bytes (expected)=");
        for (int i = 0; i < 16; i++) {
            u8 b = expected_gop[i];
            u8 hex[3];
            hex[0] = (b >> 4 < 10) ? '0' + (b >> 4) : 'A' + (b >> 4) - 10;
            hex[1] = ((b & 0xF) < 10) ? '0' + (b & 0xF) : 'A' + (b & 0xF) - 10;
            hex[2] = 0;
            dprint((const char*)hex);
            dprint(" ");
        }
        dnl();

        // 逐字节对比, 检测 PE 重定位/段加载问题
        int mismatch = 0;
        for (int i = 0; i < 16; i++) {
            if (gop_guid[i] != expected_gop[i]) { mismatch = 1; break; }
        }
        if (mismatch) {
            dprintln("!!! GUID MISMATCH !!! PE relocation or section load issue detected!");
            dprint("  mismatch offsets:");
            for (int i = 0; i < 16; i++) {
                if (gop_guid[i] != expected_gop[i]) {
                    u8 off[3];
                    off[0] = (i >> 4 < 10) ? '0' + (i >> 4) : 'A' + (i >> 4) - 10;
                    off[1] = ((i & 0xF) < 10) ? '0' + (i & 0xF) : 'A' + (i & 0xF) - 10;
                    off[2] = 0;
                    dprint((const char*)off);
                    dprint(" ");
                }
            }
            dnl();
        } else {
            dprintln("GUID bytes match expected -> PE relocation OK");
        }

        if (fn) {
            u64 status = fn((void*)gop_guid, 0, &gop_ptr);
            dprint("  status="); dprint_hex(status); dnl();
            dprint("  ptr="); dprint_hex((u64)gop_ptr); dnl();
        }
    }

    // --- 回退方案: OpenProtocol (GOP 可能被 ConSplitter 包装, LocateProtocol 找不到) ---
    // OpenProtocol 原型 (偏移 0xB8):
    //   status = OpenProtocol(Handle, &Guid, &Interface, AgentHandle, ControllerHandle, Attributes)
    //   Attributes = EFI_OPEN_PROTOCOL_GET_PROTOCOL = 0x02
    // 步骤:
    //   1. LocateHandleBuffer(ByProtocol=&gop_guid) 拿到所有支持 GOP 的 handle
    //   2. 对每个 handle 调 OpenProtocol 打开 GOP
    if (!gop_ptr) {
        dprintln("=== Trying OpenProtocol (ByProtocol) ===");
        typedef u64 (__attribute__((ms_abi)) *open_proto_fn)(
            u64, void*, void**, u64, u64, u32);
        typedef u64 (__attribute__((ms_abi)) *locate_handle_buf_fn)(u32, void*, void*, u64*, u64**);
        typedef u64 (__attribute__((ms_abi)) *free_pool_fn)(void*);

        open_proto_fn op = (open_proto_fn)bs[0x118/8];
        locate_handle_buf_fn lhb = (locate_handle_buf_fn)bs[0x138/8];
        free_pool_fn fp = (free_pool_fn)bs[0x30/8];

        dprint("  OpenProtocol fn ptr="); dprint_hex((u64)op); dnl();
        dprint("  image_handle="); dprint_hex((u64)image_handle); dnl();

        // ByProtocol = 2, 查找支持指定协议的 handle
        // 先打印传入的 GUID 字节, 确认与 gop_guid 数组一致
        {
            dprint("  LHB(ByProtocol) GUID bytes =");
            u8* g = (u8*)gop_guid;
            for (int j = 0; j < 16; j++) {
                u8 b = g[j];
                u8 hex[3];
                hex[0] = (b >> 4 < 10) ? '0' + (b >> 4) : 'A' + (b >> 4) - 10;
                hex[1] = ((b & 0xF) < 10) ? '0' + (b & 0xF) : 'A' + (b & 0xF) - 10;
                hex[2] = 0;
                dprint((const char*)hex);
                dprint(" ");
            }
            dnl();
            // 与 EFI_GUID 标准格式对比:
            //   EFI_GUID = {0x9042A9DE, 0x23DC, 0x4A42, {0xB4,0xDB,0xB7,0xAB,0x2E,0xED,0xE8,0x43}}
            //   小端内存序 = DE A9 42 90  DC 23  42 4A  B4 DB B7 AB 2E ED E8 43
            static u8 expected[16] = {
                0xDE,0xA9,0x42,0x90, 0xDC,0x23, 0x42,0x4A,
                0xB4,0xDB,0xB7,0xAB, 0x2E,0xED,0xE8,0x43
            };
            dprint("  Expected (standard)    =");
            for (int j = 0; j < 16; j++) {
                u8 b = expected[j];
                u8 hex[3];
                hex[0] = (b >> 4 < 10) ? '0' + (b >> 4) : 'A' + (b >> 4) - 10;
                hex[1] = ((b & 0xF) < 10) ? '0' + (b & 0xF) : 'A' + (b & 0xF) - 10;
                hex[2] = 0;
                dprint((const char*)hex);
                dprint(" ");
            }
            dnl();
            int mis = 0;
            for (int j = 0; j < 16; j++) if (g[j] != expected[j]) { mis = 1; break; }
            if (mis) dprintln("  !!! GUID MISMATCH !!!");
            else    dprintln("  GUID OK (match standard EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID)");
        }
        // lhb 调用前再次打印 gop_guid 指向的16字节
        dprint("  [before LHB] *gop_guid bytes=");
        {
            u8* gg = (u8*)gop_guid;
            for (int j = 0; j < 16; j++) {
                u8 b = gg[j];
                u8 hex[3];
                hex[0] = (b >> 4 < 10) ? '0' + (b >> 4) : 'A' + (b >> 4) - 10;
                hex[1] = ((b & 0xF) < 10) ? '0' + (b & 0xF) : 'A' + (b & 0xF) - 10;
                hex[2] = 0;
                dprint((const char*)hex);
                dprint(" ");
            }
        }
        dnl();
        u64 num_handles = 0;
        u64* handles = 0;
        u64 s = lhb(2, (void*)gop_guid, 0, &num_handles, &handles);
        dprint("  LocateHandleBuffer(ByProtocol, GOP): status=");
        dprint_hex(s);
        dprint(" count=");
        dprint_dec(num_handles);
        dnl();

        if (s == 0 && handles && num_handles > 0) {
            for (u64 i = 0; i < num_handles; i++) {
                dprint("  handle[");
                dprint_dec(i);
                dprint("]=");
                dprint_hex(handles[i]);
                dnl();

                void* proto = 0;
                // OpenProtocol 用显式寄存器约束调用 (避免 ms_abi 坑)
                u64 op_fn = (u64)op;
                u64 os = open_protocol_call(op_fn, handles[i], (void*)gop_guid,
                                            &proto, (u64)image_handle, 0, 0x02);
                dprint("    OpenProtocol status=");
                dprint_hex(os);
                dprint(" proto=");
                dprint_hex((u64)proto);
                dnl();
                if (os == 0 && proto) {
                    gop_ptr = proto;
                    dprintln("    *** GOP OPENED via OpenProtocol! ***");
                    break;
                }
            }
            if (fp) fp(handles);
        } else {
            dprintln("  No handle supports GOP (ByProtocol) - driver not loaded?");
        }
    }

    // 5. 终极方案: 遍历所有 handles 用 HandleProtocol 查 GOP
    // (LocateHandleBuffer(ByProtocol) 可能因 ConSplitter 包装失败)
    if (!gop_ptr) {
        dprintln("=== HandleProtocol scan (all handles) ===");
        typedef u64 (__attribute__((ms_abi)) *locate_handle_buf_fn)(u32, void*, void*, u64*, u64**);
        typedef u64 (__attribute__((ms_abi)) *handle_proto_fn)(u64, void*, void**);
        typedef u64 (__attribute__((ms_abi)) *connect_ctrl_fn)(u64, u64*, void*, u8);
        typedef u64 (__attribute__((ms_abi)) *open_proto_fn)(
            u64, void*, void**, u64, u64, u32);
        typedef u64 (__attribute__((ms_abi)) *free_pool_fn)(void*);

        locate_handle_buf_fn lhb = (locate_handle_buf_fn)bs[0x138/8];
        handle_proto_fn hp = (handle_proto_fn)bs[0x98/8];
        connect_ctrl_fn cc = (connect_ctrl_fn)bs[0x108/8];
        open_proto_fn op = (open_proto_fn)bs[0x118/8];
        free_pool_fn fp = (free_pool_fn)bs[0x30/8];

        // 先硬编码几个常见 handle 值直接 OpenProtocol
        // dh -p GraphicsOutput 显示 handle=03 上有 GOP
        // 同时测试 0xAA (用户指定)
        {
            dprintln("  Trying hardcoded handle OpenProtocol...");
            u64 try_handles[] = {0x03, 0xAA, 0x01, 0x02, 0x05, 0x0A, 0x10, 0x20, 0x50, 0x100, 0x200, 0x80, 0x83, 0x84};
            for (int hi = 0; hi < 14; hi++) {
                u64 htest = try_handles[hi];
                void* proto = 0;
                u64 op_fn = (u64)op;
                u64 os = open_protocol_call(op_fn, htest, (void*)gop_guid,
                                            &proto, (u64)image_handle, 0, 0x02);
                dprint("    Handle 0x"); dprint_hex(htest);
                dprint(" OpenProtocol status="); dprint_hex(os);
                dprint(" proto="); dprint_hex((u64)proto); dnl();
                if (os == 0 && proto) {
                    dprintln("    *** GOT GOP via hardcoded handle! ***");
                    gop_ptr = proto;
                    break;
                }
            }
        }

        // === 新方案: AllHandles + 每个 handle 调 OpenProtocol ===
        // 放弃 HandleProtocol + LocateHandleBuffer(ByProtocol), 直接遍历所有 handles
        dprintln("  === AllHandles + OpenProtocol scan (per user method) ===");
        {
            u64 count = 0;
            u64* handles = 0;
            u64 s = lhb(0, 0, 0, &count, &handles);  // AllHandles
            dprint("  LHB(AllHandles): status="); dprint_hex(s);
            dprint(" count="); dprint_dec(count); dnl();

            if (s == 0 && handles && count > 0) {
                // 打印 OpenProtocol 函数指针确认 + 验证偏移
                dprint("  OpenProtocol fn="); dprint_hex((u64)op);
                dprint(" image_handle="); dprint_hex((u64)image_handle); dnl();
                // 关键: 直接读取 gBS+0xB8 的值, 跟 op 对比
                dprint("  gBS="); dprint_hex((u64)bs);
                dprint(" gBS+0xB8="); dprint_hex((u64)*(u64*)((u8*)bs + 0xB8));
                dprint(" gBS+0x118="); dprint_hex((u64)*(u64*)((u8*)bs + 0x118));
                dnl();
                // 再打印附近几个偏移帮助诊断
                dprint("  gBS+0xA0="); dprint_hex((u64)*(u64*)((u8*)bs + 0xA0));
                dprint(" gBS+0xA8="); dprint_hex((u64)*(u64*)((u8*)bs + 0xA8));
                dprint(" gBS+0xB0="); dprint_hex((u64)*(u64*)((u8*)bs + 0xB0));
                dnl();
                // 打印 gop_guid 指针值 + 内容确认
                dprint("  gop_guid ptr="); dprint_hex((u64)gop_guid);
                dprint(" bytes=");
                for (int j = 0; j < 8; j++) {
                    u8 b = ((u8*)gop_guid)[j];
                    u8 hex[3];
                    hex[0] = (b >> 4 < 10) ? '0' + (b >> 4) : 'A' + (b >> 4) - 10;
                    hex[1] = ((b & 0xF) < 10) ? '0' + (b & 0xF) : 'A' + (b & 0xF) - 10;
                    hex[2] = 0;
                    dprint((const char*)hex);
                }
                dprint(" ..."); dnl();

                for (u64 i = 0; i < count; i++) {
                    void *gop = 0;
                    // OpenProtocol 用显式寄存器约束调用 (避免 ms_abi 坑)
                    u64 op_fn = (u64)op;
                    u64 status = open_protocol_call(op_fn, handles[i], (void*)gop_guid,
                                                    &gop, (u64)image_handle, 0, 0x02);
                    if (status == 0 && gop) {
                        dprint("  FOUND! handle["); dprint_dec(i);
                        dprint("]=0x"); dprint_hex(handles[i]);
                        dprint(" gop="); dprint_hex((u64)gop);
                        dnl();
                        gop_ptr = gop;
                        break;
                    }
                    // 前20个+每隔50个打印一下状态
                    if (i < 20 || (i % 50) == 0 || i == count - 1) {
                        dprint("  handle["); dprint_dec(i);
                        dprint("]=0x"); dprint_hex(handles[i]);
                        dprint(" st="); dprint_hex(status); dnl();
                    }
                }
                fp(handles);
            }
        }
    }


    // 4. 读取 GOP 信息 (直接读 Mode 结构, 不用 QueryMode)
    // EFI_GRAPHICS_OUTPUT_PROTOCOL 布局 (x64, 每个指针 8 字节):
    //   gop[0] = QueryMode 函数指针
    //   gop[1] = SetMode 函数指针
    //   gop[2] = Blt 函数指针
    //   gop[3] = Mode 指针 (指向 EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE)
    //
    // EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE 结构 (EDK2 官方头文件):
    //   offset 0x00: UINT32 MaxMode
    //   offset 0x04: UINT32 Mode (当前模式号)
    //   offset 0x08: EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info
    //   offset 0x10: UINTN SizeOfInfo
    //   offset 0x18: EFI_PHYSICAL_ADDRESS FrameBufferBase  ← 帧缓冲地址
    //   offset 0x20: UINTN FrameBufferSize
    //
    // EFI_GRAPHICS_OUTPUT_MODE_INFORMATION 结构:
    //   offset 0x00: UINT32 Version
    //   offset 0x04: UINT32 HorizontalResolution
    //   offset 0x08: UINT32 VerticalResolution
    //   offset 0x0C: UINT32 PixelFormat (0=RGBResv8BitPerColor, 1=BGRResv8BitPerColor, 2=BitMask, 3=BltOnly)
    //   offset 0x10: EFI_PIXEL_BITMASK (16 字节)
    //   offset 0x20: UINT32 PixelsPerScanLine
    if (gop_ptr) {
        dprint("GOP ptr="); dprint_hex((u64)gop_ptr); dnl();

        u64* gop = (u64*)gop_ptr;
        u64 mode_ptr = gop[3];  // Mode 指针

        dprint("gop[0](QueryMode)="); dprint_hex(gop[0]); dnl();
        dprint("gop[3](Mode ptr)="); dprint_hex(mode_ptr); dnl();

        if (mode_ptr && mode_ptr > 0x10000) {
            u8* mode = (u8*)mode_ptr;
            u32 max_mode   = *(u32*)(mode + 0x00);
            u32 cur_mode   = *(u32*)(mode + 0x04);
            u64 info_ptr   = *(u64*)(mode + 0x08);
            u64 info_size  = *(u64*)(mode + 0x10);
            u64 fb_base    = *(u64*)(mode + 0x18);
            u64 fb_size    = *(u64*)(mode + 0x20);

            dprint("MaxMode="); dprint_dec(max_mode); dnl();
            dprint("CurMode="); dprint_dec(cur_mode); dnl();
            dprint("Info ptr="); dprint_hex(info_ptr); dnl();
            dprint("Info size="); dprint_hex(info_size); dnl();
            dprint("FB base="); dprint_hex(fb_base); dnl();
            dprint("FB size="); dprint_hex(fb_size); dnl();

            if (info_ptr && info_ptr > 0x10000) {
                u8* info = (u8*)info_ptr;
                u32 version   = *(u32*)(info + 0x00);
                u32 width     = *(u32*)(info + 0x04);
                u32 height    = *(u32*)(info + 0x08);
                u32 pix_fmt   = *(u32*)(info + 0x0C);
                u32 pix_per_line = *(u32*)(info + 0x20);

                dprint("Version="); dprint_hex(version); dnl();
                dprint("Width="); dprint_dec(width); dnl();
                dprint("Height="); dprint_dec(height); dnl();
                dprint("PixelFormat="); dprint_dec(pix_fmt); dnl();
                dprint("PixelsPerScanLine="); dprint_dec(pix_per_line); dnl();

                if (fb_base && fb_base > 0x10000 &&
                    width >= 640 && height >= 480 &&
                    width <= 4096 && height <= 4096) {
                    gop_fb_base  = fb_base;
                    gop_fb_size  = fb_size;
                    gop_width    = width;
                    gop_height   = height;
                    gop_pitch    = pix_per_line * 4;
                    if (gop_pitch == 0) gop_pitch = width * 4;
                    // PixelFormat: 0=PixelRedGreenBlueReserved8BitPerColor (RGB)
                    //              1=PixelBlueGreenRedReserved8BitPerColor (BGR)
                    gop_bgr_flag = (pix_fmt == 1) ? 1 : 0;

                    dprintln("GOP mode read OK!");
                    dprint("FB="); dprint_hex(gop_fb_base); dnl();
                    dprint("Res="); dprint_dec(gop_width); dprint("x"); dprint_dec(gop_height); dnl();
                    dprint("Pitch="); dprint_dec(gop_pitch); dnl();
                    dprint("BGR="); dprint_dec(gop_bgr_flag); dnl();
                    gop_ok = 1;
                } else {
                    dprintln("Invalid framebuffer base or resolution");
                }
            } else {
                dprintln("Invalid Info pointer");
            }
        } else {
            dprintln("Invalid Mode pointer");
        }
    }
    
    dprint("GOP=");
    if (gop_ok) dprintln("YES"); else dprintln("NO");

    if (gop_ok && gop_fb_base && gop_width >= 640 && gop_height >= 480) {
        // GOP 模式: 直接写帧缓冲
        g_fb = (u8*)(u64)gop_fb_base;
        g_w = gop_width;
        g_h = gop_height;
        g_pit = gop_pitch;
        g_bgr = gop_bgr_flag ? 1 : 0;
        g_uga_mode = 0;
        mouse_init(); // 初始化鼠标
    dprintln("GOP mode entered");
    } else {
        // GOP 不可用, 尝试 UGA Draw Protocol (VMware UEFI 固件)
        dprintln("GOP not available, trying UGA Draw...");
        static u8 uga_guid[16] = {
            0x8B, 0x29, 0x2C, 0x98, 0xFA, 0xF4, 0xCB, 0x41,
            0xB8, 0x38, 0x77, 0xAA, 0x68, 0x8F, 0xB8, 0x39
        };
        locate_proto_fn ufn = (locate_proto_fn)bs[0x140/8];
        u64 st = ufn((void*)uga_guid, 0, &uga_ptr);
        dprint("UGA status="); dprint_hex(st); dnl();
        dprint("UGA ptr="); dprint_hex((u64)uga_ptr); dnl();

        if (st != 0 || !uga_ptr) goto text_mode_path;

        // 调用 GetMode 获取分辨率
        u64* proto = (u64*)uga_ptr;
        uga_get_mode_fn get_mode = (uga_get_mode_fn)proto[0];

        u32 uw=0, uh=0, depth=0, refresh=0;
        st = get_mode(uga_ptr, &uw, &uh, &depth, &refresh);
        dprint("UGA GetMode st="); dprint_hex(st); dnl();
        dprint("UGA res="); dprint_dec(uw); dprint(" x "); dprint_dec(uh); dnl();
        dprint("UGA depth="); dprint_dec(depth); dnl();

        // VMware UGA Blt 会崩溃 (#GP/#PF), 不可用
        // 直接回退到文本模式
        dprintln("UGA Blt not safe (VMware bug), text mode fallback");
        goto text_mode_path;
    }

    /* ==== 8.23: 后台预载 —— kernel.elf + initramfs 先行读入内存,
     *      动画播放期间一切就绪, 播完瞬间 handoff (消除动画后的串行等待) ==== */
    dprintln("> Preloading kernel.elf + initramfs (anim plays while loading)...");
    u64 kentry = 0, kps = 0, kpe = 0, kvs = 0;
    int kloaded = (loader_load_kernel(&kentry, &kps, &kpe, &kvs) == 0);
    u64 iram_phys = 0, iram_size = 0;
    if (kloaded) {
        iram_phys = (kpe + 0xFFFULL) & ~0xFFFULL;
        if (loader_load_initramfs(iram_phys, 256ULL*1024*1024, &iram_size))
            iram_size = 0;                     /* 失败留给 handoff 原路径重试 */
    }

    /* ==== 8.22: 开机动画 (发布版 ISO 内 \boot\anim.tar 存在则播完进内核;
     *      开发版不打包该文件, 此处瞬间跳过) ==== */
    if (kloaded) {
        anim_play(g_fb, g_w, g_h, g_pit, g_bgr);

        /* 动画结束 (或无动画): kernel+initramfs 已在内存, 无缝进内核 */
        dprintln("Boot: jumping to NDNUTO kernel (preloaded)...");
        dprintln("> Handoff to kernel (ExitBootServices)...");
        handoff_jump_kernel(kentry, kps, kpe, kvs, iram_phys, iram_size);
    }
    /* kernel 未找到: 串口已打 [loader] ERR, 走 text_mode 兜底 */

text_mode_path:
    text_mode();
}
