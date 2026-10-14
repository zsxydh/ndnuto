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
    handoff_jump_kernel(entry, pstart, pend, vstart);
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

// 启动动画
static void boot_animation(void) {
    // "欢迎来到GRND" (GB2312): 欢迎来到 + GRND
    static const u8 welcome[] = {
        0xBB,0xB6,  // 欢
        0xD3,0xAD,  // 迎
        0xC0,0xB4,  // 来
        0xB5,0xBD,  // 到
        0x47,0x52,0x4E,0x44, // GRND
        0x00
    };

    u32 cx = g_w / 2;
    u32 cy = g_h / 2;

    // 1. 深蓝渐变背景
    fast_gradient(0xFF001838, 0xFF000000);
    for (volatile u32 d=0; d<15000000; d++) __asm__ volatile("pause");

    // 2. 文字连续平滑放大 (scale 1.0x -> 4.0x), 颜色蓝->黄
    //    定点数: scale_q8 = 256~1024, 每帧不同大小
    {
        u32 tw_base = text_w(welcome); // 像素宽度 (1x)
        u32 start_q8 = 256;   // 1.0x
        u32 end_q8   = 1024;  // 4.0x
        u32 steps = 60;       // 总帧数 (越多越平滑)
        for (u32 step = 0; step <= steps; step++) {
            u32 sc_q8 = start_q8 + (end_q8 - start_q8) * step / steps;
            u32 t = (step * 255) / steps;
            u32 color = color_lerp(0xFF4488FF, 0xFFFFEE00, t);
            fast_gradient(0xFF001838, 0xFF000000);
            u32 tw = (tw_base * sc_q8) / 256;
            u32 th = (16 * sc_q8) / 256;
            u32 tx = cx - tw/2;
            u32 ty = cy - th/2;
            draw_text_scaled_q8(tx, ty, welcome, color, sc_q8);
            for (volatile u32 d=0; d<1500000; d++) __asm__ volatile("pause");
        }
        for (volatile u32 d=0; d<20000000; d++) __asm__ volatile("pause");
    }

    // 3. 聚焦到 "G" — welcome 缩小淡出, G 放大淡入
    //    定点数: welcome 1024->256, G 256->1536 (6.0x)
    {
        u8 g_str[2] = {'G', 0};
        u32 tw_base = text_w(welcome);
        u32 steps = 30;
        for (u32 step = 0; step <= steps; step++) {
            u32 t = (step * 255) / steps;
            fast_gradient(0xFF001838, 0xFF000000);
            // welcome: 4.0x -> 1.0x, 淡出
            u32 wq8 = 1024 - (768 * step / steps);
            if (wq8 < 256) wq8 = 256;
            u32 wtw = (tw_base * wq8) / 256;
            u32 wth = (16 * wq8) / 256;
            u32 wtx = cx - wtw/2;
            u32 wty = cy - wth/2;
            u32 wcolor = color_lerp(0xFFFFEE00, 0xFF001838, t);
            draw_text_scaled_q8(wtx, wty, welcome, wcolor, wq8);
            // G: 1.0x -> 6.0x, 淡入
            u32 gq8 = 256 + (1280 * step / steps);
            u32 gtw = (16 * gq8) / 256;
            u32 gtx = cx - gtw/2;
            u32 gty = cy - gtw/2;
            u32 gcolor = color_lerp(0xFF001838, 0xFFFFFF00, t);
            draw_text_scaled_q8(gtx, gty, g_str, gcolor, gq8);
            for (volatile u32 d=0; d<1500000; d++) __asm__ volatile("pause");
        }
        for (volatile u32 d=0; d<30000000; d++) __asm__ volatile("pause");
    }

    // 4. 闪屏过渡 (平滑)
    {
        u32 steps = 20;
        for (u32 step = 0; step <= steps; step++) {
            u32 t = (step * 255) / steps;
            u32 c = color_lerp(0xFF000000, 0xFFFFFFFF, t);
            fast_fill_all(c);
            for (volatile u32 d=0; d<600000; d++) __asm__ volatile("pause");
        }
        for (volatile u32 d=0; d<4000000; d++) __asm__ volatile("pause");
        for (u32 step = 0; step <= steps; step++) {
            u32 t = (step * 255) / steps;
            u32 c = color_lerp(0xFFFFFFFF, 0xFF000000, t);
            fast_fill_all(c);
            for (volatile u32 d=0; d<600000; d++) __asm__ volatile("pause");
        }
        for (volatile u32 d=0; d<2000000; d++) __asm__ volatile("pause");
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
static int str_eq(const char* a, const char* b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return (*a == 0 && *b == 0);
}

// 绘制 UTF-16 LE 字符串 (ASCII 部分)
static u32 draw_utf16(u32 x, u32 y, const u16* s, u32 fg) {
    u32 cx = x;
    while (*s) {
        u8 ch = (u8)(*s & 0xFF);
        if (ch >= 0x20 && ch < 0x80) {
            u8 buf[2] = {ch, 0};
            draw_text(cx, y, buf, fg, 0);
            cx += 16;
        }
        s++;
    }
    return cx - x;
}

// 语言: 0=中文, 1=英文
static u32 g_lang = 0;

// ============================================================
// GRND 命令行 (类似 EFI Shell)
// ============================================================

// ---- 字符串工具 (不依赖标准库) ----
static u32 my_strlen(const char* s) {
    u32 n = 0;
    while (s[n]) n++;
    return n;
}
static void my_strcpy(char* dst, const char* src) {
    u32 i = 0;
    while (src[i]) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}
static void my_strcat(char* dst, const char* src) {
    u32 n = my_strlen(dst);
    u32 i = 0;
    while (src[i]) { dst[n+i] = src[i]; i++; }
    dst[n+i] = 0;
}
// ASCII转UTF-16 LE
static void ascii_to_utf16(u16* dst, const char* src) {
    u32 i = 0;
    while (src[i]) { dst[i] = (u16)src[i]; i++; }
    dst[i] = 0;
}
// token解析: 跳过前导空格, 返回token起始, *end指向token后
static char* next_token(char* s, char** end) {
    while (*s == ' ') s++;
    if (*s == 0) { if (end) *end = s; return 0; }
    char* start = s;
    while (*s && *s != ' ') s++;
    if (*s) { *s = 0; s++; }
    if (end) *end = s;
    return start;
}

// ---- UEFI GUID ----
// SimpleFileSystemProtocol: {964E5B22-6459-11D2-8E39-00A0C969723B}
static u8 sfsp_guid[16] = {
    0x22, 0x5B, 0x4E, 0x96, 0x59, 0x64, 0xD2, 0x11,
    0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B
};
// 启动项变量GUID: {8BE4DF61-93CA-11D2-AA0D-00E098032B8C}
static u8 boot_var_guid[16] = {
    0x61, 0xDF, 0xE4, 0x8B, 0xCA, 0x93, 0xD2, 0x11,
    0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C
};

// ---- 命令行全局状态 ----
static u64 g_cur_root = 0;   // 当前卷根目录 handle
static u64 g_cur_dir = 0;    // 当前目录 handle
static u32 g_cx = 28;        // 当前输出x
static u32 g_cy = 90;        // 当前输出y
static char g_cur_path[256]; // 当前路径 (如 "/", "/EFI")

// 规范化路径分隔符: 把反斜杠转为正斜杠 (直接修改原字符串)
static void path_normalize(char* s) {
    for (u32 i = 0; s[i]; i++)
        if (s[i] == '\\') s[i] = '/';
}

// 追加路径段 (自动处理 /)
static void path_append(const char* seg) {
    u32 n = my_strlen(g_cur_path);
    if (n == 0 || g_cur_path[n-1] != '/') {
        g_cur_path[n++] = '/';
    }
    u32 i = 0;
    while (seg[i]) { g_cur_path[n+i] = seg[i]; i++; }
    g_cur_path[n+i] = 0;
}

// 去掉最后一段路径 (用于 cd ..)
static void path_pop(void) {
    u32 n = my_strlen(g_cur_path);
    if (n <= 1) { g_cur_path[0]='/'; g_cur_path[1]=0; return; }
    // 去掉末尾的 /
    if (g_cur_path[n-1] == '/') { n--; g_cur_path[n] = 0; }
    // 找到倒数第一个 /
    for (u32 i = n; i > 0; i--) {
        if (g_cur_path[i-1] == '/') {
            if (i == 1) { g_cur_path[0]='/'; g_cur_path[1]=0; }
            else { g_cur_path[i-1] = '/'; g_cur_path[i] = 0; }
            return;
        }
    }
    g_cur_path[0]='/'; g_cur_path[1]=0;
}

// 计算提示符宽度: "GRND " + 路径 + "> " (用像素计算)
static u32 prompt_pixel_width(void) {
    u32 w = 5*16; // "GRND "
    if (g_cur_path[0] && g_cur_path[1]) { // 不止 "/"
        u32 i = 0;
        while (g_cur_path[i]) { w += 16; i++; } // 每个字符16像素 (ASCII)
        w += 16; // 空格
    }
    w += 2*16; // "> "
    return w;
}

// 绘制提示符 (用像素x坐标)
static void draw_prompt(u32 x, u32 y) {
    draw_text(x, y, "GRND", COLOR_YELLOW, 0);
    u32 px = x + 4*16;
    if (g_cur_path[0] && g_cur_path[1]) { // 不止 "/"
        draw_text(px, y, " ", COLOR_YELLOW, 0); px += 16;
        // 路径用绿色 (ASCII)
        u32 i = 0;
        while (g_cur_path[i]) {
            u8 s[2] = {(u8)g_cur_path[i], 0};
            draw_text(px, y, s, 0xFF66FF66, 0);
            px += 16; i++;
        }
        draw_text(px, y, " ", COLOR_YELLOW, 0); px += 16;
    } else {
        draw_text(px, y, " ", COLOR_YELLOW, 0); px += 16;
    }
    draw_text(px, y, "> ", COLOR_YELLOW, 0);
}

// 检查并清屏滚动
static void cmd_scroll(void) {
    if (g_cy > g_h - 40) {
        fill(0, 50, g_w, g_h-50, COLOR_BG);
        g_cy = 60;
    }
}
// 输出一行文本并换行
static void cmd_print(const u8* s, u32 fg) {
    draw_text(g_cx, g_cy, s, fg, 0);
    g_cy += 24;
    cmd_scroll();
}

// 获取第一个可用文件系统卷的根目录
static u64 cmd_get_first_root(void) {
    u64* bs = (u64*)boot_ptr;
    if (!bs) return 0;
    typedef __attribute__((ms_abi)) u64 (*lhb_fn)(u32, void*, void*, u64*, u64**);
    typedef __attribute__((ms_abi)) u64 (*hp_fn)(u64, void*, void**);
    typedef __attribute__((ms_abi)) u64 (*fp_fn)(void*);
    typedef __attribute__((ms_abi)) u64 (*ov_fn)(void*, void**);
    lhb_fn lhb = (lhb_fn)bs[0x138/8];
    hp_fn hp = (hp_fn)bs[0x98/8];
    fp_fn fp = (fp_fn)bs[0x30/8];

    u64 count = 0;
    u64* handles = 0;
    u64 s = lhb(2, (void*)sfsp_guid, 0, &count, &handles);
    if (s != 0 || !handles || count == 0) return 0;

    u64 root = 0;
    for (u64 i = 0; i < count; i++) {
        void* sfsp = 0;
        if (hp(handles[i], (void*)sfsp_guid, &sfsp) == 0 && sfsp) {
            u64* proto = (u64*)sfsp;
            ov_fn ov = (ov_fn)proto[1]; // OpenVolume @ offset 0x08
            void* vol = 0;
            if (ov(sfsp, &vol) == 0 && vol) { root = (u64)vol; break; }
        }
    }
    if (fp) fp(handles);
    return root;
}

// ---- help: 显示帮助 ----
static void cmd_help(void) {
    // "命令列表:" (GB2312)
    { const u8 M[]={0xC3,0xFC,0xC1,0xEE,0xC1,0xD0,0xB1,0xED,0x3A,0x00}; cmd_print(M, COLOR_WHITE); }
    // 描述统一从 x+20*16 开始 (320像素), 避免与命令名重叠
    u32 desc_x = g_cx + 20*16;
    draw_text(g_cx+16, g_cy, "help", COLOR_YELLOW, 0);
    { const u8 D[]={0xCF,0xD4,0xCA,0xBE,0xB0,0xEF,0xD6,0xFA,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "ver", COLOR_YELLOW, 0);
    { const u8 D[]={0xCF,0xD4,0xCA,0xBE,0xB0,0xE6,0xB1,0xBE,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "clear", COLOR_YELLOW, 0);
    { const u8 D[]={0xC7,0xE5,0xC6,0xC1,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "info", COLOR_YELLOW, 0);
    { const u8 D[]={0xCF,0xB5,0xCD,0xB3,0xD0,0xC5,0xCF,0xA2,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "reboot", COLOR_YELLOW, 0);
    { const u8 D[]={0xD6,0xD8,0xC6,0xF4,0xCF,0xB5,0xCD,0xB3,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "shutdown", COLOR_YELLOW, 0);
    { const u8 D[]={0xB9,0xD8,0xBB,0xFA,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "exit", COLOR_YELLOW, 0);
    { const u8 D[]={0xCD,0xCB,0xB3,0xF6,0xB2,0xCB,0xB5,0xA5,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "ls / dir", COLOR_YELLOW, 0);
    { const u8 D[]={0xC1,0xD0,0xB3,0xF6,0xCE,0xC4,0xBC,0xFE,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "cd <dir>", COLOR_YELLOW, 0);
    { const u8 D[]={0xD7,0xAA,0xBB,0xBB,0xC4,0xBF,0xC2,0xBC,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "mkdir <dir>", COLOR_YELLOW, 0);
    { const u8 D[]={0xB4,0xB4,0xBD,0xA8,0xC4,0xBF,0xC2,0xBC,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "add -n <n> <p>", COLOR_YELLOW, 0);
    { const u8 D[]={0xCC,0xED,0xBC,0xD3,0xC6,0xF4,0xB6,0xAF,0xCF,0xEE,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "remove <name>", COLOR_YELLOW, 0);
    { const u8 D[]={0xC9,0xBE,0xB3,0xFD,0xC6,0xF4,0xB6,0xAF,0xCF,0xEE,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "watch -n <name>", COLOR_YELLOW, 0);
    { const u8 D[]={0xB2,0xE9,0xBF,0xB4,0xC6,0xF4,0xB6,0xAF,0xCF,0xEE,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
    draw_text(g_cx+16, g_cy, "watch -a", COLOR_YELLOW, 0);
    { const u8 D[]={0xB2,0xE9,0xBF,0xB4,0xCB,0xF9,0xD3,0xD0,0x00}; draw_text(desc_x, g_cy, D, COLOR_LGRAY, 0); } g_cy += 24; cmd_scroll();
}

// ---- ver: 显示版本 ----
static void cmd_ver(void) {
    draw_text(g_cx, g_cy, "GRND v3.5 (UEFI x64)", COLOR_YELLOW, 0);
    g_cy += 24; cmd_scroll();
}

// ---- clear: 清屏 ----
static void cmd_clear(void) {
    fill(0, 50, g_w, g_h-50, COLOR_BG);
    g_cy = 60;
    g_cx = 28;
}

// ---- info: 系统信息 ----
static void cmd_info(void) {
    // "系统信息" (GB2312)
    { const u8 M[]={0xCF,0xB5,0xCD,0xB3,0xD0,0xC5,0xCF,0xA2,0x00}; cmd_print(M, COLOR_WHITE); }
    draw_text(g_cx, g_cy, "GOP: ", COLOR_WHITE, 0);
    if (gop_ok) {
        // "可用" (GB2312)
        const u8 OK[]={0xBF,0xC9,0xD3,0xC3,0x00};
        draw_text(g_cx+5*16, g_cy, OK, COLOR_YELLOW, 0);
    } else {
        // "不可用" (GB2312)
        const u8 NO[]={0xB2,0xBB,0xBF,0xC9,0xD3,0xC3,0x00};
        draw_text(g_cx+5*16, g_cy, NO, COLOR_RED, 0);
    }
    g_cy += 24; cmd_scroll();
    draw_text(g_cx, g_cy, "Res: ", COLOR_WHITE, 0);
    draw_dec(g_cx+5*16, g_cy, g_w, COLOR_YELLOW);
    draw_text(g_cx+15*16, g_cy, " x ", COLOR_WHITE, 0);
    draw_dec(g_cx+18*16, g_cy, g_h, COLOR_YELLOW);
    g_cy += 24; cmd_scroll();
    draw_text(g_cx, g_cy, "FB:  ", COLOR_WHITE, 0);
    draw_hex(g_cx+5*16, g_cy, gop_fb_base, COLOR_RED);
    g_cy += 24; cmd_scroll();
    draw_text(g_cx, g_cy, "CPU: x64", COLOR_WHITE, 0);
    g_cy += 24; cmd_scroll();
    draw_text(g_cx, g_cy, "Render: CPU soft (32bpp BGRA)", COLOR_WHITE, 0);
    g_cy += 24; cmd_scroll();
}

// ---- reboot: 重启 ----
static void cmd_reboot(void) {
    fill(0, 0, g_w, g_h, COLOR_BG);
    // "正在重启..." (GB2312)
    { const u8 M[]={0xD5,0xFD,0xD4,0xDA,0xD6,0xD8,0xC6,0xF4,0x2E,0x2E,0x2E,0x00}; u32 tw=text_w(M); draw_text((g_w-tw)/2, g_h/2, M, COLOR_YELLOW, 0); }
    for (volatile u32 d=0; d<5000000; d++) __asm__ volatile("pause");
    u64* st_ptr = (u64*)sys_ptr;
    u64* rt_services = (u64*)st_ptr[0x58/8];
    typedef __attribute__((ms_abi)) void (*reset_fn)(u32, u64, u32, void*);
    reset_fn rst = (reset_fn)rt_services[0x68/8];
    rst(0, 0, 0, 0); // EfiResetCold
}

// ---- shutdown: 关机 ----
static void cmd_shutdown(void) {
    fill(0, 0, g_w, g_h, COLOR_BG);
    // "正在关机..." (GB2312)
    { const u8 M[]={0xD5,0xFD,0xD4,0xDA,0xB9,0xD8,0xBB,0xFA,0x2E,0x2E,0x2E,0x00}; u32 tw=text_w(M); draw_text((g_w-tw)/2, g_h/2, M, COLOR_YELLOW, 0); }
    for (volatile u32 d=0; d<5000000; d++) __asm__ volatile("pause");
    u64* st_ptr = (u64*)sys_ptr;
    u64* rt_services = (u64*)st_ptr[0x58/8];
    typedef __attribute__((ms_abi)) void (*reset_fn)(u32, u64, u32, void*);
    reset_fn rst = (reset_fn)rt_services[0x68/8];
    rst(2, 0, 0, 0); // EfiResetShutdown
}

// ---- ls / dir: 列出当前目录文件 ----
static void cmd_ls(void) {
    if (!g_cur_dir) {
        // "错误: 文件系统不可用" (GB2312)
        const u8 E[]={0xB4,0xED,0xCE,0xF3,0x3A,0x20,0xCE,0xC4,0xBC,0xFE,0xCF,0xB5,0xCD,0xB3,0xB2,0xBB,0xBF,0xC9,0xD3,0xC3,0x00};
        cmd_print(E, COLOR_RED);
        return;
    }
    u64* file = (u64*)g_cur_dir;
    typedef __attribute__((ms_abi)) u64 (*read_fn)(void*, u64*, void*);
    typedef __attribute__((ms_abi)) u64 (*set_pos_fn)(void*, u64);
    read_fn rf = (read_fn)file[0x20/8]; // Read @ offset 0x20
    set_pos_fn sp = (set_pos_fn)file[0x38/8]; // SetPosition @ offset 0x38
    sp(file, 0); // 重置到目录开头

    // 读目录: 每次Read返回一个EFI_FILE_INFO
    u8 fbuf[512];
    while (1) {
        u64 sz = sizeof(fbuf);
        u64 s = rf(file, &sz, fbuf);
        if (s != 0 || sz == 0) break;
        // EFI_FILE_INFO: Attribute @ 0x48, FileName @ 0x50 (CHAR16[])
        u64 attr = *(u64*)(fbuf + 0x48);
        u16* name = (u16*)(fbuf + 0x50);
        u32 is_dir = (attr & 0x10) ? 1 : 0;
        if (is_dir) {
            // "[D] " (目录用黄色)
            draw_text(g_cx, g_cy, "[D] ", COLOR_YELLOW, 0);
            draw_utf16(g_cx+4*16, g_cy, name, COLOR_YELLOW);
        } else {
            // "[F] " (文件用白色)
            draw_text(g_cx, g_cy, "[F] ", COLOR_LGRAY, 0);
            draw_utf16(g_cx+4*16, g_cy, name, COLOR_WHITE);
        }
        g_cy += 24;
        cmd_scroll();
    }
}

// ---- cd <dir>: 切换目录 ----
static void cmd_cd(char* dir) {
    if (!dir) {
        // "用法: cd <目录>" (GB2312)
        const u8 U[]={0xD3,0xC3,0xB7,0xA8,0x3A,0x20,0x63,0x64,0x20,0x3C,0xC4,0xBF,0xC2,0xBC,0x3E,0x00};
        cmd_print(U, COLOR_LGRAY);
        return;
    }
    if (!g_cur_root) {
        const u8 E[]={0xB4,0xED,0xCE,0xF3,0x3A,0x20,0xCE,0xDE,0xCE,0xC4,0xBC,0xFE,0xCF,0xB5,0xCD,0xB3,0x00};
        cmd_print(E, COLOR_RED);
        return;
    }

    // 1. 规范化: 反斜杠转正斜杠
    path_normalize(dir);

    // 2. 构造目标绝对路径
    char target[256];
    if (dir[0] == '/') {
        // 绝对路径, 直接用 (去掉末尾多余的 /)
        my_strcpy(target, dir);
        u32 n = my_strlen(target);
        while (n > 1 && target[n-1] == '/') { target[n-1] = 0; n--; }
    } else if (dir[0] == '.' && dir[1] == '.' && (dir[2] == 0 || dir[2] == '/')) {
        // cd .. 或 cd ../xxx
        // 先复制当前路径
        my_strcpy(target, g_cur_path);
        // 处理每一段 ..
        char* p = dir;
        while (p[0]=='.' && p[1]=='.' && (p[2]==0 || p[2]=='/')) {
            path_pop(); // 临时修改 g_cur_path
            p += 2;
            if (p[0] == '/') p++;
        }
        my_strcpy(target, g_cur_path); // 保存 pop 后的路径
        // 追加剩余部分
        if (p[0]) {
            // 再把 g_cur_path 恢复
            my_strcpy(g_cur_path, target);
            path_append(p);
            my_strcpy(target, g_cur_path);
        }
    } else {
        // 相对路径
        my_strcpy(target, g_cur_path);
        u32 n = my_strlen(target);
        if (target[n-1] != '/') { target[n++] = '/'; target[n] = 0; }
        my_strcat(target, dir);
    }

    // 3. 用 root handle 打开绝对路径
    u64* root = (u64*)g_cur_root;
    typedef __attribute__((ms_abi)) u64 (*open_fn)(void*, void**, const u16*, u64, u64);
    open_fn of = (open_fn)root[0x08/8]; // Open @ offset 0x08 (root 的 Open)

    u16 wname[256];
    ascii_to_utf16(wname, target);

    void* new_handle = 0;
    u64 s = of(root, &new_handle, (const u16*)wname, 1, 0); // READ=1
    if (s != 0 || !new_handle) {
        // "错误: 目录不存在" (GB2312)
        const u8 E[]={0xB4,0xED,0xCE,0xF3,0x3A,0x20,0xC4,0xBF,0xC2,0xBC,0xB2,0xBB,0xB4,0xE6,0xD4,0xDA,0x00};
        cmd_print(E, COLOR_RED);
        return;
    }
    // 4. 关闭旧目录 (如果不是 root)
    if (g_cur_dir != g_cur_root) {
        typedef __attribute__((ms_abi)) u64 (*close_fn)(void*);
        close_fn cf = (close_fn)((u64*)g_cur_dir)[0x10/8];
        cf((void*)g_cur_dir);
    }
    // 5. 更新
    g_cur_dir = (u64)new_handle;
    my_strcpy(g_cur_path, target);

    // "成功" (GB2312)
    { const u8 OK[]={0xB3,0xC9,0xB9,0xA6,0x00};
      static u8 msg[260]; my_strcpy((char*)msg, "cd -> "); my_strcat((char*)msg, target);
      draw_text(g_cx, g_cy, msg, COLOR_WHITE, 0); draw_text(g_cx+text_w(msg), g_cy, OK, COLOR_YELLOW, 0);
      g_cy += 24; cmd_scroll(); }
}

// ---- mkdir <dir>: 创建目录 ----
static void cmd_mkdir(char* dir) {
    if (!dir) {
        // "用法: mkdir <目录>" (GB2312)
        const u8 U[]={0xD3,0xC3,0xB7,0xA8,0x3A,0x20,0x6D,0x6B,0x64,0x69,0x72,0x20,0x3C,0xC4,0xBF,0xC2,0xBC,0x3E,0x00};
        cmd_print(U, COLOR_LGRAY);
        return;
    }
    if (!g_cur_dir) {
        const u8 E[]={0xB4,0xED,0xCE,0xF3,0x3A,0x20,0xCE,0xDE,0xCE,0xC4,0xBC,0xFE,0xCF,0xB5,0xCD,0xB3,0x00};
        cmd_print(E, COLOR_RED);
        return;
    }
    u64* file = (u64*)g_cur_dir;
    typedef __attribute__((ms_abi)) u64 (*open_fn)(void*, void**, const u16*, u64, u64);
    open_fn of = (open_fn)file[0x08/8];

    u16 wname[128];
    ascii_to_utf16(wname, dir);

    void* new_handle = 0;
    // OpenMode=CREATE|READ|WRITE, Attributes=DIRECTORY(0x10)
    u64 s = of(file, &new_handle, (const u16*)wname, 0x8000000000000000ULL | 1 | 2, 0x10);
    if (s != 0 || !new_handle) {
        // "失败" (GB2312)
        const u8 F[]={0xCA,0xA7,0xB0,0xDC,0x00}; cmd_print(F, COLOR_RED);
        return;
    }
    // 关闭新创建的目录
    typedef __attribute__((ms_abi)) u64 (*close_fn)(void*);
    close_fn cf = (close_fn)((u64*)g_cur_dir)[0x10/8];
    cf(new_handle);
    // "成功" (GB2312)
    { const u8 OK[]={0xB3,0xC9,0xB9,0xA6,0x00};
      static u8 msg[160]; my_strcpy((char*)msg, "mkdir -> "); my_strcat((char*)msg, dir);
      draw_text(g_cx, g_cy, msg, COLOR_WHITE, 0); draw_text(g_cx+text_w(msg), g_cy, OK, COLOR_YELLOW, 0);
      g_cy += 24; cmd_scroll(); }
}

// ---- add -n <name> <path>: 添加启动项 ----
static void cmd_add(char* flag, char* name, char* path) {
    if (!flag || !str_eq(flag, "-n") || !name || !path) {
        // "用法: add -n <名字> <路径>" (GB2312)
        const u8 U[]={0xD3,0xC3,0xB7,0xA8,0x3A,0x20,0x61,0x64,0x64,0x20,0x2D,0x6E,0x20,0x3C,0xC3,0xFB,0xD7,0xD6,0x3E,0x20,0x3C,0xC2,0xB7,0xBE,0xB6,0x3E,0x00};
        cmd_print(U, COLOR_LGRAY);
        return;
    }
    // 构造变量名 "GRND_<name>"
    char var_ascii[140];
    my_strcpy(var_ascii, "GRND_");
    my_strcat(var_ascii, name);
    u16 var_name[140];
    ascii_to_utf16(var_name, var_ascii);

    u64* st = (u64*)sys_ptr;
    u64* rt = (u64*)st[0x58/8];
    typedef __attribute__((ms_abi)) u64 (*set_var_fn)(const u16*, void*, u32, u64, void*);
    set_var_fn sv = (set_var_fn)rt[0x58/8]; // SetVariable @ 0x58

    u32 path_len = my_strlen(path) + 1;
    u64 s = sv((const u16*)var_name, (void*)boot_var_guid, 0x07, path_len, (void*)path);
    if (s == 0) {
        // "成功" (GB2312)
        const u8 OK[]={0xB3,0xC9,0xB9,0xA6,0x00}; cmd_print(OK, COLOR_YELLOW);
    } else {
        // "失败" (GB2312)
        const u8 F[]={0xCA,0xA7,0xB0,0xDC,0x00}; cmd_print(F, COLOR_RED);
    }
}

// ---- remove <name>: 删除启动项 ----
static void cmd_remove(char* name) {
    if (!name) {
        // "用法: remove <名字>" (GB2312)
        const u8 U[]={0xD3,0xC3,0xB7,0xA8,0x3A,0x20,0x72,0x65,0x6D,0x6F,0x76,0x65,0x20,0x3C,0xC3,0xFB,0xD7,0xD6,0x3E,0x00};
        cmd_print(U, COLOR_LGRAY);
        return;
    }
    char var_ascii[140];
    my_strcpy(var_ascii, "GRND_");
    my_strcat(var_ascii, name);
    u16 var_name[140];
    ascii_to_utf16(var_name, var_ascii);

    u64* st = (u64*)sys_ptr;
    u64* rt = (u64*)st[0x58/8];
    typedef __attribute__((ms_abi)) u64 (*set_var_fn)(const u16*, void*, u32, u64, void*);
    set_var_fn sv = (set_var_fn)rt[0x58/8];

    // 删除变量: DataSize=0, Data=NULL
    u64 s = sv((const u16*)var_name, (void*)boot_var_guid, 0x07, 0, 0);
    if (s == 0) {
        const u8 OK[]={0xB3,0xC9,0xB9,0xA6,0x00}; cmd_print(OK, COLOR_YELLOW);
    } else {
        const u8 F[]={0xCA,0xA7,0xB0,0xDC,0x00}; cmd_print(F, COLOR_RED);
    }
}

// ---- watch -n <name>: 查看指定启动项 ----
static void cmd_watch_one(char* name) {
    if (!name) {
        // "用法: watch -n <名字>" (GB2312)
        const u8 U[]={0xD3,0xC3,0xB7,0xA8,0x3A,0x20,0x77,0x61,0x74,0x63,0x68,0x20,0x2D,0x6E,0x20,0x3C,0xC3,0xFB,0xD7,0xD6,0x3E,0x00};
        cmd_print(U, COLOR_LGRAY);
        return;
    }
    char var_ascii[140];
    my_strcpy(var_ascii, "GRND_");
    my_strcat(var_ascii, name);
    u16 var_name[140];
    ascii_to_utf16(var_name, var_ascii);

    u64* st = (u64*)sys_ptr;
    u64* rt = (u64*)st[0x58/8];
    typedef __attribute__((ms_abi)) u64 (*get_var_fn)(const u16*, void*, u32*, u64*, void*);
    get_var_fn gv = (get_var_fn)rt[0x48/8]; // GetVariable @ 0x48

    u8 vbuf[256];
    u64 sz = sizeof(vbuf);
    u32 attr = 0;
    u64 s = gv((const u16*)var_name, (void*)boot_var_guid, &attr, &sz, vbuf);
    if (s == 0) {
        // 显示 "name -> path"
        draw_text(g_cx, g_cy, name, COLOR_YELLOW, 0);
        u32 nx = my_strlen(name) * 16;
        draw_text(g_cx+nx, g_cy, " -> ", COLOR_WHITE, 0);
        draw_text(g_cx+nx+4*16, g_cy, vbuf, COLOR_LGRAY, 0);
        g_cy += 24; cmd_scroll();
    } else {
        // "未找到" (GB2312)
        const u8 NF[]={0xCE,0xB4,0xD5,0xD2,0xB5,0xBD,0x00}; cmd_print(NF, COLOR_RED);
    }
}

// ---- watch -a: 查看所有启动项 ----
static void cmd_watch_all(void) {
    u64* st = (u64*)sys_ptr;
    u64* rt = (u64*)st[0x58/8];
    typedef __attribute__((ms_abi)) u64 (*get_next_fn)(u64*, u16*, void*);
    typedef __attribute__((ms_abi)) u64 (*get_var_fn)(const u16*, void*, u32*, u64*, void*);
    get_next_fn gnn = (get_next_fn)rt[0x50/8]; // GetNextVariableName @ 0x50
    get_var_fn gv = (get_var_fn)rt[0x48/8];

    u16 name[128];
    name[0] = 0;
    u8 guid[16];
    u64 name_sz = sizeof(name);
    u32 found = 0;

    while (1) {
        u64 s = gnn(&name_sz, name, guid);
        if (s != 0) break; // EFI_NOT_FOUND 结束
        // 检查是否以"GRND_"开头
        if (name[0]=='G' && name[1]=='R' && name[2]=='N' && name[3]=='D' && name[4]=='_') {
            // 检查GUID
            int match = 1;
            for (int i = 0; i < 16; i++) {
                if (guid[i] != boot_var_guid[i]) { match = 0; break; }
            }
            if (match) {
                u8 vbuf[256];
                u64 sz = sizeof(vbuf);
                u32 attr = 0;
                u64 gs = gv((const u16*)name, (void*)boot_var_guid, &attr, &sz, vbuf);
                if (gs == 0) {
                    // 显示 name(去掉GRND_前缀) -> path
                    draw_utf16(g_cx, g_cy, name+5, COLOR_YELLOW);
                    draw_text(g_cx+20*16, g_cy, " -> ", COLOR_WHITE, 0);
                    draw_text(g_cx+24*16, g_cy, vbuf, COLOR_LGRAY, 0);
                    g_cy += 24; cmd_scroll();
                    found++;
                }
            }
        }
        name_sz = sizeof(name); // 重置buffer大小供下次调用
    }
    if (found == 0) {
        // "无启动项" (GB2312)
        const u8 N[]={0xCE,0xDE,0xC6,0xF4,0xB6,0xAF,0xCF,0xEE,0x00}; cmd_print(N, COLOR_LGRAY);
    } else {
        // "共 N 项"
        const u8 T[]={0xB9,0xB2,0x00}; // "共"
        draw_text(g_cx, g_cy, T, COLOR_WHITE, 0);
        draw_dec(g_cx+2*16, g_cy, found, COLOR_YELLOW);
        const u8 X[]={0xCF,0xEE,0x00}; // "项"
        draw_text(g_cx+2*16+10*16, g_cy, X, COLOR_WHITE, 0);
        g_cy += 24; cmd_scroll();
    }
}

// ---- 命令调度, 返回1=退出shell ----
static int cmd_exec(char* line) {
    char* end = 0;
    char* cmd = next_token(line, &end);
    if (!cmd) return 0;

    if (str_eq(cmd, "help"))      cmd_help();
    else if (str_eq(cmd, "ver"))  cmd_ver();
    else if (str_eq(cmd, "clear"))cmd_clear();
    else if (str_eq(cmd, "info")) cmd_info();
    else if (str_eq(cmd, "reboot"))cmd_reboot();
    else if (str_eq(cmd, "shutdown"))cmd_shutdown();
    else if (str_eq(cmd, "exit")) return 1;
    else if (str_eq(cmd, "ls") || str_eq(cmd, "dir")) cmd_ls();
    else if (str_eq(cmd, "cd")) {
        char* a = next_token(end, &end);
        cmd_cd(a);
    } else if (str_eq(cmd, "mkdir")) {
        char* a = next_token(end, &end);
        cmd_mkdir(a);
    } else if (str_eq(cmd, "add")) {
        char* f = next_token(end, &end);
        char* n = next_token(end, &end);
        char* p = next_token(end, &end);
        cmd_add(f, n, p);
    } else if (str_eq(cmd, "remove")) {
        char* a = next_token(end, &end);
        cmd_remove(a);
    } else if (str_eq(cmd, "watch")) {
        char* f = next_token(end, &end);
        if (f && str_eq(f, "-a")) cmd_watch_all();
        else if (f && str_eq(f, "-n")) {
            char* n = next_token(end, &end);
            cmd_watch_one(n);
        } else {
            // "用法: watch -a | watch -n <名字>" (GB2312)
            const u8 U[]={0xD3,0xC3,0xB7,0xA8,0x3A,0x20,0x77,0x61,0x74,0x63,0x68,0x20,0x2D,0x61,0x20,0x7C,0x20,0x77,0x61,0x74,0x63,0x68,0x20,0x2D,0x6E,0x20,0x3C,0xC3,0xFB,0xD7,0xD6,0x3E,0x00};
            cmd_print(U, COLOR_LGRAY);
        }
    } else {
        // "未知命令: " (GB2312)
        const u8 E[]={0xCE,0xB4,0xD6,0xAA,0xC3,0xFC,0xC1,0xEE,0x3A,0x20,0x00};
        draw_text(g_cx, g_cy, E, COLOR_RED, 0);
        draw_text(g_cx+text_w(E), g_cy, (const u8*)cmd, COLOR_RED, 0);
        g_cy += 24; cmd_scroll();
    }
    return 0;
}

// ---- 主命令行循环 ----
static void cmd_shell(void) {
    // ---- 初始化 ----
    fill(0, 0, g_w, g_h, COLOR_BG);
    fill(0, 0, g_w, 48, 0xFF0B5394);
    fill(0, 48, g_w, 2, COLOR_YELLOW);
    // "GRND 命令行" (GB2312)
    { const u8 T[]={0x47,0x52,0x4E,0x44,0x20,0xC3,0xFC,0xC1,0xEE,0xD0,0xD0,0x00}; u32 tw=text_w(T); draw_text((g_w-tw)/2, 16, T, COLOR_WHITE, 0); }

    // ---- 返回按钮 (右上角) ----
    u32 btn_w = 16*6 + 16; // "返回"2字(32)+空格+边框, 用 14*16+16
    btn_w = 14*16 + 16;
    u32 btn_x = g_w - btn_w - 8;
    u32 btn_y = 8;
    u32 btn_h = 32;
    u32 btn_focus = 0; // TAB选中状态

    // "输入 help 查看命令列表" (GB2312)
    { const u8 H[]={0xCA,0xE4,0xC8,0xEB,0x20,0x68,0x65,0x6C,0x70,0x20,0xB2,0xE9,0xBF,0xB4,0xC3,0xFC,0xC1,0xEE,0xC1,0xD0,0xB1,0xED,0x00};
      draw_text(28, 60, H, COLOR_LGRAY, 0); }

    // 获取第一个可用文件系统根目录
    g_cur_root = cmd_get_first_root();
    g_cur_dir = g_cur_root;
    g_cur_path[0] = '/'; g_cur_path[1] = 0; // 初始路径: /

    // ---- 命令历史 (10条) ----
    #define CMD_HIST_MAX 10
    char cmd_hist[CMD_HIST_MAX][128];
    u32 cmd_hist_cnt = 0;
    u32 cmd_hist_cur = 0; // 当前浏览的历史索引
    u32 cmd_hist_browsing = 0; // 是否在浏览历史

    g_cx = 28;
    g_cy = 90;
    u8 buf[128];
    u32 len = 0;
    u32 input_cx = g_cx + prompt_pixel_width();

    // 绘返回按钮
    #define BTN_NORMAL_BG 0xFF2D2D30
    #define BTN_FOCUS_BG  0xFF094771
    #define BTN_FOCUS_BR  0xFF007ACC
    #define draw_btn() do { \
        if (btn_focus) { fill(btn_x, btn_y, btn_w, btn_h, BTN_FOCUS_BG); rect(btn_x, btn_y, btn_w, btn_h, BTN_FOCUS_BR); } \
        else { fill(btn_x, btn_y, btn_w, btn_h, BTN_NORMAL_BG); rect(btn_x, btn_y, btn_w, btn_h, 0xFF3F3F46); } \
        { const u8 R[]={0xB7,0xB5,0xBB,0xD8,0x00}; /* 返回 */ u32 tw2 = text_w(R); \
          draw_text(btn_x + (btn_w - tw2)/2, btn_y + (btn_h-16)/2, R, (btn_focus)?COLOR_WHITE:COLOR_LGRAY, 0); } \
    } while(0)
    draw_btn();

    draw_prompt(g_cx, g_cy);

    // 强制鼠标刷新 (第一次绘制光标在屏幕中央)
    g_omx = 0xFFFFFFFF;
    mouse_refresh();

    while (1) {
        // 1. 键盘优先
        u32 key = efi_read_key();
        if (key) {
            u16 scan = key >> 16;
            u16 ch = key & 0xFFFF;

        // ESC退出
        if (scan == 0x17) return;

        // TAB 切换焦点到返回按钮 / 回到输入
        if (ch == 0x09) { // TAB
            btn_focus = btn_focus ? 0 : 1;
            draw_btn();
            continue;
        }

        if (ch == 0x0D) { // 回车
            // 如果焦点在返回按钮
            if (btn_focus) return;
            // 否则执行命令
            buf[len] = 0;
            // 保存到历史
            if (len > 0) {
                u32 hi = cmd_hist_cnt;
                if (hi >= CMD_HIST_MAX) { // 满了, 左移
                    for (u32 _i = 1; _i < CMD_HIST_MAX; _i++)
                        my_strcpy(cmd_hist[_i-1], cmd_hist[_i]);
                    hi = CMD_HIST_MAX - 1;
                } else cmd_hist_cnt++;
                my_strcpy(cmd_hist[hi], (char*)buf);
                cmd_hist_browsing = 0;
            }
            g_cy += 24;
            g_cx = 28;
            cmd_scroll();

            if (len > 0) {
                if (cmd_exec((char*)buf)) return;
            }

            cmd_scroll();
            // 显示新提示符 (带路径)
            draw_prompt(g_cx, g_cy);
            input_cx = g_cx + prompt_pixel_width();
            len = 0;
        } else if (scan == 0x06) { // 上 (ScanCode=6 是 UP, 注意之前用的是 0x01, 实际要检查 UEFI 定义)
            if (btn_focus) continue;
            // 上一条历史命令
            if (cmd_hist_cnt == 0) continue;
            if (!cmd_hist_browsing) { cmd_hist_cur = cmd_hist_cnt - 1; cmd_hist_browsing = 1; }
            else if (cmd_hist_cur > 0) cmd_hist_cur--;
            my_strcpy((char*)buf, cmd_hist[cmd_hist_cur]);
            len = my_strlen((char*)buf);
            fill(g_cx, g_cy, g_w - g_cx - 20, 16, COLOR_BG);
            draw_prompt(g_cx, g_cy);
            input_cx = g_cx + prompt_pixel_width();
            for (u32 _k=0;_k<len;_k++) { u8 s[2]={buf[_k],0}; draw_text(input_cx,g_cy,s,COLOR_WHITE,0); input_cx += 16; }
        } else if (scan == 0x07) { // 下 (DOWN)
            if (btn_focus) continue;
            if (!cmd_hist_browsing) continue;
            if (cmd_hist_cur + 1 < cmd_hist_cnt) cmd_hist_cur++;
            else { cmd_hist_browsing = 0; len = 0; buf[0] = 0; }
            fill(g_cx, g_cy, g_w - g_cx - 20, 16, COLOR_BG);
            draw_prompt(g_cx, g_cy);
            input_cx = g_cx + prompt_pixel_width();
            if (cmd_hist_browsing) {
                my_strcpy((char*)buf, cmd_hist[cmd_hist_cur]);
                len = my_strlen((char*)buf);
                for (u32 _k=0;_k<len;_k++) { u8 s[2]={buf[_k],0}; draw_text(input_cx,g_cy,s,COLOR_WHITE,0); input_cx += 16; }
            }
        } else if (ch == 0x08) { // 退格
            if (btn_focus) continue;
            if (len > 0) {
                len--;
                input_cx -= 16;
                fill(input_cx, g_cy, 16, 16, COLOR_BG);
            }
        } else if (ch >= 0x20 && ch < 0x7F) {
            if (btn_focus) continue;
            if (len < 127) {
                buf[len++] = (u8)ch;
                u8 s[2] = {(u8)ch, 0};
                draw_text(input_cx, g_cy, s, COLOR_WHITE, 0);
                input_cx += 16;
            }
        }
        } else {
            mouse_refresh();
            __asm__ volatile("pause");
        }

        // 鼠标点击返回按钮 (仅在无键盘输入时)
        if (g_mouse_left) {
            u32 mx = g_mx, my2 = g_my;
            if (mx >= btn_x && mx < btn_x + btn_w && my2 >= btn_y && my2 < btn_y + btn_h) {
                while (g_mouse_left) mouse_refresh();
                return;
            }
        }
    }
    #undef CMD_HIST_MAX
    #undef BTN_NORMAL_BG
    #undef BTN_FOCUS_BG
    #undef BTN_FOCUS_BR
}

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
    efi_print_cstr("Hello from kmain\n");
    for (;;) {
        __asm__ volatile("hlt");
    }
}
