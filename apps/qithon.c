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
 * GRND qithon 运行时 v1 (阶段 5) — C 树遍历解释器
 *
 * 按 docs/QITHON-LANG.md 实现:
 *   源码(.jky 文本) → 词法 → AST → 直接遍历执行 (不发射字节码)
 *
 * 双模式构建:
 *   1) 宿主机自测:  gcc -DQITHON_HOST_TEST qithon.c && ./a.out demo.jky
 *      (走 stdio, 用于在构建机上先验证解释器逻辑)
 *   2) GRND 用户进程: x86_64 gcc -ffreestanding -nostdlib -T user.ld
 *      加载到 0x400000 多页代码区, 经 SYS_open/read 读脚本,
 *      SYS_write 输出串口, SYS_exit 结束 (内核须支持 128 页程序)
 *
 * v1 范围: 让/把..丢入/转换为/定义+调用/如果/否则如果/否则/当/对于/
 *   返回/跳出/继续/丢出/借用 + 算术/比较/逻辑 + 数组 + 内建函数。
 * v1.1 (阶段 6): GUI 原语 (创建名为/设置/在..里边绘制/显示/清空) 映射
 *   SYS_win_* syscall; 目录列举/读文件/运行文件/退出; exec 参数页。
 * v1.2 (阶段 8): 桌面环境 —— 无框窗口/背景颜色/按钮宽度 + 让出/启动应用/查子进程。
 *   仍未接入: 试试/捕获(异常), 问(输入), 输入框控件。
 * ============================================================ */
#ifdef QITHON_HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#endif

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long long  u64;
typedef long long      i64;
typedef double         f64;

/* 阶段 7 起: GUI 文本 UTF-8 直传内核 (内核自研 TTF 字体引擎), 删 GB2312 转换。 */

/* ---- 容量 (静态池, 双模式一致; 总 bss 预算 ~330KB, 代码区 128 页内) ---- */
#define SRC_MAX     32768   /* 源码缓冲 */
#define TOK_MAX     2048    /* 词法记号 */
#define NODE_MAX    2048    /* AST 节点 */
#define STR_MAX     32768   /* 字符串池 (只增不减, v1 接受泄漏) */
#define GLOB_MAX    256     /* 全局变量 */
#define FRAME_MAX   16      /* 调用层数 */
#define VARS_PER_FR 24      /* 每层局部变量 */
#define FUNC_MAX    64      /* 函数表 */
#define ARR_MAX     64      /* 数组池 */
#define ARR_ITEMS   16      /* 单数组容量 */
#define ARG_MAX     16      /* 调用实参上限 */
#define NAME_MAX    48      /* 名字字节上限 */

static char g_src[SRC_MAX];
static int  g_src_len;

/* ---- 平台层前置声明 ---- */
static void q_out(const char *s, int len);
static void q_exit(int code);
static void q_fail(const char *what, const char *detail, u32 line);
static void q_fail_n(const char *what, const char *pre, u32 off, u32 len,
                     const char *post, u32 line);
#ifndef QITHON_HOST_TEST
static u64 q_rdtsc(void);
#endif
static void q_sout(const char *s);   /* 按实际字节长度输出 (中文安全) */

/* ---- 阶段 6 平台桥: 内核=syscall / 宿主=打印桩 (实现见文件尾平台层) ----
 * GUI 桥接手 UTF-8 文本, 内核侧先转 GB2312 再进 syscall (fb 只认 GB2312) */
static long q_dir_count(const char *prefix);
static long q_dir_item(long idx, char *buf, int cap);
static long q_read_file(const char *path, char *buf, int cap);
static long q_run_file(const char *path);
static long q_gui_create(const char *utf8, int w, int h);
static long q_gui_title(long win, const char *utf8);
static long q_gui_size(long win, int w, int h);
static long q_gui_label(long win, long xy, const char *utf8);
static long q_gui_button(long win, long xyw, const char *utf8);
static long q_gui_settext(long ctrl, const char *utf8);
static long q_gui_poll(void);
static long q_gui_clear(long win);
static long q_gui_hover(long ctrl_id);   /* 阶段 8.14: 检测按钮悬停 */
static long q_gui_reset(void);
/* 阶段 8: 桌面环境桥 (spawn/等待/涂色/无框窗口) */
static void q_yield(void);
static long q_spawn(const char *script);
static long q_check_child(long pid);
static long q_gui_paint(long win, long color);
/* 阶段 8.1: 右键菜单/自适应布局桥 */
static long q_ev_info(void);
static long q_win_close(long win);
static long q_win_at(long win, long x, long y);
static long q_screen(void);
/* 阶段 8.2: 菜单项/图标/选中 桥 */
static long q_gui_menuitem(long win, long xyw, const char *utf8);
static long q_gui_icon(long win, long xyc, const char *utf8);
#ifndef QITHON_HOST_TEST
static long q_time_ticks(void);
#endif

/* ---- 小型内存工具 (双模式共用, host 模式不碰 libc) ---- */
static void q_memset(void *d, int c, int n) {
    u8 *p = (u8 *)d;
    for (int i = 0; i < n; i++) p[i] = (u8)c;
}
static void q_memcpy(void *d, const void *s, int n) {
    u8 *p = (u8 *)d; const u8 *q = (const u8 *)s;
    for (int i = 0; i < n; i++) p[i] = q[i];
}
static int q_memcmp(const void *a, const void *b, int n) {
    const u8 *p = (const u8 *)a, *q = (const u8 *)b;
    for (int i = 0; i < n; i++) { if (p[i] != q[i]) return p[i] < q[i] ? -1 : 1; }
    return 0;
}
static int q_strlen(const char *s) {
    int n = 0; while (s[n]) n++; return n;
}
static int q_strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}
static void q_sout(const char *s) { q_out(s, q_strlen(s)); }
/* 12-12d: 零池分配数字打印 (栈buf+翻转; 诊断/心跳专用 —— q_fmt_i 走池,
 * 循环或池满路径里用它 = 池泄漏/递归自爆, 10-31g 与 12-13 两案之训) */
static void q_out_num(i64 v) {
    char nb[24]; int nn = 0;
    if (v < 0) { q_out("-", 1); v = -v; }
    if (v == 0) nb[nn++] = '0';
    while (v > 0 && nn < 22) { nb[nn++] = (char)('0' + (v % 10)); v /= 10; }
    /* nb 是低位在前, 就地翻转 */
    for (int i = 0; i < nn / 2; i++) {
        char t = nb[i]; nb[i] = nb[nn - 1 - i]; nb[nn - 1 - i] = t;
    }
    q_out(nb, nn);
}

/* freestanding 下 gcc 可能对结构体拷贝/清零发出 memset/memcpy 调用, 补齐符号 */
#ifndef QITHON_HOST_TEST
void *memset(void *d, int c, unsigned long n) { q_memset(d, c, (int)n); return d; }
void *memcpy(void *d, const void *s, unsigned long n) { q_memcpy(d, s, (int)n); return d; }
int memcmp(const void *a, const void *b, unsigned long n) { return q_memcmp(a, b, (int)n); }
#endif

/* ---- 字符串池 + GC (10-17) ----
 * 布局: [hdr 4B: 高16=mark/1 活, 低24=块长][字符串\0]
 * 策略: 保守 mark-sweep, 不压实 (指针永不动, 无悬垂风险) ——
 *   分配失败时自动 GC; 之后仍失败才报"池满"。
 *   sweep 把死块挂 free 链 (best-fit); 分配优先走 free 链再走 top。
 * 根集: g_glob 变量表 + AST 字面量 (g_nodes[].lit) + 数组 items +
 *       窗口文本内核静态池不在此 (那是内核侧自己的拷贝)。
 * 10-16 背景: 连接() 长循环把池撑爆崩溃 (锁屏"莫名跳登录"总根源),
 * 本机制让泄漏可自愈, 脚本随便创建字符串不再溢出。 */
static char g_strs[STR_MAX];
static int  g_strs_top;
static u32  g_str_allocs;      /* 分配计数 (触发闲时主动 GC) */
static u32  g_str_gc_runs;     /* GC 次数 (串口可观测, 调试用) */
#define STR_HDR   4            /* mark 活位(0x80000000) | len(低24位) */
#define STR_MARK  0x80000000u

static u32 sh_len(const char *sp) { u32 v; q_memcpy(&v, sp - STR_HDR, 4); return v & 0xFFFFFF; }
static int sh_alive(const char *sp) { u32 v; q_memcpy(&v, sp - STR_HDR, 4); return (v & STR_MARK) != 0; }
static void sh_setmark(char *sp) { u32 v; q_memcpy(&v, sp - STR_HDR, 4); v |= STR_MARK; q_memcpy(sp - STR_HDR, &v, 4); }
static void sh_clearmark(char *sp) { u32 v; q_memcpy(&v, sp - STR_HDR, 4); v &= ~STR_MARK; q_memcpy(sp - STR_HDR, &v, 4); }

/* free 链 (不压实): 死块按地址序串成链, 分配 best-fit */
#define STR_FREES 256
static char *g_free_blk[STR_FREES];   /* 块数据区指针 (sp) */
static u32   g_free_len[STR_FREES];
static int   g_free_n;

/* qval/GC 本体均定义在后 (g_glob 区); 此处仅声明 gc_collect 供 q_strdup */
static void gc_collect(void);
static char *q_fmt_i(i64 v);   /* 10-31g: q_strdup 池满诊断用 (定义在格式化区) */
static char *q_strdup(const char *p, int len) {
    if (len < 0) len = q_strlen(p);
    if (len > 0xFFFF) len = 0xFFFF;               /* 块长上限 (24位字段足够, 防御) */
    /* best-fit free 链 */
    for (int i = 0; i < g_free_n; i++) {
        u32 cap = sh_len(g_free_blk[i]);
        if (cap >= (u32)len && (cap - (u32)len) < 64) {   /* 碎片容忍: 残 <64 直接用 */
            char *d = g_free_blk[i];
            g_free_blk[i] = g_free_blk[--g_free_n];
            g_free_len[i] = g_free_len[g_free_n];
            q_memcpy(d, p, len);
            d[len] = 0;
            u32 h = STR_MARK | (u32)len;          /* 复用块保持本长 (cap 留在头部, 不再记录) */
            /* 注: 复用块头部 len 改为当前 len; 下一轮 sweep 按新的 len 走 */
            q_memcpy(d - STR_HDR, &h, 4);
            g_str_allocs++;
            return d;
        }
    }
    if (g_strs_top + STR_HDR + len + 1 > STR_MAX) {
        gc_collect();                              /* 池满: 自动回收再试 */
        for (int i = 0; i < g_free_n; i++) {
            u32 cap = sh_len(g_free_blk[i]);
            if (cap >= (u32)len && (cap - (u32)len) < 64) {
                char *d = g_free_blk[i];
                g_free_blk[i] = g_free_blk[--g_free_n];
                g_free_len[i] = g_free_len[g_free_n];
                q_memcpy(d, p, len);
                d[len] = 0;
                u32 h = STR_MARK | (u32)len;
                q_memcpy(d - STR_HDR, &h, 4);
                g_str_allocs++;
                return d;
            }
        }
        if (g_strs_top + STR_HDR + len + 1 > STR_MAX) {
            /* 12-12d: 池满诊断防递归 —— 诊断自身 q_fmt_i 也走池 → 池满时
             * 无限递归+压栈 → 栈溢出 #PF 整机冻结 (用户实报"多按几次输入框
             * 死机", 串口实锤嵌套"池满诊断: top=池满诊断: ..."自爆)。
             * 改 q_out_num (栈buf, 零池分配) + 重入门闩。 */
            static int in_oom = 0;
            if (!in_oom) {
                in_oom = 1;
                q_sout("[qithon] 池满诊断: top=");
                q_out_num((i64)g_strs_top);
                q_sout(" free_n="); q_out_num((i64)g_free_n);
                q_sout(" gc=");     q_out_num((i64)g_str_gc_runs);
                q_sout(" req=");    q_out_num((i64)len);
                q_sout("\n");
            }
            q_fail("运行错误", "字符串内存池已满 (GC 后仍不足)", 0);
        }
    }
    char *d = g_strs + g_strs_top + STR_HDR;
    u32 h = STR_MARK | (u32)len;
    q_memcpy(g_strs + g_strs_top, &h, 4);
    q_memcpy(d, p, len);
    d[len] = 0;
    g_strs_top += STR_HDR + len + 1;
    g_str_allocs++;
    /* 闲时主动 GC: 每 8192 次分配清一波 (池用量 < 60% 时才值得) */
    if ((g_str_allocs & 8191) == 0 &&
        g_strs_top < STR_MAX * 6 / 10)
        gc_collect();
    return d;
}
static char *q_sdup0(const char *s) { return q_strdup(s, q_strlen(s)); }

/* ---- 值模型 (见 QITHON-LANG.md 第 7 节) ---- */
typedef enum { Q_NONE = 0, Q_INT, Q_FLOAT, Q_BOOL, Q_STR, Q_ARR, Q_FUNC } qtype;
typedef struct {
    u8 type;
    union { i64 i; f64 f; u8 b; char *s; void *arr; u32 fn; } as;
} qval;

typedef struct { u16 len, cap; qval items[ARR_ITEMS]; } qarr;
static qarr g_arrs[ARR_MAX];
static int  g_arr_used;

static qval qnone(void) { qval v; v.type = Q_NONE; v.as.i = 0; return v; }
static qval qint(i64 x) { qval v; v.type = Q_INT; v.as.i = x; return v; }
static qval qfloat(f64 x) { qval v; v.type = Q_FLOAT; v.as.f = x; return v; }
static qval qbool(int b) { qval v; v.type = Q_BOOL; v.as.b = (u8)(b ? 1 : 0); return v; }
static qval qstr(char *s) { qval v; v.type = Q_STR; v.as.s = s; return v; }

static qarr *arr_new(void) {
    if (g_arr_used >= ARR_MAX) q_fail("运行错误", "数组池已满", 0);
    qarr *a = &g_arrs[g_arr_used++];
    a->len = 0; a->cap = ARR_ITEMS;
    return a;
}
static void arr_push(qarr *a, qval v) {
    if (a->len >= a->cap) q_fail("运行错误", "数组元素超过上限 16", 0);
    a->items[a->len++] = v;
}

/* ---- 词法 ---- */
enum { T_EOF = 0, T_NUM, T_STR, T_IDENT, T_KW };
enum {
    K0 = 0,
    K_LET, K_TOSS, K_INTO, K_EQ, K_CONV, K_DEF, K_END, K_IF, K_ELSE, K_ELSEIF,
    K_WHILE, K_FOR, K_IN, K_RETURN, K_BREAK, K_CONT, K_PRINT, K_ASK, K_TO,
    K_IMPORT, K_FROM, K_TRUE, K_FALSE, K_NUL,
    K_TRY, K_CATCH, K_FIN,
    K_ADD, K_SUB, K_MUL, K_DIV, K_MOD, K_POW,
    K_GT, K_GEQ, K_LT, K_LEQ, K_NE,
    K_AND, K_OR, K_NOT,
    K_TINT, K_TFLOAT, K_TSTR, K_TBOOL,
    K_LP, K_RP, K_COMMA, K_LB, K_RB,
    /* 阶段 6: GUI 短语关键字 (KWS 表里按字节长度降序插入)
     * 阶段 8: 无框窗口/背景颜色/宽度 + 让出等 natives
     * 阶段 8.2: 菜单项/图标/网格/颜色 */
    K_WCREATE, K_WENDV, K_WSET, K_WTITLE, K_WSIZE, K_WLBL, K_WBTN,
    K_WBIND, K_WFONT, K_WNAME, K_WCLR, K_WCTRLS, K_WSHOW, K_WPACK,
    K_WPLAIN, K_WBG, K_WWIDTH,
    K_WRC, K_WEMPTY, K_WKEY,   /* 8.1: 右键/空白; 8.7: 按键事件 */
    K_WMENUITEM, K_WICON, K_WGRID, K_WICOLOR,  /* 阶段 8.2: 菜单项/图标/网格/颜色 */
    K_WEI, K_LINKUI,           /* 8.13: 为 X 连接界面(路径) */
    K_CLRSCREEN, K_RELOADUI,   /* 8.14: 清除屏幕() / 重新加载(路径) */
    K_CREATELAYER,             /* 8.14: 创建图层 变量(路径,层名) */
    K_DETECT, K_HOVER, K_CLICKED, K_EXEC,  /* 8.14: 检测按钮 x ... 执行 f() */
    K_WVSCROLL,                /* 8.15: 在 X 里边绘制滚动条 (纵, 高度) */
    K_WRES                     /* 8.17: 设置 X 的窗口拉伸等于 真/假 */
};

typedef struct { const char *s; u8 len; u8 id; } kwent;
/* 按字节长度降序排列: 最长优先匹配 (大于等于 先于 大于)。
 * 阶段 6 GUI 短语插入同规则: 24B 里边绘制..显示 / 21B 的窗口..等于 /
 * 18B 绑定点击事件 / 15B 字体大小为 / 12B 创建名为,的主窗口,自动布局 /
 * 9B 命名为,的控件 / 6B 设置,显示,清空。
 * len 字段即 memcmp 长度, 必须等于实际 UTF-8 字节数 (标错 = 永不匹配) */
static const kwent KWS[] = {
    {"鼠标是否悬停在上边", 27, K_HOVER},   /* 8.14: 检测按钮 x 鼠标是否... */
    {"里边绘制菜单项显示", 27, K_WMENUITEM},
    {"鼠标是否点击了它", 24, K_CLICKED},   /* 8.14 */
    {"里边绘制标签显示", 24, K_WLBL},
    {"里边绘制按钮显示", 24, K_WBTN},
    {"里边绘制图标显示", 24, K_WICON},
    {"的窗口标题等于", 21, K_WTITLE},
    {"的窗口大小等于", 21, K_WSIZE},
    {"的背景颜色等于", 21, K_WBG},
    {"的右键事件等于", 21, K_WRC},
    {"的空白点击等于", 21, K_WEMPTY},
    {"的按键事件等于", 21, K_WKEY},
    {"的图标网格等于", 21, K_WGRID},
    {"里边绘制滚动条", 21, K_WVSCROLL},   /* 8.15 */
    {"的窗口拉伸等于", 21, K_WRES},       /* 8.17 */
    {"绑定点击事件", 18, K_WBIND},
    {"字体大小为", 15, K_WFONT},
    {"的无框窗口", 15, K_WPLAIN},
    {"否则如果", 12, K_ELSEIF}, {"无论如何", 12, K_FIN},
    {"大于等于", 12, K_GEQ},    {"小于等于", 12, K_LEQ},
    {"创建名为", 12, K_WCREATE},
    {"的主窗口", 12, K_WENDV},
    {"自动布局", 12, K_WPACK},
    {"连接界面", 12, K_LINKUI},   /* 阶段 8.13 */
    {"清除屏幕", 12, K_CLRSCREEN},  /* 8.14 */
    {"重新加载", 12, K_RELOADUI},   /* 8.14 */
    {"创建图层", 12, K_CREATELAYER}, /* 8.14 */
    {"检测按钮", 12, K_DETECT},     /* 8.14 */
    {"转换为", 9, K_CONV},      {"不等于", 9, K_NE},
    {"浮点数", 9, K_TFLOAT},    {"布尔值", 9, K_TBOOL},
    {"字符串", 9, K_TSTR},
    {"命名为", 9, K_WNAME},      {"的控件", 9, K_WCTRLS},
    {"丢入", 6, K_INTO},   {"等于", 6, K_EQ},   {"结束", 6, K_END},
    {"定义", 6, K_DEF},    {"如果", 6, K_IF},  {"否则", 6, K_ELSE},
    {"对于", 6, K_FOR},    {"返回", 6, K_RETURN}, {"跳出", 6, K_BREAK},
    {"丢出", 6, K_PRINT},  {"捕获", 6, K_CATCH}, {"借用", 6, K_IMPORT},
    {"取余", 6, K_MOD},    {"大于", 6, K_GT},  {"小于", 6, K_LT},
    {"不是", 6, K_NOT},    {"或者", 6, K_OR},  {"试试", 6, K_TRY},
    {"整数", 6, K_TINT},
    {"设置", 6, K_WSET},   {"显示", 6, K_WSHOW}, {"清空", 6, K_WCLR},
    {"宽度", 6, K_WWIDTH}, {"颜色", 6, K_WICOLOR}, {"执行", 6, K_EXEC},
    {"让", 3, K_LET},   {"把", 3, K_TOSS},  {"当", 3, K_WHILE},
    {"在", 3, K_IN},    {"真", 3, K_TRUE}, {"假", 3, K_FALSE},
    {"空", 3, K_NUL},   {"和", 3, K_AND},   {"加", 3, K_ADD},
    {"减", 3, K_SUB},   {"乘", 3, K_MUL},   {"除", 3, K_DIV},
    {"幂", 3, K_POW},   {"问", 3, K_ASK},   {"给", 3, K_TO},
    {"为", 3, K_WEI},   {"从", 3, K_FROM},
};

static const kwent *kw_match(const char *p, int rem) {
    int cnt = (int)(sizeof(KWS) / sizeof(KWS[0]));
    for (int i = 0; i < cnt; i++) {
        if ((int)KWS[i].len <= rem && q_memcmp(p, KWS[i].s, KWS[i].len) == 0)
            return &KWS[i];
    }
    return 0;
}

static int utf8_len(u8 c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 0;
}

/* ---- 阶段 6: UTF-8 -> GB2312 ----
 * 逐字符查表转换; ASCII 直通; 查不到的字符用 '?' (内核池里不会出现乱码)。
 * 返回 dst 字节长度。 */
typedef struct {
    u8 kind; u8 kw; u32 line;
    u32 off; u32 len;            /* 名字/文本在源码中的字节范围 */
    i64 i; f64 f; u8 isf;        /* 数值 */
} tok_t;
static tok_t g_toks[TOK_MAX];
static int g_tok_n;

static int is_ascii_id(u8 c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static void lex(void) {
    int pos = 0, line = 1;
    g_tok_n = 0;
    while (pos < g_src_len) {
        u8 c = (u8)g_src[pos];
        if (c == '\n') { line++; pos++; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { pos++; continue; }
        if (c == '#') { while (pos < g_src_len && g_src[pos] != '\n') pos++; continue; }
        if (g_tok_n >= TOK_MAX - 1) q_fail("词法错误", "记号数超过上限", (u32)line);
        if (c == '"') {
            pos++;
            u32 off = (u32)pos;
            while (pos < g_src_len && g_src[pos] != '"' && g_src[pos] != '\n') pos++;
            if (pos >= g_src_len || g_src[pos] != '"')
                q_fail("词法错误", "字符串未闭合", (u32)line);
            tok_t *t = &g_toks[g_tok_n++];
            q_memset(t, 0, sizeof(*t));
            t->kind = T_STR; t->line = (u32)line;
            t->off = off; t->len = (u32)(pos - off);
            pos++;
            continue;
        }
        if (c >= '0' && c <= '9') {
            i64 iv = 0; int isf = 0; f64 fv = 0;
            while (pos < g_src_len && g_src[pos] >= '0' && g_src[pos] <= '9') {
                iv = iv * 10 + (g_src[pos] - '0'); pos++;
            }
            if (pos + 1 < g_src_len && g_src[pos] == '.' &&
                g_src[pos + 1] >= '0' && g_src[pos + 1] <= '9') {
                isf = 1; pos++;
                f64 scale = 0.1; fv = (f64)iv;
                while (pos < g_src_len && g_src[pos] >= '0' && g_src[pos] <= '9') {
                    fv += (f64)(g_src[pos] - '0') * scale;
                    scale *= 0.1; pos++;
                }
            }
            tok_t *t = &g_toks[g_tok_n++];
            q_memset(t, 0, sizeof(*t));
            t->kind = T_NUM; t->line = (u32)line; t->isf = (u8)isf;
            t->i = iv; t->f = fv;
            continue;
        }
        if (is_ascii_id(c) || c >= 0x80) {
            const kwent *kw = 0;
            if (c >= 0x80) kw = kw_match(g_src + pos, g_src_len - pos);
            if (kw) {
                tok_t *t = &g_toks[g_tok_n++];
                q_memset(t, 0, sizeof(*t));
                t->kind = T_KW; t->kw = kw->id; t->line = (u32)line;
                t->off = (u32)pos; t->len = kw->len;
                pos += kw->len;
                continue;
            }
            /* 标识符: 中文名或 ASCII 名。
             * 终止: 空白/标点/引号/ASCII 运算符。
             * 注意: 标识符内部不拆分 (否则『阶乘』会被拆成 阶+乘),
             * 因此中文运算符两侧须留空格或用 ASCII 别名 —— 规范示例即如此;
             * 加/减/乘/除 等保留字不可作标识符开头 (记号起点关键字优先) */
            u32 off = (u32)pos;
            int L = utf8_len(c);
            if (!L) { q_fail("词法错误", "非法字符", (u32)line); }
            pos += L;
            for (;;) {
                if (pos >= g_src_len) break;
                u8 c2 = (u8)g_src[pos];
                if (c2 >= 0x80) {
                    int L2 = utf8_len(c2);
                    if (!L2) break;
                    pos += L2;
                    continue;
                }
                if (is_ascii_id(c2)) { pos++; continue; }
                break;
            }
            tok_t *t = &g_toks[g_tok_n++];
            q_memset(t, 0, sizeof(*t));
            t->kind = T_IDENT; t->line = (u32)line;
            t->off = off; t->len = (u32)(pos - off);
            continue;
        }
        /* ASCII 运算符 / 标点 */
        {
            int two_ok = 0; u8 id1 = 0, id2 = 0;
            char c1 = (char)c, c2 = (pos + 1 < g_src_len) ? g_src[pos + 1] : 0;
            if (c1 == '*' && c2 == '*') { id1 = K_POW; two_ok = 1; }
            else if (c1 == '=' && c2 == '=') { id1 = K_EQ; two_ok = 1; }
            else if (c1 == '!' && c2 == '=') { id1 = K_NE; two_ok = 1; }
            else if (c1 == '>' && c2 == '=') { id1 = K_GEQ; two_ok = 1; }
            else if (c1 == '<' && c2 == '=') { id1 = K_LEQ; two_ok = 1; }
            else if (c1 == '&' && c2 == '&') { id1 = K_AND; two_ok = 1; }
            else if (c1 == '|' && c2 == '|') { id1 = K_OR; two_ok = 1; }
            if (two_ok) {
                tok_t *t = &g_toks[g_tok_n++];
                q_memset(t, 0, sizeof(*t));
                t->kind = T_KW; t->kw = id1; t->line = (u32)line;
                t->off = (u32)pos; t->len = 2;
                pos += 2;
                continue;
            }
            switch (c1) {
            case '+': id2 = K_ADD; break;
            case '-': id2 = K_SUB; break;
            case '*': id2 = K_MUL; break;
            case '/': id2 = K_DIV; break;
            case '%': id2 = K_MOD; break;
            case '>': id2 = K_GT; break;
            case '<': id2 = K_LT; break;
            case '!': id2 = K_NOT; break;
            case '(': id2 = K_LP; break;
            case ')': id2 = K_RP; break;
            case ',': id2 = K_COMMA; break;
            case '[': id2 = K_LB; break;
            case ']': id2 = K_RB; break;
            default: q_fail("词法错误", "不支持的符号", (u32)line);
            }
            tok_t *t = &g_toks[g_tok_n++];
            q_memset(t, 0, sizeof(*t));
            t->kind = T_KW; t->kw = id2; t->line = (u32)line;
            t->off = (u32)pos; t->len = 1;
            pos++;
        }
    }
    tok_t *t = &g_toks[g_tok_n++];
    q_memset(t, 0, sizeof(*t));
    t->kind = T_EOF; t->line = (u32)line;
}

/* ---- AST ---- */
enum { NBLOCK, NLIT, NVAR, NBIN, NUN, NLET, NTOSS, NCONV, NCALL, NFUNCDEF,
       NIF, NWHILE, NFOR, NRETURN, NPRINT, NBREAK, NCONT, NARR, NASK, NIMP,
       NEXPRST,
       /* 阶段 6: GUI 原语节点
        *   name = 窗口/控件变量名; .a = 文本表达式
        *   NWADDLBL/NWADDBTN: .b = 命名为的控件变量 (NVAR), NWADDBTN 另有
        *   .c = 绑定点击事件的函数名 (NVAR); NWSETSIZE: .a/.b = 宽/高 */
       NWCREATE, NWSETTITLE, NWSETSIZE, NWADDLBL, NWADDBTN,
       NWSETTEXT, NWCLEAR, NWSHOW, NWPACK,
       NWSETBG,   /* 阶段 8: 设置 X 的背景颜色等于 N (桌面背景涂色) */
        NWRCLICK, NWEMPTY, NWKEY,  /* 8.1: 右键/空白; 8.7: 按键事件 */
       NWADDMENU, NWADDICON, NWSETGRID,  /* 阶段 8.2: 菜单项/图标/网格 */
NWADDVSCROLL,               /* 8.15: 垂直滚动条 */
NWSETRES,                   /* 8.17: 窗口可拉伸属性 */
       NWEILINK,    /* 8.13: 为 X 连接界面(路径) */
       NCLRSCREEN, NRELOADUI, NCREATELAYER, NDETECT };  /* 8.14 */

typedef struct qnode {
    u8 kind; u8 op; u16 pad;
    u32 line;
    qval lit;                    /* NLIT 字面量; NCALL 时 op 复用为实参数 */
    u32 a, b, c;                 /* 子节点 (语句块/实参链用 a 起经 c 链接) */
    u32 next;                    /* 语句块的兄弟链 */
    u32 name_off, name_len;      /* 名字在源码中的位置 */
} qnode;
static qnode g_nodes[NODE_MAX];
static u32 g_node_top;           /* 0 号保留 (0 = 空) */

static u32 nd_new(u8 kind, u32 line) {
    if (g_node_top >= NODE_MAX) q_fail("语法错误", "AST 节点池已满", line);
    u32 idx = g_node_top++;
    qnode *n = &g_nodes[idx];
    q_memset(n, 0, sizeof(*n));
    n->kind = kind; n->line = line;
    return idx;
}

typedef struct { char name[NAME_MAX]; u32 params; u32 body; int nargs; } qfunc;
static qfunc g_funcs[FUNC_MAX];
static int g_func_n;

/* ---- 解析 ---- */
static int g_tp;
static tok_t *pk(void) { return &g_toks[g_tp]; }
static tok_t *adv(void) { return &g_toks[g_tp++]; }
static int kw_is(int id) { tok_t *t = pk(); return t->kind == T_KW && t->kw == id; }

static void expect_kw(int id, const char *msg) {
    if (!kw_is(id)) q_fail("语法错误", msg, pk()->line);
    adv();
}
static void expect_ident(u32 *off, u32 *len) {
    tok_t *t = pk();
    if (t->kind != T_IDENT) q_fail("语法错误", "此处应为变量名", t->line);
    *off = t->off; *len = t->len;
    adv();
}

static int can_start_expr(void) {
    tok_t *t = pk();
    if (t->kind == T_NUM || t->kind == T_STR || t->kind == T_IDENT) return 1;
    if (t->kind == T_KW) {
        switch (t->kw) {
        case K_LP: case K_NOT: case K_SUB: case K_LB:
        case K_TRUE: case K_FALSE: case K_NUL:
            return 1;
        }
    }
    return 0;
}

static u32 parse_expr(void);
static u32 parse_unary(void);
static u32 parse_block(void);

static void name_into(char *dst, u32 off, u32 len, u32 line) {
    if (len >= NAME_MAX) q_fail("语法错误", "名字过长", line);
    q_memcpy(dst, g_src + off, (int)len);
    dst[len] = 0;
}

static u32 mk_bin(int op, u32 l, u32 r, u32 line) {
    u32 n = nd_new(NBIN, line);
    g_nodes[n].op = (u8)op; g_nodes[n].a = l; g_nodes[n].b = r;
    return n;
}

/* 实参/元素/打印参数链: a 为首, 后继经 .c 链接 (嵌套表达式安全) */
static void chain_append(u32 *head, u32 *tail, u32 e) {
    if (!*head) { *head = e; *tail = e; }
    else { g_nodes[*tail].c = e; *tail = e; }
}

static u32 parse_stmt(void) {
    tok_t *t = pk();
    u32 line = t->line;
    if (t->kind == T_KW) {
        switch (t->kw) {
        case K_LET: {
            adv();
            u32 no, nl; expect_ident(&no, &nl);
            if (kw_is(K_WPACK)) {
                /* 让 X 自动布局: v1 控件在创建时已自动堆叠布局, 此处为规范占位 */
                adv();
                return nd_new(NWPACK, line);
            }
            expect_kw(K_EQ, "『让』赋值缺少『等于』");
            u32 e = parse_expr();
            u32 n = nd_new(NLET, line);
            g_nodes[n].name_off = no; g_nodes[n].name_len = nl; g_nodes[n].a = e;
            return n;
        }
        case K_TOSS: {
            adv();
            u32 e = parse_expr();
            if (kw_is(K_INTO)) {
                adv();
                u32 no, nl; expect_ident(&no, &nl);
                u32 n = nd_new(NTOSS, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl; g_nodes[n].a = e;
                return n;
            }
            if (kw_is(K_CONV)) {
                adv();
                if (g_nodes[e].kind != NVAR)
                    q_fail("语法错误", "『转换为』只支持变量", line);
                tok_t *tt = adv();
                if (tt->kind != T_KW ||
                    (tt->kw != K_TINT && tt->kw != K_TFLOAT &&
                     tt->kw != K_TSTR && tt->kw != K_TBOOL))
                    q_fail("语法错误", "『转换为』后应为 整数/浮点数/字符串/布尔值", tt->line);
                u32 n = nd_new(NCONV, line);
                g_nodes[n].name_off = g_nodes[e].name_off;
                g_nodes[n].name_len = g_nodes[e].name_len;
                g_nodes[n].op = (u8)tt->kw;
                return n;
            }
            q_fail("语法错误", "『把』语句缺少『丢入』或『转换为』", pk()->line);
        }
        case K_DEF: {
            adv();
            u32 no, nl; expect_ident(&no, &nl);
            u32 params = 0, ptail = 0; int nargs = 0;
            if (kw_is(K_LP)) {
                adv();
                if (!kw_is(K_RP)) {
                    for (;;) {
                        u32 po, pl; expect_ident(&po, &pl);
                        u32 pn = nd_new(NVAR, line);
                        g_nodes[pn].name_off = po; g_nodes[pn].name_len = pl;
                        if (!params) params = pn; else g_nodes[ptail].next = pn;
                        ptail = pn; nargs++;
                        if (kw_is(K_COMMA)) { adv(); continue; }
                        break;
                    }
                }
                expect_kw(K_RP, "参数列表缺少『)』");
            }
            u32 body = parse_block();
            expect_kw(K_END, "函数定义缺少『结束』");
            if (g_func_n >= FUNC_MAX) q_fail("语法错误", "函数表已满", line);
            qfunc *f = &g_funcs[g_func_n++];
            q_memset(f, 0, sizeof(*f));
            name_into(f->name, no, nl, line);
            f->params = params; f->body = body; f->nargs = nargs;
            u32 n = nd_new(NFUNCDEF, line);
            g_nodes[n].b = body; g_nodes[n].c = (u32)(g_func_n - 1);
            return n;
        }
        case K_IF: {
            adv();
            u32 cond = parse_expr();
            u32 then = parse_block();
            u32 head = nd_new(NIF, line);
            g_nodes[head].a = cond; g_nodes[head].b = then;
            u32 cur = head;
            while (kw_is(K_ELSEIF)) {
                adv();
                u32 c2 = parse_expr();
                u32 b2 = parse_block();
                u32 ni = nd_new(NIF, line);
                g_nodes[ni].a = c2; g_nodes[ni].b = b2;
                g_nodes[cur].c = ni;
                cur = ni;
            }
            if (kw_is(K_ELSE)) {
                adv();
                g_nodes[cur].c = parse_block();   /* NBLOCK */
            }
            expect_kw(K_END, "『如果』缺少『结束』");
            return head;
        }
        case K_WHILE: {
            adv();
            u32 cond = parse_expr();
            u32 body = parse_block();
            expect_kw(K_END, "『当』缺少『结束』");
            u32 n = nd_new(NWHILE, line);
            g_nodes[n].a = cond; g_nodes[n].b = body;
            return n;
        }
        case K_FOR: {
            adv();
            u32 no, nl; expect_ident(&no, &nl);
            expect_kw(K_IN, "『对于』缺少『在』");
            u32 it = parse_expr();
            u32 body = parse_block();
            expect_kw(K_END, "『对于』缺少『结束』");
            u32 n = nd_new(NFOR, line);
            g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
            g_nodes[n].a = it; g_nodes[n].b = body;
            return n;
        }
        case K_RETURN: {
            adv();
            u32 n = nd_new(NRETURN, line);
            if (can_start_expr()) g_nodes[n].a = parse_expr();
            return n;
        }
        case K_BREAK: adv(); return nd_new(NBREAK, line);
        case K_CONT:  adv(); return nd_new(NCONT, line);
        case K_PRINT: {
            adv();
            u32 head = 0, tail = 0;
            chain_append(&head, &tail, parse_expr());
            while (kw_is(K_COMMA)) {
                adv();
                chain_append(&head, &tail, parse_expr());
            }
            u32 n = nd_new(NPRINT, line);
            g_nodes[n].a = head;
            return n;
        }
        case K_ASK: {
            adv();
            u32 p = parse_expr();
            expect_kw(K_TO, "『问』缺少『给』");
            u32 no, nl; expect_ident(&no, &nl);
            u32 n = nd_new(NASK, line);
            g_nodes[n].name_off = no; g_nodes[n].name_len = nl; g_nodes[n].a = p;
            return n;
        }
        case K_IMPORT: {
            adv();
            tok_t *m = pk();
            if (m->kind != T_IDENT) q_fail("语法错误", "『借用』后应为模块名", m->line);
            adv();
            return nd_new(NIMP, line);
        }
        case K_FROM: {
            adv();
            u32 o1, l1; expect_ident(&o1, &l1);
            expect_kw(K_IMPORT, "『从』缺少『借用』");
            u32 o2, l2; expect_ident(&o2, &l2);
            return nd_new(NIMP, line);
        }
        case K_TRY: case K_CATCH: case K_FIN:
            q_fail("语法错误", "『试试/捕获/无论如何』异常处理将在后续版本接入", line);
        /* ---- 阶段 6: GUI 原语语句 ---- */
        case K_WCREATE: {
            /* 创建名为 X 的主窗口 / 创建名为 X 的无框窗口 (阶段 8: 桌面背景) */
            adv();
            u32 no, nl; expect_ident(&no, &nl);
            int plain = 0;
            if (kw_is(K_WENDV)) adv();
            else if (kw_is(K_WPLAIN)) { adv(); plain = 1; }
            else q_fail("语法错误", "『创建名为』缺少『的主窗口/的无框窗口』", pk()->line);
            u32 n = nd_new(NWCREATE, line);
            g_nodes[n].op = (u8)plain;   /* op=1 -> 空标题 -> 内核建无框窗口 */
            g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
            return n;
        }
        case K_WSET: {
            /* 设置 X 的窗口标题等于 T / 的窗口大小等于 W, H / 显示 T /
             * 的背景颜色等于 N (阶段 8, 桌面背景) */
            adv();
            u32 no, nl; expect_ident(&no, &nl);
            if (kw_is(K_WTITLE)) {
                adv();
                u32 n = nd_new(NWSETTITLE, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = parse_expr();
                return n;
            }
            if (kw_is(K_WSIZE)) {
                adv();
                u32 w = parse_expr();
                expect_kw(K_COMMA, "窗口大小应为『宽, 高』");
                u32 h = parse_expr();
                u32 n = nd_new(NWSETSIZE, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = w; g_nodes[n].b = h;
                return n;
            }
            if (kw_is(K_WSHOW)) {
                adv();
                u32 n = nd_new(NWSETTEXT, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = parse_expr();
                return n;
            }
            if (kw_is(K_WBG)) {
                adv();
                u32 n = nd_new(NWSETBG, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = parse_expr();
                return n;
            }
            if (kw_is(K_WRC)) {
                /* 阶段 8.1: 设置 X 的右键事件等于 F (F = 0 参函数名) */
                adv();
                u32 fo, fl; expect_ident(&fo, &fl);
                u32 fn = nd_new(NVAR, line);
                g_nodes[fn].name_off = fo; g_nodes[fn].name_len = fl;
                u32 n = nd_new(NWRCLICK, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = fn;
                return n;
            }
            if (kw_is(K_WEMPTY)) {
                /* 阶段 8.1: 设置 X 的空白点击等于 F */
                adv();
                u32 fo, fl; expect_ident(&fo, &fl);
                u32 fn = nd_new(NVAR, line);
                g_nodes[fn].name_off = fo; g_nodes[fn].name_len = fl;
                u32 n = nd_new(NWEMPTY, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = fn;
                return n;
            }
            if (kw_is(K_WKEY)) {
                /* 阶段 8.7: 设置 X 的按键事件等于 F (F = 0 参函数名, 由事件循环分发) */
                adv();
                u32 fo, fl; expect_ident(&fo, &fl);
                u32 fn = nd_new(NVAR, line);
                g_nodes[fn].name_off = fo; g_nodes[fn].name_len = fl;
                u32 n = nd_new(NWKEY, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = fn;
                return n;
            }
            if (kw_is(K_WGRID)) {
                /* 阶段 8.2: 设置 X 的图标网格等于 列数, 横距, 纵距 */
                adv();
                u32 cols = parse_expr();
                expect_kw(K_COMMA, "图标网格应为『列数, 横距, 纵距』");
                u32 gx = parse_expr();
                expect_kw(K_COMMA, "图标网格应为『列数, 横距, 纵距』");
                u32 gy = parse_expr();
                u32 n = nd_new(NWSETGRID, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = cols; g_nodes[n].b = gx; g_nodes[n].c = gy;
                return n;
            }
            if (kw_is(K_WRES)) {
                /* 8.17: 设置 X 的窗口拉伸等于 真/假 —— 假则无最大化键、
                 * 右键菜单无最大化项、右下角不可拉、边缘不变双向箭头 */
                adv();
                u32 n = nd_new(NWSETRES, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = parse_expr();
                return n;
            }
            q_fail("语法错误",
                   "『设置』应为 窗口标题等于/窗口大小等于/窗口拉伸等于/显示/背景颜色等于/右键事件等于/空白点击等于/图标网格等于",
                   pk()->line);
        }
        case K_IN: {
            /* 在 X 里边绘制标签显示 T [字体大小为 N] [命名为 V]   (语句层 在)
             * 在 X 里边绘制按钮显示 T [绑定点击事件 F] [命名为 V] */
            adv();
            u32 no, nl; expect_ident(&no, &nl);
            if (kw_is(K_WLBL) || kw_is(K_WBTN)) {
                int isbtn = pk()->kw == K_WBTN;
                adv();
                u32 n = nd_new(isbtn ? NWADDBTN : NWADDLBL, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = parse_expr();
                if (!isbtn && kw_is(K_WFONT)) {
                    adv();
                    g_nodes[n].c = parse_expr();  /* 阶段 7: 字号表达式存入 c, 运行时求值 */
                }
                if (isbtn && kw_is(K_WWIDTH)) {
                    /* 阶段 8: 宽度 N (桌面图标按钮); 0=自适应满宽 (列表)。
                     * lit 只对 NLIT 有意义, 这里借存宽度表达式节点号 */
                    adv();
                    g_nodes[n].lit.as.i = (i64)parse_expr();
                }
                if (isbtn && kw_is(K_WBIND)) {
                    adv();
                    u32 fo, fl; expect_ident(&fo, &fl);
                    u32 fn = nd_new(NVAR, line);
                    g_nodes[fn].name_off = fo; g_nodes[fn].name_len = fl;
                    g_nodes[n].c = fn;
                }
                if (kw_is(K_WNAME)) {
                    adv();
                    u32 vo, vl; expect_ident(&vo, &vl);
                    u32 vn = nd_new(NVAR, line);
                    g_nodes[vn].name_off = vo; g_nodes[vn].name_len = vl;
                    g_nodes[n].b = vn;
                }
                return n;
            }
            if (kw_is(K_WMENUITEM)) {
                /* 阶段 8.2: 在 X 里边绘制菜单项显示 T [绑定点击事件 F] [命名为 V] */
                adv();
                u32 n = nd_new(NWADDMENU, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = parse_expr();
                g_nodes[n].lit.as.i = 0;   /* 菜单项不支持宽度子句, 固定满宽 */
                if (kw_is(K_WBIND)) {
                    adv();
                    u32 fo, fl; expect_ident(&fo, &fl);
                    u32 fn = nd_new(NVAR, line);
                    g_nodes[fn].name_off = fo; g_nodes[fn].name_len = fl;
                    g_nodes[n].c = fn;
                }
                if (kw_is(K_WNAME)) {
                    adv();
                    u32 vo, vl; expect_ident(&vo, &vl);
                    u32 vn = nd_new(NVAR, line);
                    g_nodes[vn].name_off = vo; g_nodes[vn].name_len = vl;
                    g_nodes[n].b = vn;
                }
                return n;
            }
            if (kw_is(K_WICON)) {
                /* 阶段 8.2: 在 X 里边绘制图标显示 T [颜色 N] [绑定点击事件 F] [命名为 V] */
                adv();
                u32 n = nd_new(NWADDICON, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                g_nodes[n].a = parse_expr();
                g_nodes[n].lit.as.i = 0;   /* 默认色 (0 → 内核套默认深蓝) */
                if (kw_is(K_WICOLOR)) {
                    adv();
                    g_nodes[n].lit.as.i = (i64)parse_expr();
                }
                if (kw_is(K_WBIND)) {
                    adv();
                    u32 fo, fl; expect_ident(&fo, &fl);
                    u32 fn = nd_new(NVAR, line);
                    g_nodes[fn].name_off = fo; g_nodes[fn].name_len = fl;
                    g_nodes[n].c = fn;
                }
                if (kw_is(K_WNAME)) {
                    adv();
                    u32 vo, vl; expect_ident(&vo, &vl);
                    u32 vn = nd_new(NVAR, line);
                    g_nodes[vn].name_off = vo; g_nodes[vn].name_len = vl;
                    g_nodes[n].b = vn;
                }
                return n;
            }
            if (kw_is(K_WVSCROLL)) {
                /* 8.15: 在 X 里边绘制滚动条 (纵 Y, 高度 H) [绑定点击事件 F] [命名为 V]
                 * 横坐标内核自动贴窗口右缘; 最大值用 native 设滚动最大 单独设 */
                adv();
                u32 n = nd_new(NWADDVSCROLL, line);
                g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
                expect_kw(K_LP, "『里边绘制滚动条』缺少『(』");
                g_nodes[n].a = parse_expr();                 /* 纵 Y */
                expect_kw(K_COMMA, "『里边绘制滚动条』应为 (纵, 高度)");
                g_nodes[n].lit.as.i = (i64)parse_expr();   /* 高度 H (表达式节点号借存, 同按钮宽度) */
                expect_kw(K_RP, "『里边绘制滚动条』缺少『)』");
                if (kw_is(K_WBIND)) {
                    adv();
                    u32 fo, fl; expect_ident(&fo, &fl);
                    u32 fn = nd_new(NVAR, line);
                    g_nodes[fn].name_off = fo; g_nodes[fn].name_len = fl;
                    g_nodes[n].c = fn;
                }
                if (kw_is(K_WNAME)) {
                    adv();
                    u32 vo, vl; expect_ident(&vo, &vl);
                    u32 vn = nd_new(NVAR, line);
                    g_nodes[vn].name_off = vo; g_nodes[vn].name_len = vl;
                    g_nodes[n].b = vn;
                }
                return n;
            }
            q_fail("语法错误", "『在』语句应为『里边绘制标签/按钮/菜单项/图标显示』或『里边绘制滚动条』", pk()->line);
        }
        case K_WCLR: {
            /* 清空 X 的控件 */
            adv();
            u32 no, nl; expect_ident(&no, &nl);
            expect_kw(K_WCTRLS, "『清空』缺少『的控件』");
            u32 n = nd_new(NWCLEAR, line);
            g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
            return n;
        }
        case K_WSHOW: {
            /* 显示 X: 进入事件循环 (内核模式下不返回; 宿主桩直接退出循环) */
            adv();
            u32 no, nl; expect_ident(&no, &nl);
            u32 n = nd_new(NWSHOW, line);
            g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
            return n;
        }
        case K_WEI: {
            /* 阶段 8.13: 为 X 连接界面(路径) —— 自然语序加载 .jui (用户提案,
             * 替代别扭的 让结果等于载入界面(路径, 窗口) 两步走)。
             * 失败直接报错中止 (无需先接结果再判) */
            adv();
            u32 no, nl; expect_ident(&no, &nl);   /* 目标窗口变量 */
            if (!kw_is(K_LINKUI))
                q_fail("语法错误", "『为』后应为『连接界面』", pk()->line);
            adv();
            expect_kw(K_LP, "『连接界面』缺少『(』");
            u32 path = parse_expr();
            expect_kw(K_RP, "『连接界面』缺少『)』");
            u32 n = nd_new(NWEILINK, line);
            g_nodes[n].name_off = no; g_nodes[n].name_len = nl;
            g_nodes[n].a = path;
            return n;
        }
        case K_CLRSCREEN: {
            /* 阶段 8.14: 清除屏幕() —— 清空本应用全部窗口的控件 (一键复位) */
            adv();
            expect_kw(K_LP, "『清除屏幕』缺少『(』");
            expect_kw(K_RP, "『清除屏幕』缺少『)』");
            return nd_new(NCLRSCREEN, line);
        }
        case K_RELOADUI: {
            /* 阶段 8.14: 重新加载(路径) —— 对本应用主窗口重新加载 .jui
             * (点按钮换界面: 清屏+重载一步到位; 失败报错中止) */
            adv();
            expect_kw(K_LP, "『重新加载』缺少『(』");
            u32 path = parse_expr();
            expect_kw(K_RP, "『重新加载』缺少『)』");
            u32 n = nd_new(NRELOADUI, line);
            g_nodes[n].a = path;
            return n;
        }
        case K_CREATELAYER: {
            /* 阶段 8.14: 创建图层 变量 (路径, 层名) —— 加载 .jui 中指定
             * 图层名的控件到本应用主窗口 (一个窗口叠多个非全屏图层)。
             * 变量记录该图层创建的控件数; .jui 控件行 layer=xx 指定归属 */
            adv();
            u32 lo, ll; expect_ident(&lo, &ll);      /* 图层变量名 */
            expect_kw(K_LP, "『创建图层』缺少『(』");
            u32 path = parse_expr();
            expect_kw(K_COMMA, "『创建图层』缺少『,』");
            u32 layer = parse_expr();
            expect_kw(K_RP, "『创建图层』缺少『)』");
            u32 n = nd_new(NCREATELAYER, line);
            g_nodes[n].name_off = lo; g_nodes[n].name_len = ll;
            g_nodes[n].a = path; g_nodes[n].b = layer;
            return n;
        }
        case K_DETECT: {
            /* 阶段 8.14: 检测按钮 xxx 鼠标是否悬停在上边/鼠标是否点击了它
             *     执行 函数()
             * 语句执行时注册规则, NWSHOW 事件循环每轮求值; 与 绑定控件事件
             * (回调分发) 互不干扰, 两种模式可共存 */
            adv();
            u32 co, cl; expect_ident(&co, &cl);      /* 控件变量名 */
            int dtype = 0;
            if (kw_is(K_HOVER))       { dtype = 1; adv(); }
            else if (kw_is(K_CLICKED)) { dtype = 2; adv(); }
            else q_fail("语法错误", "检测类型应为『鼠标是否悬停在上边』或『鼠标是否点击了它』",
                        pk()->line);
            expect_kw(K_EXEC, "『检测按钮』缺少『执行』");
            u32 fo, fl; expect_ident(&fo, &fl);      /* 回调函数名 */
            expect_kw(K_LP, "『执行』缺少『(』");
            expect_kw(K_RP, "『执行』缺少『)』");
            u32 n = nd_new(NDETECT, line);
            g_nodes[n].name_off = co; g_nodes[n].name_len = cl;
            g_nodes[n].op = (u8)dtype;
            g_nodes[n].a = fo; g_nodes[n].b = fl;    /* 函数名 off/len */
            return n;
        }
        default:
            break;
        }
    }
    if (can_start_expr()) {
        u32 e = parse_expr();
        u32 n = nd_new(NEXPRST, line);
        g_nodes[n].a = e;
        return n;
    }
    q_fail("语法错误", "无法识别的语句", line);
    return 0;
}

static u32 parse_block(void) {
    u32 head = 0, tail = 0;
    for (;;) {
        tok_t *t = pk();
        if (t->kind == T_EOF) break;
        if (t->kind == T_KW &&
            (t->kw == K_END || t->kw == K_ELSE || t->kw == K_ELSEIF)) break;
        u32 s = parse_stmt();
        if (!s) break;
        if (!head) head = s; else g_nodes[tail].next = s;
        tail = s;
    }
    u32 n = nd_new(NBLOCK, pk()->line);
    g_nodes[n].a = head;          /* 语句链头存进块节点 (曾漏掉 -> 块全空) */
    return n;
}

static u32 parse_atom(void) {
    tok_t *t = pk();
    u32 line = t->line;
    if (t->kind == T_NUM) {
        adv();
        u32 n = nd_new(NLIT, line);
        if (t->isf) { g_nodes[n].lit = qfloat(t->f); }
        else        { g_nodes[n].lit = qint(t->i); }
        return n;
    }
    if (t->kind == T_STR) {
        adv();
        u32 n = nd_new(NLIT, line);
        g_nodes[n].lit = qstr(q_strdup(g_src + t->off, (int)t->len));
        return n;
    }
    if (t->kind == T_IDENT) {
        adv();
        if (kw_is(K_LP)) {
            adv();
            u32 head = 0, tail = 0; int argc = 0;
            if (!kw_is(K_RP)) {
                for (;;) {
                    chain_append(&head, &tail, parse_expr());
                    argc++;
                    if (argc > ARG_MAX) q_fail("语法错误", "实参太多", line);
                    if (kw_is(K_COMMA)) { adv(); continue; }
                    break;
                }
            }
            expect_kw(K_RP, "调用缺少『)』");
            u32 n = nd_new(NCALL, line);
            g_nodes[n].name_off = t->off; g_nodes[n].name_len = t->len;
            g_nodes[n].a = head; g_nodes[n].op = (u8)argc;
            return n;
        }
        u32 n = nd_new(NVAR, line);
        g_nodes[n].name_off = t->off; g_nodes[n].name_len = t->len;
        return n;
    }
    if (t->kind == T_KW) {
        if (t->kw == K_TRUE)  { adv(); u32 n = nd_new(NLIT, line); g_nodes[n].lit = qbool(1); return n; }
        if (t->kw == K_FALSE) { adv(); u32 n = nd_new(NLIT, line); g_nodes[n].lit = qbool(0); return n; }
        if (t->kw == K_NUL)   { adv(); u32 n = nd_new(NLIT, line); g_nodes[n].lit = qnone(); return n; }
        if (t->kw == K_LP) {
            adv();
            u32 e = parse_expr();
            expect_kw(K_RP, "括号缺少『)』");
            return e;
        }
        if (t->kw == K_LB) {
            adv();
            u32 head = 0, tail = 0;
            if (!kw_is(K_RB)) {
                for (;;) {
                    chain_append(&head, &tail, parse_expr());
                    if (kw_is(K_COMMA)) { adv(); continue; }
                    break;
                }
            }
            expect_kw(K_RB, "数组缺少『]』");
            u32 n = nd_new(NARR, line);
            g_nodes[n].a = head;
            return n;
        }
    }
    q_fail("语法错误", "此处应为表达式", line);
    return 0;
}

static u32 parse_pow(void) {
    u32 b = parse_atom();
    if (kw_is(K_POW)) {
        u32 line = pk()->line;
        adv();
        u32 r = parse_unary();
        return mk_bin(K_POW, b, r, line);
    }
    return b;
}

static u32 parse_unary(void) {
    tok_t *t = pk();
    if (t->kind == T_KW && (t->kw == K_NOT || t->kw == K_SUB)) {
        adv();
        u32 c = parse_unary();
        u32 n = nd_new(NUN, t->line);
        g_nodes[n].op = (u8)t->kw; g_nodes[n].a = c;
        return n;
    }
    return parse_pow();
}

static u32 parse_mul(void) {
    u32 l = parse_unary();
    for (;;) {
        int op;
        if (kw_is(K_MUL)) op = K_MUL;
        else if (kw_is(K_DIV)) op = K_DIV;
        else if (kw_is(K_MOD)) op = K_MOD;
        else break;
        u32 line = pk()->line; adv();
        l = mk_bin(op, l, parse_unary(), line);
    }
    return l;
}
static u32 parse_add(void) {
    u32 l = parse_mul();
    for (;;) {
        int op;
        if (kw_is(K_ADD)) op = K_ADD;
        else if (kw_is(K_SUB)) op = K_SUB;
        else break;
        u32 line = pk()->line; adv();
        l = mk_bin(op, l, parse_mul(), line);
    }
    return l;
}
static u32 parse_cmp(void) {
    u32 l = parse_add();
    for (;;) {
        int op;
        if (kw_is(K_EQ)) op = K_EQ;
        else if (kw_is(K_NE)) op = K_NE;
        else if (kw_is(K_GT)) op = K_GT;
        else if (kw_is(K_GEQ)) op = K_GEQ;
        else if (kw_is(K_LT)) op = K_LT;
        else if (kw_is(K_LEQ)) op = K_LEQ;
        else break;
        u32 line = pk()->line; adv();
        l = mk_bin(op, l, parse_add(), line);
    }
    return l;
}
static u32 parse_and(void) {
    u32 l = parse_cmp();
    while (kw_is(K_AND)) {
        u32 line = pk()->line; adv();
        l = mk_bin(K_AND, l, parse_cmp(), line);
    }
    return l;
}
static u32 parse_or(void) {
    u32 l = parse_and();
    while (kw_is(K_OR)) {
        u32 line = pk()->line; adv();
        l = mk_bin(K_OR, l, parse_and(), line);
    }
    return l;
}
static u32 parse_expr(void) { return parse_or(); }

/* ---- 作用域 ---- */
typedef struct { char name[NAME_MAX]; u8 nl; qval v; } qvar;   /* nl: 名字字节数 (10-31: 查找免 strlen; 新建 qvar 必须同步填 nl!) */
static qvar g_glob[GLOB_MAX];
/* 10-31 常数优化: 0-99 数字串缓存 (q_fmt_i 命中直接返回, 免池分配+GC;
 * 缓存串在 gc_collect 根集保活 — qval_to_str 调用方全部只读) */
static char *g_small_int[100];
static int  g_glob_n;
/* 10-17: 全局变量哈希桶 (len*131+首字节 & 63); -1 结尾链, 下标指向 g_glob */
#define SCOPE_BKT 64
static int g_bkt_head[SCOPE_BKT];
static int g_bkt_next[GLOB_MAX];
static void bkt_init(void) {
    for (int i = 0; i < SCOPE_BKT; i++) g_bkt_head[i] = -1;
    for (int i = 0; i < GLOB_MAX; i++) g_bkt_next[i] = -1;
}
typedef struct { qvar vars[VARS_PER_FR]; int n; } qframe;
static qframe g_frames[FRAME_MAX];
static int g_frame_top;
static qval g_ret;

static qvar *scope_find(u32 off, u32 len);
/* ---- 10-17: 字符串池 mark-sweep GC 本体 (声明在前, 布局见 L128 区注释) ---- */
static void gc_mark_val(qval v) {
    if (v.type == Q_STR && v.as.s) sh_setmark(v.as.s);
    else if (v.type == Q_ARR && v.as.arr) {
        qarr *a = (qarr *)v.as.arr;
        for (u16 i = 0; i < a->len; i++) gc_mark_val(a->items[i]);
    }
}
static void gc_collect(void) {
    /* 1. clear: 全池清 mark */
    int p = 0;
    while (p < g_strs_top) {
        char *sp = g_strs + p + STR_HDR;
        sh_clearmark(sp);
        u32 l = sh_len(sp);
        if (l == 0) break;                       /* 防御: 0 长陷入死循环 */
        p += STR_HDR + (int)l + 1;
    }
    int swept_to = p;                            /* 有效池顶 (防尾部损坏) */
    /* 2. mark: 根集 = 局部帧 + 全局表 + AST 字面量 + 数组池 */
    for (int f = 0; f <= g_frame_top && f < FRAME_MAX; f++)
        for (int i = 0; i < g_frames[f].n; i++) gc_mark_val(g_frames[f].vars[i].v);
    for (int i = 0; i < g_glob_n; i++) gc_mark_val(g_glob[i].v);
    for (u32 n = 0; n < g_node_top; n++) gc_mark_val(g_nodes[n].lit);
    for (int i = 0; i < g_arr_used; i++)
        for (u16 k = 0; k < g_arrs[i].len; k++) gc_mark_val(g_arrs[i].items[k]);
    for (int i = 0; i < 100; i++)
        if (g_small_int[i]) gc_mark_val(qstr(g_small_int[i]));
    gc_mark_val(g_ret);
    /* 3. sweep: 未标记块挂 free 链 (地址序扫描, best-fit 分配) */
    g_free_n = 0;
    p = 0;
    int freed = 0;
    while (p < swept_to) {
        char *sp = g_strs + p + STR_HDR;
        u32 l = sh_len(sp);
        if (l == 0) break;
        if (!sh_alive(sp) && g_free_n < STR_FREES) {
            g_free_blk[g_free_n] = sp;
            g_free_len[g_free_n] = l;
            g_free_n++;
            freed += (int)l;
        }
        p += STR_HDR + (int)l + 1;
    }
    (void)freed;
    g_str_gc_runs++;
}

static qvar *scope_find(u32 off, u32 len) {
    const char *nm = g_src + off;
    if (g_frame_top > 0) {
        qframe *fr = &g_frames[g_frame_top - 1];
        for (int i = 0; i < fr->n; i++)
            if ((u32)fr->vars[i].nl == len &&
                q_memcmp(fr->vars[i].name, nm, (int)len) == 0)
                return &fr->vars[i];
    }
    /* 10-17 加速: 全局表按 (len, 首字节) 分桶 —— 原线性扫 GLOB_MAX 256 项
     * 是解释器热点 (每次变量读写在找不到局部时都全表扫)。桶 64 槽
     * 链转 g_glob 下标, 新增变量入桶 (scope_set 侧), 桶下标 hash 时同样计算。 */
    {
        u32 bkt = (len * 131u + (u8)nm[0]) & (SCOPE_BKT - 1);
        int bi = g_bkt_head[bkt];
        while (bi >= 0) {
            if ((u32)g_glob[bi].nl == len &&
                q_memcmp(g_glob[bi].name, nm, (int)len) == 0)
                return &g_glob[bi];
            bi = g_bkt_next[bi];
        }
    }
    return 0;
}

static void scope_set(u32 off, u32 len, qval v) {
    qvar *e = scope_find(off, len);
    if (e) { e->v = v; return; }
    if (g_glob_n >= GLOB_MAX) q_fail("运行错误", "全局变量表已满", 0);
    qvar *g = &g_glob[g_glob_n];
    q_memset(g, 0, sizeof(*g));
    if (len >= NAME_MAX) q_fail("运行错误", "名字过长", 0);
    q_memcpy(g->name, g_src + off, (int)len);
    g->name[len] = 0;
    g->nl = (u8)len;
    g->v = v;
    /* 10-17: 入哈希桶 (scope_find 同 hash 公式) */
    {
        u32 bkt = (len * 131u + (u8)(g->name[0])) & (SCOPE_BKT - 1);
        g_bkt_next[g_glob_n] = g_bkt_head[bkt];
        g_bkt_head[bkt] = g_glob_n;
    }
    g_glob_n++;
}

/* ---- 格式化 ---- */
static int put_i64(char *dst, i64 v) {
    int n = 0;
    char tmp[24]; int tn = 0;
    if (v < 0) { dst[n++] = '-'; v = -v; }
    if (v == 0) tmp[tn++] = '0';
    while (v > 0) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
    while (tn > 0) dst[n++] = tmp[--tn];
    return n;
}

static char *q_fmt_i(i64 v) {
    /* 10-31 常数优化: 0-99 小整数命中缓存直接返回 (时钟/计数/循环下标
     * 高频; 免字符串池分配 + GC 压力; 缓存串 gc_collect 根集保活) */
    if (v >= 0 && v < 100 && g_small_int[v]) return g_small_int[v];
    char buf[24];
    int n = put_i64(buf, v);
    char *s = q_strdup(buf, n);
    if (v >= 0 && v < 100) g_small_int[v] = s;
    return s;
}

static char *q_fmt_f(f64 v) {
    char buf[48]; int n = 0;
    if (v < 0) { buf[n++] = '-'; v = -v; }
    i64 ip = (i64)v;
    if (v == (f64)ip) {           /* 整数值按整数输出: 3.0 -> 3 */
        n += put_i64(buf + n, ip);
        return q_strdup(buf, n);
    }
    n += put_i64(buf + n, ip);
    buf[n++] = '.';
    f64 frac = v - (f64)ip;
    char fr[8]; int fn = 0;
    for (int i = 0; i < 6; i++) {
        frac *= 10.0;
        int d = (int)frac;
        if (d < 0) d = 0;
        if (d > 9) d = 9;
        fr[fn++] = (char)('0' + d);
        frac -= (f64)d;
    }
    while (fn > 1 && fr[fn - 1] == '0') fn--;
    for (int i = 0; i < fn; i++) buf[n++] = fr[i];
    return q_strdup(buf, n);
}

static char *qval_to_str(qval v) {
    switch (v.type) {
    case Q_NONE:  return q_sdup0("空");
    case Q_INT:   return q_fmt_i(v.as.i);
    case Q_FLOAT: return q_fmt_f(v.as.f);
    case Q_BOOL:  return q_sdup0(v.as.b ? "真" : "假");
    case Q_STR:   return v.as.s;
    case Q_FUNC:  return q_sdup0("<函数>");
    case Q_ARR: {
        qarr *a = (qarr *)v.as.arr;
        char buf[512]; int n = 0;
        buf[n++] = '[';
        for (u16 i = 0; i < a->len; i++) {
            if (i) { buf[n++] = ','; buf[n++] = ' '; }
            char *s = qval_to_str(a->items[i]);
            int L = q_strlen(s);
            if (n + L + 2 >= (int)sizeof(buf)) {
                const char *dot = "...";
                for (int k = 0; dot[k] && n + 4 < (int)sizeof(buf); k++) buf[n++] = dot[k];
                break;
            }
            for (int k = 0; k < L; k++) buf[n++] = s[k];
        }
        buf[n++] = ']';
        return q_strdup(buf, n);
    }
    }
    return q_sdup0("空");
}

static int truthy(qval v) {
    switch (v.type) {
    case Q_NONE: return 0;
    case Q_INT: return v.as.i != 0;
    case Q_FLOAT: return v.as.f != 0.0;
    case Q_BOOL: return v.as.b != 0;
    case Q_STR: return v.as.s[0] != 0;
    case Q_ARR: return ((qarr *)v.as.arr)->len > 0;
    default: return 1;
    }
}

/* ---- 数值运算 ---- */
static i64 ival_of(qval v) {
    if (v.type == Q_INT) return v.as.i;
    if (v.type == Q_BOOL) return v.as.b ? 1 : 0;
    return (i64)v.as.f;
}
static f64 fval_of(qval v) {
    if (v.type == Q_FLOAT) return v.as.f;
    if (v.type == Q_INT) return (f64)v.as.i;
    return v.as.b ? 1.0 : 0.0;
}

static qval arith(int op, qval x, qval y, u32 line) {
    if (x.type == Q_STR || y.type == Q_STR) {
        if (op == K_ADD) {
            char buf[1024];
            char *a = qval_to_str(x), *b = qval_to_str(y);
            int la = q_strlen(a), lb = q_strlen(b);
            if (la > 900) la = 900;
            if (lb > 900) lb = 900;
            q_memcpy(buf, a, la);
            q_memcpy(buf + la, b, lb);
            return qstr(q_strdup(buf, la + lb));
        }
        q_fail("运行错误", "字符串只支持『加』连接", line);
    }
    if (x.type == Q_ARR || y.type == Q_ARR || x.type == Q_NONE || y.type == Q_NONE)
        q_fail("运行错误", "该类型不支持算术运算", line);
    int fx = (x.type == Q_FLOAT), fy = (y.type == Q_FLOAT);
    if (op == K_POW) {
        i64 cnt;
        if (fy) { cnt = (i64)y.as.f; if ((f64)cnt != y.as.f) q_fail("运行错误", "『幂』的指数必须是整数", line); }
        else cnt = ival_of(y);
        if (cnt < 0 || cnt > 4096) q_fail("运行错误", "『幂』的指数必须在 0~4096", line);
        f64 base = fx ? x.as.f : (f64)ival_of(x);
        f64 r = 1.0;
        for (i64 i = 0; i < cnt; i++) r *= base;
        if (!fx && !fy) return qint((i64)r);
        return qfloat(r);
    }
    if (fx || fy) {
        f64 a = fval_of(x), b = fval_of(y), r = 0;
        switch (op) {
        case K_ADD: r = a + b; break;
        case K_SUB: r = a - b; break;
        case K_MUL: r = a * b; break;
        case K_DIV: if (b == 0.0) q_fail("运行错误", "除数为零", line); r = a / b; break;
        default: q_fail("运行错误", "浮点数不支持该运算", line);
        }
        return qfloat(r);
    }
    i64 a = ival_of(x), b = ival_of(y), r = 0;
    switch (op) {
    case K_ADD: r = a + b; break;
    case K_SUB: r = a - b; break;
    case K_MUL: r = a * b; break;
    case K_DIV: if (b == 0) q_fail("运行错误", "除数为零", line); r = a / b; break;
    case K_MOD: if (b == 0) q_fail("运行错误", "取余的除数为零", line); r = a % b; break;
    }
    return qint(r);
}

static qval compare(int op, qval x, qval y, u32 line) {
    int r = 0;
    if (x.type == Q_STR && y.type == Q_STR) {
        int c = q_strcmp(x.as.s, y.as.s);
        r = (c < 0) ? -1 : (c > 0 ? 1 : 0);
        switch (op) {
        case K_EQ:  return qbool(r == 0);
        case K_NE:  return qbool(r != 0);
        case K_GT:  return qbool(r > 0);
        case K_GEQ: return qbool(r >= 0);
        case K_LT:  return qbool(r < 0);
        case K_LEQ: return qbool(r <= 0);
        }
    }
    if ((x.type == Q_INT || x.type == Q_FLOAT || x.type == Q_BOOL) &&
        (y.type == Q_INT || y.type == Q_FLOAT || y.type == Q_BOOL)) {
        if (x.type == Q_FLOAT || y.type == Q_FLOAT) {
            f64 a = fval_of(x), b = fval_of(y);
            switch (op) {
            case K_EQ:  return qbool(a == b);
            case K_NE:  return qbool(a != b);
            case K_GT:  return qbool(a > b);
            case K_GEQ: return qbool(a >= b);
            case K_LT:  return qbool(a < b);
            case K_LEQ: return qbool(a <= b);
            }
        }
        i64 a = ival_of(x), b = ival_of(y);
        switch (op) {
        case K_EQ:  return qbool(a == b);
        case K_NE:  return qbool(a != b);
        case K_GT:  return qbool(a > b);
        case K_GEQ: return qbool(a >= b);
        case K_LT:  return qbool(a < b);
        case K_LEQ: return qbool(a <= b);
        }
    }
    if (x.type == Q_NONE && y.type == Q_NONE) return qbool(op == K_EQ);
    q_fail("运行错误", "不同类型的值无法比较", line);
    return qbool(0);
}

/* ---- 类型转换 ---- */
static i64 parse_i64_str(const char *s, u32 line) {
    while (*s == ' ') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    if (*s < '0' || *s > '9') q_fail("运行错误", "无法转换为整数", line);
    i64 v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return neg ? -v : v;
}
static f64 parse_f64_str(const char *s, u32 line) {
    while (*s == ' ') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    i64 ip = 0;
    while (*s >= '0' && *s <= '9') { ip = ip * 10 + (*s - '0'); s++; }
    f64 v = (f64)ip;
    if (*s == '.') {
        s++;
        f64 scale = 0.1;
        while (*s >= '0' && *s <= '9') { v += (*s - '0') * scale; scale *= 0.1; s++; }
    }
    if (*s) q_fail("运行错误", "无法转换为浮点数", line);
    return neg ? -v : v;
}

static qval q_convert(qval v, int t, u32 line) {
    switch (t) {
    case K_TINT:
        if (v.type == Q_INT) return v;
        if (v.type == Q_FLOAT) return qint((i64)v.as.f);
        if (v.type == Q_BOOL) return qint(v.as.b ? 1 : 0);
        if (v.type == Q_STR) return qint(parse_i64_str(v.as.s, line));
        break;
    case K_TFLOAT:
        if (v.type == Q_FLOAT) return v;
        if (v.type == Q_INT) return qfloat((f64)v.as.i);
        if (v.type == Q_BOOL) return qfloat(v.as.b ? 1.0 : 0.0);
        if (v.type == Q_STR) return qfloat(parse_f64_str(v.as.s, line));
        break;
    case K_TSTR:
        return qstr(qval_to_str(v));
    case K_TBOOL:
        return qbool(truthy(v));
    }
    q_fail("运行错误", "不支持该类型转换", line);
    return qnone();
}

/* ---- 内建函数 ---- */
enum { NA_LEN, NA_TYPE, NA_TOINT, NA_TOFLOAT, NA_TOSTR, NA_TOBOOL, NA_RAND,
       NA_CONN, NA_FLOOR, NA_ABS, NA_SQRT, NA_POW, NA_TIME,
       /* 阶段 6: 文件管理器 */
       NA_DIRCOUNT, NA_DIRITEM, NA_FIND, NA_SUB, NA_READFILE, NA_RUNFILE,
       NA_QUIT, NA_DESK,
       /* 阶段 8: 桌面环境 (注: 命名避开关键字开头, 如 让出 会被词法切成 让+出) */
       NA_YIELD, NA_SPAWN, NA_CHECKCHILD,
       /* 阶段 8.1: 右键菜单 / 自适应布局 */
       NA_EVWIN, NA_EVX, NA_EVY, NA_WINCLOSE, NA_WINAT,
       NA_SCRW, NA_SCRH,
    /* 阶段 8.2: 选中控件 */
    NA_SELECTCTRL,
    /* 阶段 8.5: 键盘事件路由 */
    NA_KEYPOLL,
    /* 阶段 8.6: 磁盘 FAT16 文件 (命名避开关键字前缀: 磁/存/读 安全) */
    NA_DISKOK, NA_DWRITE, NA_DREAD, NA_DCOUNT, NA_DITEM,
    NA_DDEL,
    /* 阶段 8.7: 取最后按键 (记事本打字) */
    NA_LASTKEY, NA_CHR,
    /* 阶段 8.8: .jui 界面 (载入界面/绑定控件事件/取输入框内容; 命名避关键字前缀) */
    NA_LOADUI, NA_BINDCTL, NA_GETINP,
    /* 阶段 8.8: 设置 (全局字号缩放 + 窗口层级) */
    NA_SETFONT, NA_GETFONT, NA_WINLAYER,
    /* 阶段 8.9: 任务管理器 (进程列举/终止; 命名避开关键字前缀) */
    NA_PSCOUNT, NA_PSNAME, NA_PSPID, NA_KILL,
    /* 阶段 8.10: 取自身进程号 (任务管理器标 [本应用] 行) */
    NA_SELFPID,
    NA_VSCGET, NA_VSCSET,      /* 8.15: 取滚动值 / 设滚动最大 */
    NA_VSCPOS,                  /* 8.15: 设滚动位置 */
    /* 阶段 9a (8.23): 用户与权限 (登录/锁屏/用户管理; 命名避关键字前缀) */
    NA_LOGIN, NA_SETUID, NA_WHOAMI,
    NA_USERCNT, NA_USERNAME, NA_USERADD, NA_USERDEL,
    NA_ALLOWCNT, NA_ALLOWITEM, NA_SHUTDOWN,
    /* 9a (8.23 续): UAC 提权 / 权限管理 / 控件几何 */
    NA_PRIVSPAWN, NA_PERMSET, NA_PERMQUERY, NA_CTRLPOS, NA_CTRLMOVE,
    /* 8.23d: 安全模式 + 鼠标位置 (UAC/锁屏共用) */
    NA_SECURE, NA_MPOS,
    /* 8.23f: 真睡 (锁屏唤醒循环/待应用循环用, 根治忙轮询) */
    NA_SLEEPM,
    /* 10-31i: 设鼠标位置 (锁屏手势解锁后光标归中) */
    NA_MWARP,
    NAT_COUNT };
static const char *NATS[NAT_COUNT] = {
    "长度", "类型", "转整数", "转浮点数", "转字符串", "转布尔值",
    "乱摸一个数", "连接", "取整", "绝对值", "开方", "求幂", "系统时间",
    "取目录数", "取目录项", "找字符", "取子串", "读整个文件", "运行文件",
    "退出程序", "回到桌面",
    "稍等", "启动应用", "查子进程",
    "事件窗口", "事件横坐标", "事件纵坐标", "关闭窗口", "移动窗口",
    "屏幕宽", "屏幕高",
    "选中控件",
    "取按键",
    "磁盘就绪", "保存磁盘文件", "读磁盘文件", "磁盘文件数", "磁盘文件名",
    "删除磁盘文件",
    "取最后按键",
    "取字符",
    "载入界面", "绑定控件事件", "取输入框内容",
    "设字号", "取字号",
    "设窗口层级",
    "进程数", "取进程名", "取进程号", "杀进程",
    "取自身进程号",
    "取滚动值", "设滚动最大", "设滚动位置",
    "登录", "设为用户", "用户名",
    "取用户数", "取用户名", "添加用户", "删除用户",
    "取可运行数", "取可运行应用", "关机",
    "提权启动", "改权限", "查权限", "取控件位置", "移动控件",
    "安全模式", "取鼠标位置",
    "等待",
    "设鼠标位置",
};

/* ---- 10-31 性能优化: native 名哈希桶 ----
 * 原 eval_call 每次调用线性扫 NAT_COUNT≈73 项 (每项 strlen+memcmp),
 * 是解释器最大热点 (锁屏/事件循环每轮多次 native 调用)。
 * 公式与 g_glob 桶同源 (len*131+首字节 & 63); g_nat_len 预存名字
 * 字节数, 桶内候选比较零 strlen。nat_hash_init 在 q_execute 开头
 * 一次性建表 (NATS 是 const 表, 不随脚本变化)。 */
#define NAT_BKT 64
static int g_nat_bkt_head[NAT_BKT];
static int g_nat_bkt_next[NAT_COUNT];
static u8  g_nat_len[NAT_COUNT];
static void nat_hash_init(void) {
    for (int i = 0; i < NAT_BKT; i++) g_nat_bkt_head[i] = -1;
    for (int i = 0; i < NAT_COUNT; i++) {
        const char *nm = NATS[i];
        u32 len = (u32)q_strlen(nm);
        g_nat_len[i] = (u8)len;
        u32 bkt = (len * 131u + (u8)nm[0]) & (NAT_BKT - 1);
        g_nat_bkt_next[i] = g_nat_bkt_head[bkt];
        g_nat_bkt_head[bkt] = i;
    }
}
/* 按名字找 native 序号; 找不到 -1 (语义同原线性扫) */
static int nat_find(const char *nm, u32 len) {
    if (len == 0) return -1;
    u32 bkt = (len * 131u + (u8)nm[0]) & (NAT_BKT - 1);
    for (int i = g_nat_bkt_head[bkt]; i >= 0; i = g_nat_bkt_next[i])
        if ((u32)g_nat_len[i] == len &&
            q_memcmp(NATS[i], nm, (int)len) == 0) return i;
    return -1;
}

/* 阶段 8.1 前置声明: 窗口级事件绑定表 (定义见 GUI 支撑区) + 点击绑定清理
 * (native_exec 的 关闭窗口 要先用到) */
static char g_rc_binds[8][NAME_MAX];
static char g_empty_binds[8][NAME_MAX];
static char g_key_binds[8][NAME_MAX];  /* 阶段 8.7: 按键事件绑定 */
static long g_last_key = 0;              /* 阶段 8.7: 最近一次按键事件 (取最后按键 读) */
static long hb_key_seen = 0;             /* 12-12 键盘延迟观测: NWSHOW 弹到的键数 (破案后撤) */
static long q_last_key(void);
static void bind_clear_win(long win);
/* 阶段 8.2: 选中控件 native 桥 (定义见平台层) */
static long q_select_ctrl(long id);
/* 阶段 8.5: 键盘事件 native 桥 */
static long q_key_poll(void);
/* 阶段 8.6: 磁盘 FAT16 native 桥 (定义见平台层) */
static long q_disk_ok(void);
static long q_disk_write(const char *name, const char *data, long len);
static long q_disk_read(const char *name, char *buf, long cap);
static long q_disk_count(void);
static long q_disk_item(long idx, char *buf, long cap);
static long q_disk_del(const char *name);   /* 9a 续: UAC 清请求 */
/* 阶段 8.7: 取最后按键 (事件循环分发按键事件后, 处理函数读) */
static long q_last_key(void);
/* 阶段 8.8: .jui 加载链 */
static void jui_swap(unsigned char *b, long len);
static unsigned int jui_le32(const unsigned char *p);
static void scope_set_str(const char *name, qval v);
static long q_gui_input(long win, long xywh);
static long q_gui_textarea(long win, long xywh);   /* 12-14: 多行文本区 */
static long q_gui_image(long win, long xywhlen, const void *px);
static long q_get_ctrl_text(long cid, char *buf, long cap);
static long q_load_ui_layer(const char *path, long win, const char *layer, u32 line);
static void bind_ctl_by_name(int ctrl_id, const char *fn);
static long q_set_fontsize(int px);
static long q_get_fontsize(void);
static long q_win_layer(long win, long layer);
/* 阶段 8.9: 任务管理器桥 */
static long q_ps_count(void);
static long q_ps_item(long idx, char *buf, long cap);
static long q_kill(long pid);
static long q_self_pid(void);   /* 阶段 8.10: 取自身进程号 */
/* 8.15: 滚动条桥 (创建/读值/设最大) */
static long q_gui_vscroll(long win, long yh);
static long q_vscroll_get(long cid);
static long q_vscroll_set(long cid, long vmax);
static long q_vscroll_pos(long cid, long pos);
static long q_gui_resizable(long win, long on);   /* 8.17 */
/* 阶段 9a (8.23): 用户与权限桥 (定义见平台层 q_win_layer 后) */
static long q_login(const char *name, const char *pass);
static long q_setuid(const char *name);
static long q_whoami(char *buf, long cap);
static long q_user_count(void);
static long q_user_item(long idx, char *buf, long cap);
static long q_user_add(const char *name, const char *pass, const char *apps);
static long q_user_del(const char *name);
static long q_allow_count(void);
static long q_allow_item(long idx, char *buf, long cap);
static long q_shutdown(void);
/* 9a (8.23 续): UAC 提权 / 权限管理 / 控件几何 */
static long q_priv_spawn(const char *app, const char *pass, const char *arg);
static long q_perm_set(const char *user, const char *app, long allow);
static long q_perm_query(const char *user, const char *app);
static long q_ctrl_radius(long ctrl, long r);
static long q_ctrl_get_pos(long ctrl);
static long q_ctrl_set_pos(long ctrl, long x, long y);
static long q_secure_mode(long on);   /* 8.23d: UAC/锁屏安全模式 */
static long q_mouse_pos(void);        /* 8.23d: 鼠标位置 (锁屏划动检测) */
static long q_mouse_warp(long x, long y);  /* 10-31i: 光标归中 (锁屏解锁) */
static long q_sleep_ms(long ms);      /* 8.23f: 真睡 (根治忙轮询) */
/* 注: 规范原名『幂运算』以保留字『幂』开头, 词法无法作标识符, 故更名『求幂』 */

static u64 g_rand;
static u64 q_rand_next(void) {
    g_rand ^= g_rand << 13;
    g_rand ^= g_rand >> 7;
    g_rand ^= g_rand << 17;
    return g_rand;
}

static qval native_exec(int id, qval *argv, int argc, u32 line) {
    switch (id) {
    case NA_LEN: {
        if (argc != 1) q_fail("运行错误", "『长度』需要 1 个参数", line);
        qval v = argv[0];
        if (v.type == Q_STR) {
            int n = 0;
            for (const char *p = v.as.s; *p; ) {
                int L = utf8_len((u8)*p);
                if (!L) L = 1;
                p += L; n++;
            }
            return qint(n);
        }
        if (v.type == Q_ARR) return qint(((qarr *)v.as.arr)->len);
        q_fail("运行错误", "『长度』只支持字符串或数组", line);
    }
    case NA_TYPE: {
        if (argc != 1) q_fail("运行错误", "『类型』需要 1 个参数", line);
        switch (argv[0].type) {
        case Q_INT:   return qstr(q_sdup0("整数"));
        case Q_FLOAT: return qstr(q_sdup0("浮点数"));
        case Q_BOOL:  return qstr(q_sdup0("布尔值"));
        case Q_STR:   return qstr(q_sdup0("字符串"));
        case Q_ARR:   return qstr(q_sdup0("数组"));
        case Q_FUNC:  return qstr(q_sdup0("函数"));
        default:      return qstr(q_sdup0("空"));
        }
    }
    case NA_TOINT:
        if (argc != 1) q_fail("运行错误", "『转整数』需要 1 个参数", line);
        return q_convert(argv[0], K_TINT, line);
    case NA_TOFLOAT:
        if (argc != 1) q_fail("运行错误", "『转浮点数』需要 1 个参数", line);
        return q_convert(argv[0], K_TFLOAT, line);
    case NA_TOSTR:
        if (argc != 1) q_fail("运行错误", "『转字符串』需要 1 个参数", line);
        return q_convert(argv[0], K_TSTR, line);
    case NA_TOBOOL:
        if (argc != 1) q_fail("运行错误", "『转布尔值』需要 1 个参数", line);
        return q_convert(argv[0], K_TBOOL, line);
    case NA_RAND: {
        if (argc != 2) q_fail("运行错误", "『乱摸一个数』需要 2 个参数", line);
        i64 lo = ival_of(argv[0]), hi = ival_of(argv[1]);
        if (hi < lo) { i64 tmp = lo; lo = hi; hi = tmp; }
        i64 span = hi - lo + 1;
        if (span <= 0) span = 1;
        return qint(lo + (i64)(q_rand_next() % (u64)span));
    }
    case NA_CONN: {
        if (argc < 1) q_fail("运行错误", "『连接』需要至少 1 个参数", line);
        char buf[1024]; int n = 0;
        for (int i = 0; i < argc; i++) {
            char *s = qval_to_str(argv[i]);
            int L = q_strlen(s);
            if (n + L >= (int)sizeof(buf) - 1) break;
            q_memcpy(buf + n, s, L); n += L;
        }
        buf[n] = 0;
        return qstr(q_strdup(buf, n));
    }
    case NA_FLOOR: {
        if (argc != 1) q_fail("运行错误", "『取整』需要 1 个参数", line);
        qval v = argv[0];
        if (v.type == Q_INT) return v;
        if (v.type == Q_FLOAT) return qint((i64)v.as.f);
        q_fail("运行错误", "『取整』只支持数字", line);
    }
    case NA_ABS: {
        if (argc != 1) q_fail("运行错误", "『绝对值』需要 1 个参数", line);
        qval v = argv[0];
        if (v.type == Q_INT) return qint(v.as.i < 0 ? -v.as.i : v.as.i);
        if (v.type == Q_FLOAT) return qfloat(v.as.f < 0 ? -v.as.f : v.as.f);
        q_fail("运行错误", "『绝对值』只支持数字", line);
    }
    case NA_SQRT: {
        if (argc != 1) q_fail("运行错误", "『开方』需要 1 个参数", line);
        f64 v = fval_of(argv[0]);
        if (v < 0) q_fail("运行错误", "负数不能开方", line);
        if (v == 0.0) return qfloat(0.0);
        f64 x = v > 1.0 ? v : 1.0;
        for (int i = 0; i < 60; i++) x = (x + v / x) * 0.5;
        return qfloat(x);
    }
    case NA_POW:
        if (argc != 2) q_fail("运行错误", "『求幂』需要 2 个参数", line);
        return arith(K_POW, argv[0], argv[1], line);
    case NA_TIME:
#ifdef QITHON_HOST_TEST
        return qint((i64)clock());
#else
        /* 阶段 6: 改用内核单调 tick (SYS_time, ~10ms/单位, 双击判定用) */
        return qint(q_time_ticks());
#endif
    case NA_DIRCOUNT: {
        /* 取目录数(前缀) -> 条目数 (内核记住前缀, 供后续 取目录项) */
        if (argc != 1) q_fail("运行错误", "『取目录数』需要 1 个参数", line);
        char *pre = qval_to_str(argv[0]);
        return qint(q_dir_count(pre));
    }
    case NA_DIRITEM: {
        /* 取目录项(序) -> 条目名 (0 埡; 超界返回空串) */
        if (argc != 1) q_fail("运行错误", "『取目录项』需要 1 个参数", line);
        static char buf[256];
        long n = q_dir_item(ival_of(argv[0]), buf, (int)sizeof(buf));
        if (n < 0) return qstr(q_sdup0(""));
        return qstr(q_sdup0(buf));
    }
    case NA_FIND: {
        /* 找字符(文本, 子串) -> 首次出现的字节位置, 找不到 -1 */
        if (argc != 2) q_fail("运行错误", "『找字符』需要 2 个参数", line);
        char *a = qval_to_str(argv[0]);
        char *b = qval_to_str(argv[1]);
        int la = q_strlen(a), lb = q_strlen(b);
        if (lb == 0) return qint(0);
        for (int i = 0; i + lb <= la; i++)
            if (q_memcmp(a + i, b, lb) == 0) return qint(i);
        return qint(-1);
    }
    case NA_SUB: {
        /* 取子串(文本, 起点[, 长度]) —— 按 UTF-8 字符计 (与 长度() 一致) */
        if (argc < 2 || argc > 3) q_fail("运行错误", "『取子串』需要 2~3 个参数", line);
        char *s = qval_to_str(argv[0]);
        i64 start = ival_of(argv[1]);
        i64 len = (argc >= 3) ? ival_of(argv[2]) : (i64)1 << 30;
        if (start < 0) start = 0;
        char buf[512]; int n = 0, ci = 0;
        const char *p = s;
        while (*p) {
            int L = utf8_len((u8)*p);
            if (!L) L = 1;
            if (ci >= start && ci < start + len) {
                if (n + L >= (int)sizeof(buf) - 1) break;
                q_memcpy(buf + n, p, L); n += L;
            }
            ci++;
            p += L;
        }
        buf[n] = 0;
        return qstr(q_strdup(buf, n));
    }
    case NA_READFILE: {
        /* 读整个文件(路径) -> 内容字符串 (失败返回提示串)
         * 阶段 8.7 VFS 统一: /disk/ 前缀走 FAT16 可写磁盘, 否则 ramfs 只读 */
        if (argc != 1) q_fail("运行错误", "『读整个文件』需要 1 个参数", line);
        char *path = qval_to_str(argv[0]);
        if (q_strlen(path) >= 6 && q_memcmp(path, "/disk/", 6) == 0) {
            /* FAT16 磁盘文件: 去掉 /disk/ 前缀, 传 8.3 名给磁盘读 */
            static char dbuf[65536];
            long n = q_disk_read(path + 6, dbuf, (long)sizeof(dbuf) - 1);
            if (n < 0) return qstr(q_sdup0("[无法读取该文件]"));
            dbuf[n] = 0;
            return qstr(q_strdup(dbuf, (int)n));
        }
        static char buf[16384];
        long n = q_read_file(path, buf, (int)sizeof(buf) - 1);
        if (n < 0) return qstr(q_sdup0("[无法读取该文件]"));
        buf[n] = 0;
        return qstr(q_strdup(buf, (int)n));
    }
    case NA_RUNFILE: {
        /* 运行文件(路径): 内核 exec qithon+参数页 (成功不返回); 宿主打印 */
        if (argc != 1) q_fail("运行错误", "『运行文件』需要 1 个参数", line);
        char *path = qval_to_str(argv[0]);
        if (q_run_file(path) < 0)
            q_fail("运行错误", "无法运行文件 (exec 失败)", line);
        return qnone();   /* 宿主桩: 模拟运行后继续 */
    }
    case NA_QUIT:
        q_exit(0);   /* 正常退出: 全部退出后内核重启文件管理器 */
    case NA_DESK:
        q_exit(1);   /* 回到桌面: 内核走阶段 4 窗口演示循环 */
    case NA_YIELD: {
        /* 8.23o 回退: 参数忽略, 恒纯 yield —— SYS_sleep_ms 的 hlt 首睡不醒
         * (8.23h 专项未修) 会炸掉所有带参 稍等 的存量脚本 (UAC.jky
         * 稍等(60)/用户管理 稍等(300) 提权或退弹后整机死睡)。修好再启用。 */
        (void)argc; (void)argv;
        q_yield();
        return qnone();
    }
    case NA_SPAWN: {
        /* 阶段 8: 启动应用(脚本路径) -> 新进程 pid (0=失败); 尾部空白剔除 */
        if (argc != 1) q_fail("运行错误", "『启动应用』需要 1 个参数", line);
        static char sbuf[300];
        char *s = qval_to_str(argv[0]);
        int L = q_strlen(s);
        if (L > 299) L = 299;
        q_memcpy(sbuf, s, L);
        sbuf[L] = 0;
        while (L > 0 && (sbuf[L - 1] == '\n' || sbuf[L - 1] == '\r' ||
                         sbuf[L - 1] == ' '))
            sbuf[--L] = 0;
        return qint(q_spawn(sbuf));
    }
    case NA_CHECKCHILD:
        /* 阶段 8: 查子进程(pid) -> 0=运行中, 1=已退出, -1=无此进程 */
        if (argc != 1) q_fail("运行错误", "『查子进程』需要 1 个参数", line);
        return qint(q_check_child(ival_of(argv[0])));
    case NA_EVWIN: {
        /* 阶段 8.1: 事件窗口() -> 右键/空白点击命中的窗口号 (1基, 0=无) */
        long v = q_ev_info();
        return qint(v & 0xFF);
    }
    case NA_EVX: {
        /* 阶段 8.1: 事件横坐标() */
        long v = q_ev_info();
        return qint((v >> 8) & 0xFFF);
    }
    case NA_EVY: {
        /* 阶段 8.1: 事件纵坐标() */
        long v = q_ev_info();
        return qint((v >> 20) & 0xFFF);
    }
    case NA_WINCLOSE: {
        /* 阶段 8.1: 关闭窗口(窗口号) —— 右键菜单消亡; 绑定一并作废 */
        if (argc != 1) q_fail("运行错误", "『关闭窗口』需要 1 个参数", line);
        long win = ival_of(argv[0]);
        if (win >= 1 && win <= 8) {
            g_rc_binds[win - 1][0] = 0;
            g_empty_binds[win - 1][0] = 0;
            g_key_binds[win - 1][0] = 0;
            bind_clear_win(win);
        }
        return qint(q_win_close(win));
    }
    case NA_WINAT: {
        /* 阶段 8.1: 移动窗口(窗口号, x, y) —— 菜单弹出定位 */
        if (argc != 3) q_fail("运行错误", "『移动窗口』需要 3 个参数", line);
        return qint(q_win_at(ival_of(argv[0]), ival_of(argv[1]),
                             ival_of(argv[2])));
    }
    case NA_SCRW: {
        /* 阶段 8.1: 屏幕宽() (自适应布局) */
        long v = q_screen();
        return qint(v & 0xFFFF);
    }
    case NA_SCRH: {
        /* 阶段 8.1: 屏幕高() */
        long v = q_screen();
        return qint((v >> 16) & 0xFFFF);
    }
    case NA_SELECTCTRL: {
        /* 阶段 8.2: 选中控件(编号) —— 1 基全局编号高亮; 0=取消全部 */
        if (argc != 1) q_fail("运行错误", "『选中控件』需要 1 个参数", line);
        return qint(q_select_ctrl(ival_of(argv[0])));
    }
    case NA_KEYPOLL: {
        /* 阶段 8.5: 取按键() -> 0=无事件; 否则 type|key<<8|ch<<16|ctrl<<24|shift<<25
         * type: 1=可打印字符(ch 有效) 2=控制键(key 有效, PS2_KEY_*) */
        return qint(q_key_poll());
    }
    case NA_DISKOK: {
        /* 阶段 8.6: 磁盘就绪() -> 1=FAT16 可写磁盘已挂载 */
        return qint(q_disk_ok());
    }
    case NA_DWRITE: {
        /* 保存磁盘文件(名, 内容) -> 0=成功 (名限 8.3 大写, 内容限 64KB) */
        if (argc != 2) q_fail("运行错误", "『保存磁盘文件』需要 2 个参数", line);
        char *name = qval_to_str(argv[0]);
        char *data = qval_to_str(argv[1]);
        return qint(q_disk_write(name, data, q_strlen(data)));
    }
    case NA_DREAD: {
        /* 读磁盘文件(名) -> 内容字符串 (失败返回提示串) */
        if (argc != 1) q_fail("运行错误", "『读磁盘文件』需要 1 个参数", line);
        char *name = qval_to_str(argv[0]);
        static char buf[65536];
        long n = q_disk_read(name, buf, (long)sizeof(buf) - 1);
        if (n < 0) return qstr(q_sdup0("[磁盘读取失败]"));
        buf[n] = 0;
        return qstr(q_strdup(buf, (int)n));
    }
    case NA_DCOUNT: {
        /* 磁盘文件数() -> 刷新 + 返回根目录文件数 */
        return qint(q_disk_count());
    }
    case NA_DITEM: {
        /* 磁盘文件名(序) -> 文件名 (超界返回空串) */
        if (argc != 1) q_fail("运行错误", "『磁盘文件名』需要 1 个参数", line);
        static char buf[64];
        if (q_disk_item(ival_of(argv[0]), buf, (int)sizeof(buf)) < 0)
            return qstr(q_sdup0(""));
        return qstr(q_sdup0(buf));
    }
    case NA_DDEL: {
        /* 删除磁盘文件(名) -> 0/-1 (UAC 清请求用; 容错, 空盘不阻塞) */
        if (argc != 1) q_fail("运行错误", "『删除磁盘文件』需要 1 个参数", line);
        char *nm = qval_to_str(argv[0]);
        return qint(q_disk_del(nm));
    }
    case NA_LASTKEY: {
        /* 阶段 8.7: 取最后按键() -> type|key<<8|ch<<16|ctrl<<24|shift<<25
         * (与 取按键() 同格式; 事件循环分发后处理函数读) */
        return qint(q_last_key());
    }
    case NA_CHR: {
        /* 阶段 8.7: 取字符(码) -> 单字符字符串 (ASCII 0-127; 中文输入法属阶段 10) */
        if (argc != 1) q_fail("运行错误", "『取字符』需要 1 个参数", line);
        int code = (int)ival_of(argv[0]);
        if (code < 0 || code > 127) return qstr(q_sdup0(""));
        char s[2]; s[0] = (char)code; s[1] = 0;
        return qstr(q_strdup(s, 1));
    }
    case NA_LOADUI: {
        /* 阶段 8.8: 载入界面(路径, 窗口号) -> 控件数; id 注入为变量 */
        if (argc != 2) q_fail("运行错误", "『载入界面』需要 2 个参数", line);
        char *path = qval_to_str(argv[0]);
        long win = ival_of(argv[1]);
        if (win < 1 || win > 8) q_fail("运行错误", "窗口句柄越界", line);
        return qint(q_load_ui_layer(path, win, 0, line));
    }
    case NA_BINDCTL: {
        /* 阶段 8.8: 绑定控件事件(控件号, 函数名) -> 同绑定点击事件 (jui 控件用) */
        if (argc != 2) q_fail("运行错误", "『绑定控件事件』需要 2 个参数", line);
        long cid = ival_of(argv[0]);
        char *fn = qval_to_str(argv[1]);
        bind_ctl_by_name((int)cid, fn);
        return qnone();
    }
    case NA_GETINP: {
        /* 阶段 8.8: 取输入框内容(控件号) -> 文本字符串 */
        if (argc != 1) q_fail("运行错误", "『取输入框内容』需要 1 个参数", line);
        static char buf[256];
        if (q_get_ctrl_text(ival_of(argv[0]), buf, (long)sizeof(buf)) < 0)
            return qstr(q_sdup0(""));
        return qstr(q_sdup0(buf));
    }
    case NA_SETFONT: {
        /* 阶段 8.8: 设字号(px) -> 0=成功; 12-48 */
        if (argc != 1) q_fail("运行错误", "『设字号』需要 1 个参数", line);
        return qint(q_set_fontsize((int)ival_of(argv[0])));
    }
    case NA_GETFONT: {
        /* 阶段 8.8: 取字号() -> 当前全局字号 */
        return qint(q_get_fontsize());
    }
    case NA_WINLAYER: {
        /* 阶段 8.8: 设窗口层级(窗口号, 层级) -> 0=普通 1=壁纸 2=图标 */
        if (argc != 2) q_fail("运行错误", "『设窗口层级』需要 2 个参数", line);
        return qint(q_win_layer(ival_of(argv[0]), ival_of(argv[1])));
    }
    case NA_PSCOUNT: {
        /* 阶段 8.9: 进程数() -> 存活进程数 (刷新内核缓存) */
        return qint(q_ps_count());
    }
    case NA_PSNAME: {
        /* 阶段 8.9: 取进程名(序) -> 进程名 (越界返回空串) */
        if (argc != 1) q_fail("运行错误", "『取进程名』需要 1 个参数", line);
        static char buf[32];
        q_ps_item(ival_of(argv[0]), buf, (long)sizeof(buf));
        return qstr(q_sdup0(buf));
    }
    case NA_PSPID: {
        /* 阶段 8.9: 取进程号(序) -> pid (越界 -1) */
        if (argc != 1) q_fail("运行错误", "『取进程号』需要 1 个参数", line);
        return qint(q_ps_item(ival_of(argv[0]), 0, 0));
    }
    case NA_KILL: {
        /* 阶段 8.9: 杀进程(pid) -> 0=成功; -1=失败 (自身/不存在/已退出) */
        if (argc != 1) q_fail("运行错误", "『杀进程』需要 1 个参数", line);
        return qint(q_kill(ival_of(argv[0])));
    }
    case NA_SELFPID: {
        /* 阶段 8.10: 取自身进程号() -> 本进程 pid */
        return qint(q_self_pid());
    }
    case NA_VSCGET: {
        /* 8.15: 取滚动值(控件号) -> 当前滚动位置 (点击箭头/槽后变化) */
        if (argc != 1) q_fail("运行错误", "『取滚动值』需要 1 个参数", line);
        return qint(q_vscroll_get(ival_of(argv[0])));
    }
    case NA_VSCSET: {
        /* 8.15: 设滚动最大(控件号, 最大值) —— 列表条目数变化时更新 */
        if (argc != 2) q_fail("运行错误", "『设滚动最大』需要 2 个参数", line);
        return qint(q_vscroll_set(ival_of(argv[0]), ival_of(argv[1])));
    }
    case NA_VSCPOS: {
        /* 8.15: 设滚动位置(控件号, 位置) —— 列表重建后恢复滚动位置 */
        if (argc != 2) q_fail("运行错误", "『设滚动位置』需要 2 个参数", line);
        return qint(q_vscroll_pos(ival_of(argv[0]), ival_of(argv[1])));
    }

    /* ============ 阶段 9a (8.23): 用户与权限 ============ */
    case NA_LOGIN: {
        /* 登录(用户名, 口令) -> uid (>=0 成功; -1 失败不改当前 uid) */
        if (argc != 2) q_fail("运行错误", "『登录』需要 2 个参数", line);
        char *nm = qval_to_str(argv[0]);
        char *pw = qval_to_str(argv[1]);
        return qint(q_login(nm, pw));
    }
    case NA_SETUID: {
        /* 设为用户(用户名) —— 登录成功后把当前进程切到该 uid (uid0 起步) */
        if (argc != 1) q_fail("运行错误", "『设为用户』需要 1 个参数", line);
        char *nm = qval_to_str(argv[0]);
        long r = q_setuid(nm);
        if (r != 0) q_fail("运行错误", "设为用户失败 (无此用户或无权限)", line);
        return qint(0);
    }
    case NA_WHOAMI: {
        /* 用户名() -> 当前用户名 */
        static char ubuf[64];
        long n = q_whoami(ubuf, sizeof(ubuf));
        if (n < 0) return qstr(q_sdup0(""));
        return qstr(q_sdup0(ubuf));
    }
    case NA_USERCNT:
        /* 取用户数() -> 用户总数 (登录界面/用户管理列用户) */
        return qint(q_user_count());
    case NA_USERNAME: {
        /* 取用户名(序) -> 用户名 (越界空串) */
        if (argc != 1) q_fail("运行错误", "『取用户名』需要 1 个参数", line);
        static char ubuf[64];
        long n = q_user_item(ival_of(argv[0]), ubuf, sizeof(ubuf));
        if (n < 0) return qstr(q_sdup0(""));
        return qstr(q_sdup0(ubuf));
    }
    case NA_USERADD: {
        /* 添加用户(名, 口令, 可运行清单) —— 仅管理员; 清单逗号分隔或 "*" */
        if (argc != 3) q_fail("运行错误", "『添加用户』需要 3 个参数 (名/口令/可运行清单)", line);
        char *nm = qval_to_str(argv[0]);
        char *pw = qval_to_str(argv[1]);
        char *ap = qval_to_str(argv[2]);
        long r = q_user_add(nm, pw, ap);
        if (r != 0) q_fail("运行错误", "添加用户失败 (重名/表满/需管理员)", line);
        return qint(0);
    }
    case NA_USERDEL: {
        /* 删除用户(名) —— 仅管理员; 不可删管理员 */
        if (argc != 1) q_fail("运行错误", "『删除用户』需要 1 个参数", line);
        char *nm = qval_to_str(argv[0]);
        long r = q_user_del(nm);
        if (r != 0) q_fail("运行错误", "删除用户失败 (无此用户/管理员受保护)", line);
        return qint(0);
    }
    case NA_ALLOWCNT:
        /* 取可运行数() -> 当前用户可运行应用条数 ("*"=1 条全部) */
        return qint(q_allow_count());
    case NA_ALLOWITEM: {
        /* 取可运行应用(序) -> 应用路径或 "*" (桌面按清单过滤图标用) */
        if (argc != 1) q_fail("运行错误", "『取可运行应用』需要 1 个参数", line);
        static char abuf[80];
        long n = q_allow_item(ival_of(argv[0]), abuf, sizeof(abuf));
        if (n < 0) return qstr(q_sdup0(""));
        return qstr(q_sdup0(abuf));
    }
    case NA_SHUTDOWN: {
        /* 关机() —— 仅管理员; cli+hlt */
        return qint(q_shutdown());
    }

    /* ---- 9a (8.23 续): UAC 提权 / 权限管理 / 控件几何 ---- */
    case NA_PRIVSPAWN: {
        /* 提权启动(应用, 管理员口令) -> 验证后以 uid0 启动 (UAC 确认链);
         * 失败返回 -1 (口令错/进程表满), UAC 窗提示 */
        if (argc < 2) q_fail("运行错误", "『提权启动』需要 2~3 个参数 (应用/管理员口令)", line);
        char *app = qval_to_str(argv[0]);
        char *pss = qval_to_str(argv[1]);
        return qint(q_priv_spawn(app, pss, 0));
    }
    case NA_PERMSET: {
        /* 改权限(用户, 应用, 允许) —— 仅管理员; 按用户名单项加/删 (属性窗) */
        if (argc != 3) q_fail("运行错误", "『改权限』需要 3 个参数 (用户/应用/允许)", line);
        char *usr = qval_to_str(argv[0]);
        char *app = qval_to_str(argv[1]);
        return qint(q_perm_set(usr, app, ival_of(argv[2])));
    }
    case NA_PERMQUERY: {
        /* 查权限(用户, 应用) -> 1=允许 0=拒绝 (属性窗加载时显示) */
        if (argc != 2) q_fail("运行错误", "『查权限』需要 2 个参数 (用户/应用)", line);
        char *usr = qval_to_str(argv[0]);
        char *app = qval_to_str(argv[1]);
        return qint(q_perm_query(usr, app));
    }
    case NA_CTRLPOS: {
        /* 取控件位置(控件号) -> x|y<<12 (快捷方式布局存取) */
        if (argc != 1) q_fail("运行错误", "『取控件位置』需要 1 个参数", line);
        return qint(q_ctrl_get_pos(ival_of(argv[0])));
    }
    case NA_CTRLMOVE: {
        /* 移动控件(控件号, x, y) —— 位置可调的核心 (JUI 微调/桌面布局) */
        if (argc != 3) q_fail("运行错误", "『移动控件』需要 3 个参数 (控件号/x/y)", line);
        return qint(q_ctrl_set_pos(ival_of(argv[0]), ival_of(argv[1]), ival_of(argv[2])));
    }

    /* 8.23d: 安全模式 + 鼠标位置 (UAC/锁屏共用) */
    case NA_SECURE: {
        /* 安全模式(1/0) —— 1: 全屏纯黑+任务栏隐藏+仅本进程窗口可操作;
         * 0: 复原。UAC/锁屏拉起时开, 退出前关。 */
        if (argc != 1) q_fail("运行错误", "『安全模式』需要 1 个参数 (1/0)", line);
        return qint(q_secure_mode(ival_of(argv[0])));
    }
    case NA_MPOS: {
        /* 取鼠标位置() -> x|y<<12 (锁屏壁纸检测鼠标划动唤醒) */
        return qint(q_mouse_pos());
    }
    case NA_SLEEPM: {
        /* 等待(毫秒) —— 真睡 8.23f; 上限 5000ms 防脚本笔误卡死 */
        if (argc != 1) q_fail("运行错误", "『等待』需要 1 个参数 (毫秒)", line);
        long m = ival_of(argv[0]);
        if (m < 0) m = 0;
        if (m > 5000) m = 5000;
        return qint(q_sleep_ms(m));
    }
    case NA_MWARP: {
        /* 设鼠标位置(横, 纵) —— 10-31i: 锁屏手势解锁后光标归中
         * (exec 渲染断档期间手部余动聚合曾把光标顶到屏角, 用户观感"惯性") */
        if (argc != 2) q_fail("运行错误", "『设鼠标位置』需要 2 个参数", line);
        return qint(q_mouse_warp(ival_of(argv[0]), ival_of(argv[1])));
    }
    }
    q_fail("运行错误", "未知的内建函数", line);
    return qnone();
}

/* ---- 执行 ---- */
static qval eval(u32 n);
static int exec_block(u32 b);
static int exec_stmt(u32 s);

/* ---- 10-31 性能优化: 用户函数名哈希桶 ----
 * 原 4 处 (eval_call/点击分发/窗口事件分发/检测回调) 各自线性扫
 * g_funcs; 统一 fn_find 哈希 (公式与 g_glob 桶同源)。g_funcs 是
 * .qbc 定长结构 (60B, 格式契约不可改), 名字长度缓存到 g_fn_len。
 * fn_hash_init 在 q_execute 开头调用 (装载/解析完成后函数表定型)。 */
#define FN_BKT 64
static int g_fn_bkt_head[FN_BKT];
static int g_fn_bkt_next[FUNC_MAX];
static u8  g_fn_len[FUNC_MAX];
static void fn_hash_init(void) {
    for (int i = 0; i < FN_BKT; i++) g_fn_bkt_head[i] = -1;
    for (int i = 0; i < g_func_n; i++) {
        const char *nm = g_funcs[i].name;
        u32 len = (u32)q_strlen(nm);
        g_fn_len[i] = (u8)len;
        u32 bkt = (len * 131u + (u8)nm[0]) & (FN_BKT - 1);
        g_fn_bkt_next[i] = g_fn_bkt_head[bkt];
        g_fn_bkt_head[bkt] = i;
    }
}
/* 按名字找函数序号; 找不到 -1 (语义同原线性扫) */
static int fn_find(const char *nm, u32 len) {
    if (len == 0) return -1;
    u32 bkt = (len * 131u + (u8)nm[0]) & (FN_BKT - 1);
    for (int i = g_fn_bkt_head[bkt]; i >= 0; i = g_fn_bkt_next[i])
        if ((u32)g_fn_len[i] == len &&
            q_memcmp(g_funcs[i].name, nm, (int)len) == 0) return i;
    return -1;
}

/* 调用用户函数 (eval_call 与点击事件分发共用):
 * 压帧 -> 绑参 -> 执行 -> 出栈; 返回值经 g_ret (return) 传递 */
static qval call_user_func(int fi, qval *argv, int argc, u32 line) {
    qfunc *f = &g_funcs[fi];
    if (f->nargs != argc)
        q_fail_n("运行错误", "函数『", 0, 0, "』的参数个数不符", line);
    if (g_frame_top >= FRAME_MAX)
        q_fail("运行错误", "调用层数过深 (递归太深)", line);
    qframe *fr = &g_frames[g_frame_top++];
    fr->n = 0;
    for (u32 p = f->params; p; p = g_nodes[p].next) {
        if (fr->n >= VARS_PER_FR) q_fail("运行错误", "局部变量过多", line);
        qvar *v = &fr->vars[fr->n++];
        q_memset(v, 0, sizeof(*v));
        q_memcpy(v->name, g_src + g_nodes[p].name_off,
                 (int)g_nodes[p].name_len);
        v->nl = (u8)g_nodes[p].name_len;
        v->name[g_nodes[p].name_len] = 0;
        v->v = qnone();
    }
    for (int k = 0; k < argc; k++) fr->vars[k].v = argv[k];
    int st = exec_block(f->body);
    qval rv = (st == 1) ? g_ret : qnone();
    g_frame_top--;
    return rv;
}

static qval eval_call(u32 n) {
    qnode *N = &g_nodes[n];
    const char *nm = g_src + N->name_off;
    u32 len = N->name_len;
    qval argv[ARG_MAX];
    int ai = 0;
    for (u32 p = N->a; p; p = g_nodes[p].c) {
        if (ai >= ARG_MAX) q_fail("运行错误", "实参太多", N->line);
        argv[ai++] = eval(p);
    }
    /* 10-31: native/函数双哈希查找 (原两段线性扫是解释器最大热点) */
    int ni = nat_find(nm, len);
    if (ni >= 0) return native_exec(ni, argv, ai, N->line);
    int fi = fn_find(nm, len);
    if (fi >= 0) {
        if (g_funcs[fi].nargs != ai)
            q_fail_n("运行错误", "函数『", N->name_off, N->name_len,
                     "』的参数个数不符", N->line);
        return call_user_func(fi, argv, ai, N->line);
    }
    q_fail_n("运行错误", "未定义的函数『", N->name_off, N->name_len, "』", N->line);
    return qnone();
}

static qval eval(u32 n) {
    qnode *N = &g_nodes[n];
    switch (N->kind) {
    case NLIT: return N->lit;
    case NVAR: {
        qvar *v = scope_find(N->name_off, N->name_len);
        if (!v) q_fail_n("运行错误", "未定义的变量『", N->name_off, N->name_len,
                         "』", N->line);
        return v->v;
    }
    case NBIN: {
        int op = N->op;
        qval l = eval(N->a);
        if (op == K_AND) { if (!truthy(l)) return qbool(0); return qbool(truthy(eval(N->b))); }
        if (op == K_OR)  { if (truthy(l))  return qbool(1); return qbool(truthy(eval(N->b))); }
        qval r = eval(N->b);
        switch (op) {
        case K_EQ: case K_NE: case K_GT: case K_GEQ: case K_LT: case K_LEQ:
            return compare(op, l, r, N->line);
        default:
            return arith(op, l, r, N->line);
        }
    }
    case NUN: {
        qval v = eval(N->a);
        if (N->op == K_NOT) return qbool(!truthy(v));
        if (N->op == K_SUB) {
            if (v.type == Q_INT) return qint(-v.as.i);
            if (v.type == Q_FLOAT) return qfloat(-v.as.f);
            q_fail("运行错误", "只能对数字取负", N->line);
        }
        q_fail("运行错误", "未知的一元运算", N->line);
    }
    case NCALL: return eval_call(n);
    case NARR: {
        qarr *a = arr_new();
        for (u32 p = N->a; p; p = g_nodes[p].c) arr_push(a, eval(p));
        qval v; v.type = Q_ARR; v.as.arr = a; return v;
    }
    }
    q_fail("运行错误", "无法求值的节点", N->line);
    return qnone();
}

/* ---- 阶段 6: GUI 执行支撑 ----
 * VM 侧布局: 控件按创建顺序自顶向下堆叠 (x=12; 标签行高 26, 按钮行高 32),
 * 窗口句柄 = 内核 1 基窗口号; 控件句柄 = 内核 1 基控件号 (存进 qithon 变量) */
#define Q_CTRLS_PER_WIN 16      /* 与内核 WM_MAX_CTRLS 一致 */
typedef struct { int used, w, h, next_y;
               int icon_cols, icon_gapx, icon_gapy, icon_idx; } qwin;  /* 阶段 8.2: 图标网格 */
static qwin g_qwins[8];         /* 内核 WM_MAX_WINDOWS=8 */

/* 点击事件绑定表: 控件号 -> qithon 函数名 (控件号复用时覆盖) */
typedef struct { int ctrl_id; char fn[NAME_MAX]; } qbind;
static qbind g_binds[64];
static int g_bind_n;
/* 阶段 8.1: 窗口级事件绑定 (右键 / 空白点击), 见上方前置声明 */

/* ---- 阶段 8.14: 检测按钮规则 (检测按钮 x ... 执行 f()) ----
 * 语句执行时注册到下表, NWSHOW 事件循环每轮求值:
 *   type 1 = 鼠标是否悬停在上边 (内核 SYS_ctrl_hover 查鼠标坐标在控件内)
 *   type 2 = 鼠标是否点击了它   (上轮 poll 的点击控件号与目标匹配即触发, 一次性)
 * 控件变量按名字存 —— NWSHOW 每轮 scope_find 取最新值 (重新加载界面后变量可能变) */
typedef struct {
    u32  ctrl_name_off, ctrl_name_len;   /* 控件变量名 (运行时查值) */
    int  type;                            /* 1=hover, 2=click */
    char fn[NAME_MAX];                    /* 回调 qithon 函数名 */
} detect_rule;
static detect_rule g_detects[32];
static int g_detect_n;
static int g_last_clicked_ctrl = 0;       /* 上轮 poll 点击的控件号 (检测后清零) */

static qwin *qwin_of(long win, u32 line) {
    if (win < 1 || win > 8) q_fail("运行错误", "窗口句柄越界", line);
    qwin *q = &g_qwins[win - 1];
    if (!q->used) q_fail("运行错误", "窗口尚未创建", line);
    return q;
}

static long win_id_of(qnode *N) {
    qvar *v = scope_find(N->name_off, N->name_len);
    if (!v || v->v.type != Q_INT)
        q_fail_n("运行错误", "变量『", N->name_off, N->name_len,
                 "』不是窗口句柄", N->line);
    return v->v.as.i;
}

static void bind_add(int ctrl_id, u32 name_off, u32 name_len, u32 line) {
    char fn[NAME_MAX];
    name_into(fn, name_off, name_len, line);
    bind_ctl_by_name(ctrl_id, fn);
}

/* 阶段 8.8: 按控件号 + 函数名字符串绑定 (NA_BINDCTL 用; bind_add 也调它) */
static void bind_ctl_by_name(int ctrl_id, const char *fn) {
    for (int i = 0; i < g_bind_n; i++)
        if (g_binds[i].ctrl_id == ctrl_id) {
            q_memcpy(g_binds[i].fn, fn, NAME_MAX); return;
        }
    if (g_bind_n >= (int)(sizeof(g_binds) / sizeof(g_binds[0])))
        q_fail("运行错误", "点击事件绑定表已满", 0);
    g_binds[g_bind_n].ctrl_id = ctrl_id;
    q_memcpy(g_binds[g_bind_n].fn, fn, NAME_MAX);
    g_bind_n++;
}

/* 清空某窗口的绑定 (清空控件时调用 —— 控件号会被复用, 旧绑定必须作废) */
static void bind_clear_win(long win) {
    int lo = (int)((win - 1) * Q_CTRLS_PER_WIN) + 1;
    int hi = lo + Q_CTRLS_PER_WIN - 1;
    int w = 0;
    for (int i = 0; i < g_bind_n; i++)
        if (g_binds[i].ctrl_id < lo || g_binds[i].ctrl_id > hi)
            g_binds[w++] = g_binds[i];
    g_bind_n = w;
}

/* 按字符串写全局变量 (阶段 8.8: .jui 控件 id 注入; 与源码变量同表可互查) */
static void scope_set_str(const char *name, qval v) {
    int len = q_strlen(name);
    if (len >= NAME_MAX) len = NAME_MAX - 1;
    /* 10-31: 走哈希桶查找 (原线性扫 g_glob 256 项; 公式同 scope_find) */
    {
        u32 bkt = ((u32)len * 131u + (u8)name[0]) & (SCOPE_BKT - 1);
        for (int bi = g_bkt_head[bkt]; bi >= 0; bi = g_bkt_next[bi])
            if ((u32)g_glob[bi].nl == (u32)len &&
                q_memcmp(g_glob[bi].name, name, len) == 0) {
                g_glob[bi].v = v; return;
            }
    }
    if (g_glob_n >= GLOB_MAX)
        q_fail("运行错误", "全局变量表已满 (jui 控件过多?)", 0);
    qvar *g = &g_glob[g_glob_n];
    q_memcpy(g->name, name, len);
    g->name[len] = 0;
    g->nl = (u8)len;
    g->v = v;
    /* 10-17: 入桶 (与 scope_set 同 hash) */
    {
        u32 bkt = ((u32)len * 131u + (u8)(g->name[0])) & (SCOPE_BKT - 1);
        g_bkt_next[g_glob_n] = g_bkt_head[bkt];
        g_bkt_head[bkt] = g_glob_n;
    }
    g_glob_n++;
}

/* ---- 阶段 8.8: .jui 容器解析 ---- */
static void jui_swap(unsigned char *b, long len) {
    long n = len < 1024 ? len / 2 : 512;   /* 首尾对调 (自反 = 加密即解密) */
    for (long i = 0; i < n; i++) {
        unsigned char t = b[i];
        b[i] = b[len - n + i];
        b[len - n + i] = t;
    }
}
static unsigned int jui_le32(const unsigned char *p) {
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}
static long jui_atol(const char *s) {
    long v = 0; int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

/* 载入 .jui: 读文件 -> 对调还原 -> 解析容器 -> 控件建到 win -> id 注入变量
 * 阶段 8.14: layer 参数非 NULL 时只加载 layer=xx 匹配的控件行 (创建图层);
 * NULL 加载全部 (旧行为)。返回创建的控件数; 失败返回 -1 (不 q_fail, 由调用方决定) */
static long q_load_ui_layer(const char *path, long win, const char *layer, u32 line) {
    static unsigned char ubuf[16 * 1024];   /* 16KB (.jui 限 16KB; 示例约 8KB) */
    long total = q_read_file(path, (char *)ubuf, (int)sizeof(ubuf));
    if (total <= 0) { q_sout("[qithon] .jui 不存在: "); q_sout(path); q_sout("\n"); return -1; }
    jui_swap(ubuf, total);                    /* 混金烤: 对调自反还原 */
    if (total < 20 || ubuf[0] != 'J' || ubuf[1] != 'U' ||
        ubuf[2] != 'I' || ubuf[3] != '1') {
        /* 宿主自测路径可能不对, 不 q_fail 中止; 实机走 ramfs 不会到这 */
        q_sout("[qithon] .jui 魔数不符 (宿主路径或文件问题): ");
        q_sout(path); q_sout("\n");
        return -1;
    }
    long ui_off = (long)jui_le32(ubuf + 8);
    long ui_len = (long)jui_le32(ubuf + 12);
    long R = (long)jui_le32(ubuf + 16);
    if (ui_off + ui_len > total || R > 16)
        q_fail("加载错误", ".jui 段表越界", line);

    /* 资源表: {名8 | 偏移4 | 总长4} -> 查名字得位置 */
    struct { char name[9]; long off, len; } res[16];
    for (long r = 0; r < R; r++) {
        const unsigned char *e = ubuf + 20 + r * 16;
        int k = 0;
        for (; k < 8 && e[k]; k++) res[r].name[k] = (char)e[k];
        res[r].name[k] = 0;
        res[r].off = (long)jui_le32(e + 8);
        res[r].len = (long)jui_le32(e + 12);
    }

    long made = 0;
    /* 8.16: 流式控件 (button/label) 最大底边 —— 加载完后推进 next_y,
     * 后续动态绘制 (列表按钮等) 才能从静态区下方开始堆叠不重叠 */
    long flow_max = 0;
    qwin *qw = qwin_of(win, line);
    char linebuf[256];
    long pos = 0;
    while (pos < ui_len) {
        /* 取一行 */
        int ln = 0;
        while (pos < ui_len && ln < (int)sizeof(linebuf) - 1) {
            char ch = (char)ubuf[ui_off + pos++];
            if (ch == '\n') break;
            linebuf[ln++] = ch;
        }
        linebuf[ln] = 0;
        if (!ln) continue;
        /* 按 '|' 拆字段 (就地 NUL) */
        char *parts[16]; int np = 0;
        parts[np++] = linebuf;
        for (int i = 0; linebuf[i] && np < 16; i++)
            if (linebuf[i] == '|') { linebuf[i] = 0; parts[np++] = &linebuf[i+1]; }
        /* kv 提取 (阶段 8.14: 加 layer 字段 —— 控件归属图层名) */
        char id[32] = "", text[128] = "", asset[32] = "", layern[32] = "";
        long x = 0, y = 0, cw = 80, ch2 = 32, w = 0, h = 0, vmax = 0, r_on = -1, rad = 0;
        for (int i = 1; i < np; i++) {
            char *eq = 0;
            for (char *p = parts[i]; *p; p++) if (*p == '=') { eq = p; break; }
            if (!eq) continue;
            *eq = 0; char *key = parts[i], *val = eq + 1;
            int kl = q_strlen(key), vl = q_strlen(val);
            if (kl == 2 && q_memcmp(key, "id", 2) == 0 && vl < 32)
                { q_memcpy(id, val, vl); id[vl] = 0; }
            else if (kl == 4 && q_memcmp(key, "text", 4) == 0 && vl < 128)
                { q_memcpy(text, val, vl); text[vl] = 0; }
            else if (kl == 5 && q_memcmp(key, "asset", 5) == 0 && vl < 32)
                { q_memcpy(asset, val, vl); asset[vl] = 0; }
            else if (kl == 5 && q_memcmp(key, "layer", 5) == 0 && vl < 32)
                { q_memcpy(layern, val, vl); layern[vl] = 0; }
            else if (kl == 1 && key[0] == 'x') x = jui_atol(val);
            else if (kl == 1 && key[0] == 'y') y = jui_atol(val);
            else if (kl == 1 && key[0] == 'w') w = jui_atol(val);
            else if (kl == 1 && key[0] == 'h') h = jui_atol(val);
            else if (kl == 4 && q_memcmp(key, "vmax", 4) == 0) vmax = jui_atol(val);
            else if (kl == 6 && q_memcmp(key, "radius", 6) == 0) rad = jui_atol(val);
            else if (kl == 9 && q_memcmp(key, "resizable", 9) == 0) r_on = jui_atol(val);
            else if (kl == 5 && q_memcmp(key, "title", 5) == 0)   /* 8.16: win 行标题 (此前从未解析, 恒默认) */
                { q_memcpy(text, val, vl < 128 ? vl : 127); text[vl < 128 ? vl : 127] = 0; }
        }
        cw = w ? w : cw; ch2 = h ? h : ch2;
        char *tp = parts[0];
        /* 8.14: 图层筛选 —— layer 参数非 NULL 时跳过不匹配行; win 行始终生效 */
        if (layer && q_memcmp(tp, "win", 3) != 0 &&
            q_strcmp(layern, layer) != 0)
            continue;
        if (q_memcmp(tp, "win", 3) == 0) {
            q_gui_title(win, text[0] ? text : "NDNUTO 应用");
            q_gui_size(win, (int)w, (int)h);
            /* 8.16: 同步 qwin 尺寸 —— 动态按钮自适应满宽用 q->w,
             * 不同步则连接界面后满宽按钮还是旧窗口宽 (400) */
            if (w > 0 && h > 0) { qw->w = (int)w; qw->h = (int)h; }
            /* 8.17: win 行可拉伸字段 (0=禁; 默认 1=开) */
            if (r_on >= 0) q_gui_resizable(win, r_on ? 1 : 0);
        } else if (q_memcmp(tp, "button", 6) == 0) {
            long cid = q_gui_button(win, x | (y << 12) | (cw << 24) | (ch2 << 36), text);
            if (rad > 0 && cid > 0) q_ctrl_radius(cid, rad);   /* 9a: JUI radius */
            if (cid > 0 && id[0]) { scope_set_str(id, qint(cid)); made++; }
            if (y + ch2 > flow_max) flow_max = y + ch2;   /* 8.16: 流式底边 */
        } else if (q_memcmp(tp, "label", 5) == 0) {
            long cid = q_gui_label(win, x | (y << 12), text);
            if (cid > 0 && id[0]) { scope_set_str(id, qint(cid)); made++; }
            if (y + 25 > flow_max) flow_max = y + 25;      /* 8.16: 行高≈25 (20px 字号) */
        } else if (q_memcmp(tp, "input", 5) == 0) {
            long cid = q_gui_input(win, x | (y << 12) | (cw << 24) | (ch2 << 36));
            if (cid > 0 && id[0]) { scope_set_str(id, qint(cid)); made++; }
        } else if (q_memcmp(tp, "textarea", 8) == 0) {
            /* 12-14: 多行文本区 (记事本): 自动换行+视口+回车/退格 */
            long cid = q_gui_textarea(win, x | (y << 12) | (cw << 24) | (ch2 << 36));
            if (cid > 0 && id[0]) { scope_set_str(id, qint(cid)); made++; }
        } else if (q_memcmp(tp, "scroll", 6) == 0) {
            /* 8.15: 滚动条 (h=轨道高度, vmax=最大值; x 自动贴窗口右缘) */
            long cid = q_gui_vscroll(win, y | (ch2 << 12));
            if (cid > 0) {
                if (vmax > 0) q_vscroll_set(cid, vmax);
                if (id[0]) { scope_set_str(id, qint(cid)); made++; }
            }
        } else if (q_memcmp(tp, "image", 5) == 0) {
            /* 查资源表 -> RLE 解码 -> 建图片控件 */
            long ri = -1;
            for (long r = 0; r < R; r++)
                if (q_memcmp(res[r].name, asset, q_strlen(asset)) == 0 &&
                    (u32)q_strlen(res[r].name) == (u32)q_strlen(asset)) { ri = r; break; }
            if (ri < 0) continue;
            long iw = (long)jui_le32(ubuf + res[ri].off);
            long ih = (long)jui_le32(ubuf + res[ri].off + 4);
            if (iw < 1 || ih < 1 || iw * ih > 4096) continue;   /* 64×64 */
            static unsigned int imgbuf[4096];   /* 16KB (64×64=4096像素, ≤16KB) */
            long dst = 0, p = res[ri].off + 8, end = res[ri].off + res[ri].len;
            while (dst < iw * ih && p + 8 <= end) {
                unsigned int cnt = jui_le32(ubuf + p), val = jui_le32(ubuf + p + 4);
                p += 8;
                for (unsigned int k = 0; k < cnt && dst < iw * ih; k++)
                    imgbuf[dst++] = val;
            }
            long blen = iw * ih * 4;
            /* 打包像素数 (16bit): 128×128=16384, 字节数×4 由内核还原 */
            long xywhl = x | (y << 12) | (iw << 24) | ((long)ih << 36) |
                         ((iw * ih) << 48);
            long cid = q_gui_image(win, xywhl, imgbuf);
            if (cid > 0 && id[0]) { scope_set_str(id, qint(cid)); made++; }
        }
    }
    /* 8.16: 推进自动堆叠起点 —— 动态绘制 (列表等) 从静态区下方开始 */
    if (flow_max > 0) qw->next_y = (int)(flow_max + 2);
    return made;
}

/* 事件循环: 把内核交来的点击分发到绑定的 qithon 函数。
 * 函数 0 参数直接调用; 1 参数把控件号传进去 (如 点项目(点击序号)) */
static void gui_dispatch_click(long ctrl_id) {
    for (int i = 0; i < g_bind_n; i++) {
        if (g_binds[i].ctrl_id != (int)ctrl_id) continue;
        int fi = fn_find(g_binds[i].fn, (u32)q_strlen(g_binds[i].fn));
        if (fi < 0) q_fail("运行错误", "点击事件绑定的函数未定义", 0);
        if (g_funcs[fi].nargs == 0) {
            call_user_func(fi, 0, 0, 0);
        } else if (g_funcs[fi].nargs == 1) {
            qval a = qint(ctrl_id);
            call_user_func(fi, &a, 1, 0);
        } else {
            q_fail("运行错误", "点击事件函数最多接受 1 个参数", 0);
        }
        return;
    }
}

/* 阶段 8.14: 检测按钮回调 —— 按函数名调用 0 参 qithon 函数 (NWSHOW 每轮触发) */
static void call_detect_fn(const char *fn_name) {
    int fi = fn_find(fn_name, (u32)q_strlen(fn_name));
    if (fi < 0) { q_sout("[qithon] 检测按钮回调函数未定义: ");
                  q_sout(fn_name); q_sout("\n"); return; }
    if (g_funcs[fi].nargs == 0) call_user_func(fi, 0, 0, 0);
}

/* 阶段 8.1: 窗口级事件分发 (右键 -2 / 空白点击 -3)。
 * 命中窗口无绑定则忽略 (如 FM 运行期右键桌面背景 -> 桌面在让出不轮询)。
 * 处理函数不带参数, 用 事件窗口/事件横坐标/事件纵坐标 查询详情。 */
static void win_event_dispatch(char binds[][NAME_MAX], const char *what) {
    long win = q_ev_info() & 0xFF;   /* 1 基, 0=无 */
    if (win < 1 || win > 8) return;
    char *fn = binds[win - 1];
    if (!fn[0]) return;
    int fi = fn_find(fn, (u32)q_strlen(fn));
    if (fi < 0)
        q_fail(what, "窗口事件绑定的函数未定义", 0);
    if (g_funcs[fi].nargs != 0)
        q_fail("运行错误", "窗口事件函数不能带参数 (用 事件窗口/事件横坐标/事件纵坐标 查询)", 0);
    call_user_func(fi, 0, 0, 0);
}

static int exec_stmt(u32 s) {
    qnode *N = &g_nodes[s];
    switch (N->kind) {
    case NLET: case NTOSS: {
        qval v = eval(N->a);
        scope_set(N->name_off, N->name_len, v);
        return 0;
    }
    case NCONV: {
        qvar *v = scope_find(N->name_off, N->name_len);
        if (!v) q_fail_n("运行错误", "要转换的变量『", N->name_off, N->name_len,
                         "』未定义", N->line);
        v->v = q_convert(v->v, N->op, N->line);
        return 0;
    }
    case NPRINT: {
        int first = 1;
        for (u32 p = N->a; p; p = g_nodes[p].c) {
            if (!first) q_out(" ", 1);
            first = 0;
            char *t = qval_to_str(eval(p));
            q_out(t, q_strlen(t));
        }
        q_out("\n", 1);
        return 0;
    }
    case NIF: {
        u32 cur = s;
        while (g_nodes[cur].kind == NIF) {
            if (truthy(eval(g_nodes[cur].a)))
                return exec_block(g_nodes[cur].b);
            if (!g_nodes[cur].c) return 0;
            cur = g_nodes[cur].c;   /* 嵌套 NIF (否则如果) 或 NBLOCK (否则) */
        }
        return exec_block(cur);
    }
    case NWHILE: {
        for (;;) {
            if (!truthy(eval(N->a))) break;
            int st = exec_block(N->b);
            if (st == 1 || st == 2) return st;   /* 返回 / 跳出 冒泡 */
            /* st==3 继续: 下一轮 */
        }
        return 0;
    }
    case NFOR: {
        qval seq = eval(N->a);
        if (seq.type == Q_ARR) {
            qarr *a = (qarr *)seq.as.arr;
            for (u16 i = 0; i < a->len; i++) {
                scope_set(N->name_off, N->name_len, a->items[i]);
                int st = exec_block(N->b);
                if (st == 1) return st;
                if (st == 2) break;
            }
        } else if (seq.type == Q_STR) {
            const char *p = seq.as.s;
            while (*p) {
                int L = utf8_len((u8)*p);
                if (!L) L = 1;
                scope_set(N->name_off, N->name_len, qstr(q_strdup(p, L)));
                int st = exec_block(N->b);
                if (st == 1) return st;
                if (st == 2) break;
                p += L;
            }
        } else if (seq.type == Q_INT) {
            for (i64 i = 0; i < seq.as.i; i++) {
                scope_set(N->name_off, N->name_len, qint(i));
                int st = exec_block(N->b);
                if (st == 1) return st;
                if (st == 2) break;
            }
        } else {
            q_fail("运行错误", "『对于』只能遍历数组、字符串或整数", N->line);
        }
        return 0;
    }
    case NRETURN: {
        g_ret = N->a ? eval(N->a) : qnone();
        return 1;
    }
    case NBREAK: return 2;
    case NCONT:  return 3;
    case NASK: {
        char *p = qval_to_str(eval(N->a));
        q_sout(p);
        q_sout("\n[qithon] 提示: 输入系统调用将在阶段 6 接入, 变量暂置为『空』\n");
        scope_set(N->name_off, N->name_len, qnone());
        return 0;
    }
    case NIMP: return 0;      /* v1: 内建模块无需真实导入 */
    case NFUNCDEF: return 0;  /* 解析阶段已注册进函数表 */
    case NEXPRST: eval(N->a); return 0;
    /* ---- 阶段 6: GUI 原语执行 ---- */
    case NWCREATE: {
        char wname[NAME_MAX];
        name_into(wname, N->name_off, N->name_len, N->line);
        /* op=1: 无框窗口 —— 空标题传入, 内核据 title[0]==0 建 plain 窗口 (桌面背景) */
        long id = q_gui_create(N->op ? "" : wname, 400, 300);   /* 默认尺寸, 之后可 设置..大小 */
        if (id <= 0) q_fail("运行错误", "创建窗口失败 (窗口已达上限)", N->line);
        q_memset(&g_qwins[id - 1], 0, sizeof(qwin));
        g_qwins[id - 1].used = 1;
        g_qwins[id - 1].w = 400;
        g_qwins[id - 1].h = 300;
        scope_set(N->name_off, N->name_len, qint(id));
        return 0;
    }
    case NWSETTITLE: {
        long win = win_id_of(N);
        char *t = qval_to_str(eval(N->a));
        q_gui_title(win, t);
        return 0;
    }
    case NWSETSIZE: {
        long win = win_id_of(N);
        int w = (int)ival_of(eval(N->a));
        int h = (int)ival_of(eval(N->b));
        q_gui_size(win, w, h);
        qwin *q = qwin_of(win, N->line);
        q->w = w; q->h = h;
        return 0;
    }
    case NWADDLBL: {
        long win = win_id_of(N);
        char *t = qval_to_str(eval(N->a));
        qwin *q = qwin_of(win, N->line);
        long y = q->next_y;
        int fpx = N->c ? (int)ival_of(eval(N->c)) : 0;   /* 阶段 7: 字体大小为 N (存于 c) */
        long cid = q_gui_label(win, 12 | (y << 12) | ((long)fpx << 24), t);
        if (cid <= 0) q_fail("运行错误", "控件已达上限 (每窗口 16 个)", N->line);
        if (N->b)
            scope_set(g_nodes[N->b].name_off, g_nodes[N->b].name_len, qint(cid));
        q->next_y = (int)(y + 34);
        return 0;
    }
    case NWADDBTN: {
        long win = win_id_of(N);
        char *t = qval_to_str(eval(N->a));
        qwin *q = qwin_of(win, N->line);
        long y = q->next_y;
        int bw;
        if (N->lit.as.i)
            bw = (int)ival_of(eval((u32)N->lit.as.i));   /* 阶段 8: 宽度 N (桌面图标) */
        else
            bw = q->w - 24;                              /* 自适应满宽 (列表) */
        if (bw < 60) bw = 60;
        long cid = q_gui_button(win, 12 | (y << 12) | ((long)bw << 24), t);
        if (cid <= 0) q_fail("运行错误", "控件已达上限 (每窗口 16 个)", N->line);
        if (N->c)   /* 绑定点击事件 F */
            bind_add((int)cid, g_nodes[N->c].name_off,
                     g_nodes[N->c].name_len, N->line);
        if (N->b)   /* 命名为 V */
            scope_set(g_nodes[N->b].name_off, g_nodes[N->b].name_len, qint(cid));
        q->next_y = (int)(y + 42);
        return 0;
    }
    case NWSETTEXT: {
        /* 设置 X 显示 T: X 为控件句柄变量 (更新标签/按钮文本) */
        qvar *v = scope_find(N->name_off, N->name_len);
        if (!v || v->v.type != Q_INT)
            q_fail_n("运行错误", "变量『", N->name_off, N->name_len,
                     "』不是控件句柄", N->line);
        char *t = qval_to_str(eval(N->a));
        q_gui_settext(v->v.as.i, t);
        return 0;
    }
    case NWCLEAR: {
        long win = win_id_of(N);
        q_gui_clear(win);
        qwin *q = qwin_of(win, N->line);
        q->next_y = 0;   /* 布局从头再来 */
        q->icon_cols = 0; q->icon_idx = 0;   /* 阶段 8.2: 图标网格也重置 */
        bind_clear_win(win);                 /* 控件号将复用, 旧绑定作废 */
        return 0;
    }
    case NWSHOW: {
        /* 显示 X: 事件循环 —— 泵内核事件, 分发给绑定的函数。
         * ev > 0 = 控件点击; -2 = 右键; -3 = 空白点击;
         * -1 = 宿主桩模拟窗口关闭 (实机永不返回, 由 退出程序/运行文件 结束进程) */
        (void)win_id_of(N);
        {
            /* 12-12 键盘延迟观测: 每 200 轮打心跳 + 键盘累计 (破案后撤)。
             * 12-12d: q_fmt_i(hb_rounds) 大数字每条向池灌 2 块 → 59 万轮时
             * 池爆 → 死机 (自观测炸了观测对象)。改 q_out_num 零池分配。 */
            static long hb_rounds = 0;
            for (;;) {
                long ev = q_gui_poll();
                if (ev == -1) return 0;
                if (++hb_rounds % 200 == 0) {
                    q_out("[hb] r ", 8);
                    q_out_num(hb_rounds);
                    q_out(" k ", 3);
                    q_out_num(hb_key_seen);
                    q_out("\n", 1);
                }
            if (ev == -4) {   /* 阶段 8.5: 主窗口被 ✕ 关闭 -> 退出
                10-31 观测: 曾发生登录进程进 NWSHOW 首轮即静默退出
                (pid2/3 秒退循环, 无任何日志) —— 退出前留串口证据 */
                q_sout("[qithon] poll=-4 本进程已无可见窗口, 自动退出\n");
                q_exit(0);
            }
            if (ev == -2) { win_event_dispatch(g_rc_binds, "右键事件错误"); continue; }
            if (ev == -3) { win_event_dispatch(g_empty_binds, "空白点击事件错误"); continue; }
            if (ev > 0) {
                g_last_clicked_ctrl = (int)ev;   /* 8.14: 记录本轮点击 (检测按钮用) */
                gui_dispatch_click(ev);
            }
            /* 阶段 8.14: 检测按钮规则 —— 每轮求值:
             *   悬停: 内核查鼠标坐标是否在控件内 (SYS_ctrl_hover)
             *   点击: 上轮 poll 点击的控件号匹配即触发 (一次性, 检测后清零)
             * 控件号每轮从变量重读 —— 重新加载/创建图层后变量更新自动跟随 */
            for (int i = 0; i < g_detect_n; i++) {
                detect_rule *r = &g_detects[i];
                qvar *v = scope_find(r->ctrl_name_off, r->ctrl_name_len);
                if (!v || v->v.type != Q_INT) continue;
                int cid = (int)v->v.as.i;
                int fire = 0;
                if (r->type == 1) {
                    fire = (int)q_gui_hover(cid);
                } else if (r->type == 2) {
                    if (g_last_clicked_ctrl == cid) {
                        g_last_clicked_ctrl = 0;
                        fire = 1;
                    }
                }
                if (fire) call_detect_fn(r->fn);
            }
            g_last_clicked_ctrl = 0;   /* 每轮清: 点击是瞬时事件 */
            /* 阶段 8.7: 每轮弹键盚事件, 非 0 且窗口绑了按键事件则分发 (记事本打字地基)
             * 12-12: 改弹空队列 —— 原来每轮只弹 1 个事件, 循环一轮做完整渲染
             * 光标层管理+脏区检查, 消费速率<生产速率时队列堆积 = "按键 1 秒
             * 才响应" (用户实报)。连打连发, 队列实时清空; g_last_key 取最后
             * 一个 (按键事件函数语义: 最近一次按键, 无批量绑定概念)。 */
            for (;;) {
                long k = q_key_poll();
                if (k == 0) break;
                g_last_key = k;
                hb_key_seen++;
                win_event_dispatch(g_key_binds, "按键事件错误");
            }
            }
        }
    }
    case NWPACK:
        return 0;   /* 自动布局: v1 控件创建时已自动堆叠, 规范占位 */
    case NWSETBG: {
        /* 阶段 8: 设置 X 的背景颜色等于 N —— 整窗涂色 (桌面背景) */
        long win = win_id_of(N);
        long color = ival_of(eval(N->a));
        q_gui_paint(win, color);
        return 0;
    }
    case NWRCLICK: {
        /* 阶段 8.1: 设置 X 的右键事件等于 F (F 为 0 参函数名) */
        long win = win_id_of(N);
        char fn[NAME_MAX];
        name_into(fn, g_nodes[N->a].name_off, g_nodes[N->a].name_len, N->line);
        q_memcpy(g_rc_binds[win - 1], fn, NAME_MAX);
        return 0;
    }
    case NWEMPTY: {
        /* 阶段 8.1: 设置 X 的空白点击等于 F (无控件命中的左键点击) */
        long win = win_id_of(N);
        char fn[NAME_MAX];
        name_into(fn, g_nodes[N->a].name_off, g_nodes[N->a].name_len, N->line);
        q_memcpy(g_empty_binds[win - 1], fn, NAME_MAX);
        return 0;
    }
    case NWKEY: {
        /* 阶段 8.7: 设置 X 的按键事件等于 F (事件循环每轮弹键盜事件, 非 0 调 F) */
        long win = win_id_of(N);
        char fn[NAME_MAX];
        name_into(fn, g_nodes[N->a].name_off, g_nodes[N->a].name_len, N->line);
        q_memcpy(g_key_binds[win - 1], fn, NAME_MAX);
        return 0;
    }
    case NWEILINK: {
        /* 阶段 8.13: 为 X 连接界面(路径) —— name=目标窗口变量, .a=路径表达式。
         * 等价 载入界面(路径, X) 但失败直接报错 (用户要的"通顺自然语序") */
        qvar *v = scope_find(N->name_off, N->name_len);
        if (!v || v->v.type != Q_INT)
            q_fail_n("运行错误", "变量『", N->name_off, N->name_len,
                     "』不是窗口句柄", N->line);
        char *path = qval_to_str(eval(N->a));
        long r = q_load_ui_layer(path, v->v.as.i, 0, N->line);
        if (r < 0) q_fail("加载错误", ".jui 界面文件不存在或格式不符", N->line);
        return 0;
    }
    case NCLRSCREEN: {
        /* 阶段 8.14: 清除屏幕() —— 清空本应用全部窗口控件 + 重置 VM 布局 */
        for (int i = 0; i < 8; i++) {
            if (!g_qwins[i].used) continue;
            q_gui_clear(i + 1);
            g_qwins[i].next_y = 0;
            g_qwins[i].icon_idx = 0;
        }
        g_detect_n = 0;   /* 界面清了, 旧检测规则指向的控件已失效, 一并清 */
        return 0;
    }
    case NRELOADUI: {
        /* 阶段 8.14: 重新加载(路径) —— 本应用主窗口 (第一个 used 的 qwin)
         * 先清屏再加载; 点按钮换界面一步到位 */
        char *path = qval_to_str(eval(N->a));
        long win = 0;
        for (int i = 0; i < 8; i++) {
            if (g_qwins[i].used) { win = i + 1; break; }
        }
        if (!win) q_fail("运行错误", "本应用没有窗口可重新加载", N->line);
        q_gui_clear(win);
        g_qwins[win - 1].next_y = 0;
        g_qwins[win - 1].icon_idx = 0;
        g_detect_n = 0;
        long r = q_load_ui_layer(path, win, 0, N->line);
        if (r < 0) q_fail("加载错误", ".jui 界面文件不存在或格式不符", N->line);
        return 0;
    }
    case NCREATELAYER: {
        /* 阶段 8.14: 创建图层 变量(路径, 层名) —— 只加载 .jui 中 layer=层名
         * 的控件到主窗口; 变量记录该图层控件数 (叠加多图层做非全屏 UI) */
        char *path = qval_to_str(eval(N->a));
        char *layer = qval_to_str(eval(N->b));
        long win = 0;
        for (int i = 0; i < 8; i++) {
            if (g_qwins[i].used) { win = i + 1; break; }
        }
        if (!win) q_fail("运行错误", "本应用没有窗口可加载图层", N->line);
        long r = q_load_ui_layer(path, win, layer, N->line);
        if (r < 0) q_fail("加载错误", ".jui 界面文件不存在或格式不符", N->line);
        scope_set(N->name_off, N->name_len, qint(r));
        return 0;
    }
    case NDETECT: {
        /* 阶段 8.14: 检测按钮 xxx 鼠标是否... / 执行 函数()
         * 语句执行时注册规则 (不立即求值), NWSHOW 事件循环每轮检查 */
        if (g_detect_n >= 32) q_fail("运行错误", "检测规则超过上限 32", N->line);
        detect_rule *r = &g_detects[g_detect_n++];
        r->ctrl_name_off = N->name_off;
        r->ctrl_name_len = N->name_len;
        r->type = N->op;
        name_into(r->fn, N->a, N->b, N->line);
        return 0;
    }
    case NWADDMENU: {
        /* 阶段 8.2: 在 X 里边绘制菜单项显示 T [绑定点击事件 F] [命名为 V]
         * 满宽 (窗口宽-24), 行高 30, 自动堆叠 (next_y += 34) */
        long win = win_id_of(N);
        char *t = qval_to_str(eval(N->a));
        qwin *q = qwin_of(win, N->line);
        long y = q->next_y;
        int mw = q->w - 24;
        if (mw < 40) mw = 40;
        long cid = q_gui_menuitem(win, 12 | (y << 12) | ((long)mw << 24), t);
        if (cid <= 0) q_fail("运行错误", "控件已达上限 (每窗口 16 个)", N->line);
        if (N->c) bind_add((int)cid, g_nodes[N->c].name_off,
                           g_nodes[N->c].name_len, N->line);
        if (N->b) scope_set(g_nodes[N->b].name_off, g_nodes[N->b].name_len, qint(cid));
        q->next_y = (int)(y + 34);
        return 0;
    }
    case NWADDICON: {
        /* 阶段 8.2: 在 X 里边绘制图标显示 T [颜色 N] [绑定点击事件 F] [命名为 V]
         * 位置由 qwin 图标网格算 (设置..图标网格等于 列数,横距,纵距) */
        long win = win_id_of(N);
        char *t = qval_to_str(eval(N->a));
        qwin *q = qwin_of(win, N->line);
        long color = N->lit.as.i ? ival_of(eval((u32)N->lit.as.i)) : 0x3A6EA5;
        if (q->icon_cols < 1) { q->icon_cols = 6; q->icon_gapx = 120; q->icon_gapy = 110; }
        int col = q->icon_idx % q->icon_cols;
        int row = q->icon_idx / q->icon_cols;
        int x = 16 + col * q->icon_gapx;
        int y = 40 + row * q->icon_gapy;
        long cid = q_gui_icon(win, x | (y << 12) | (color << 24), t);
        if (cid <= 0) q_fail("运行错误", "控件已达上限 (每窗口 16 个)", N->line);
        if (N->c) bind_add((int)cid, g_nodes[N->c].name_off,
                           g_nodes[N->c].name_len, N->line);
        if (N->b) scope_set(g_nodes[N->b].name_off, g_nodes[N->b].name_len, qint(cid));
        q->icon_idx++;
        return 0;
    }
    case NWADDVSCROLL: {
        /* 8.15: 在 X 里边绘制滚动条 (纵 Y, 高度 H) [绑定点击事件 F] [命名为 V]
         * 横坐标内核自动贴窗口右缘; 最大值经 native 设滚动最大 更新 */
        long win = win_id_of(N);
        long y = ival_of(eval(N->a));
        long h = ival_of(eval((u32)N->lit.as.i));
        if (h < 32) h = 32;
        if (y < 0) y = 0;
        long cid = q_gui_vscroll(win, y | (h << 12));
        if (cid <= 0) q_fail("运行错误", "控件已达上限 (每窗口 16 个)", N->line);
        if (N->c) bind_add((int)cid, g_nodes[N->c].name_off,
                           g_nodes[N->c].name_len, N->line);
        if (N->b) scope_set(g_nodes[N->b].name_off, g_nodes[N->b].name_len, qint(cid));
        return 0;
    }
    case NWSETRES: {
        /* 8.17: 设置 X 的窗口拉伸等于 值 —— 0=禁 (无最大化键/菜单项、
         * 右下角不可拉、边缘不变双向箭头), 1=开 (默认) */
        long win = win_id_of(N);
        long on = ival_of(eval(N->a));
        q_gui_resizable(win, on ? 1 : 0);
        return 0;
    }
    case NWSETGRID: {
        /* 阶段 8.2: 设置 X 的图标网格等于 列数, 横距, 纵距 */
        long win = win_id_of(N);
        qwin *q = qwin_of(win, N->line);
        q->icon_cols = (int)ival_of(eval(N->a));
        q->icon_gapx = (int)ival_of(eval(N->b));
        q->icon_gapy = (int)ival_of(eval(N->c));
        q->icon_idx = 0;
        return 0;
    }
    }
    return 0;
}

static int exec_block(u32 b) {
    for (u32 p = g_nodes[b].a; p; p = g_nodes[p].next) {
        int st = exec_stmt(p);
        if (st) return st;
    }
    return 0;
}

/* ---- 错误输出 ---- */
static void bputn(char *buf, int *n, int cap, const char *s, int L) {
    for (int i = 0; i < L && *n < cap - 1; i++) buf[(*n)++] = s[i];
}
static void bput(char *buf, int *n, int cap, const char *s) {
    bputn(buf, n, cap, s, q_strlen(s));
}
static void q_emit_tail(char *buf, int *n, int cap, u32 line) {
    if (line) {
        bput(buf, n, cap, " (第 ");
        *n += put_i64(buf + *n, (i64)line);
        bput(buf, n, cap, " 行)");
    }
    bput(buf, n, cap, ")\n");
}
static void q_fail(const char *what, const char *detail, u32 line) {
    char buf[320]; int n = 0;
    bput(buf, &n, (int)sizeof(buf), "[qithon] ");
    bput(buf, &n, (int)sizeof(buf), what);
    bput(buf, &n, (int)sizeof(buf), ": ");
    bput(buf, &n, (int)sizeof(buf), detail);
    q_emit_tail(buf, &n, (int)sizeof(buf), line);
    q_out(buf, n);
    q_exit(1);
}
static void q_fail_n(const char *what, const char *pre, u32 off, u32 len,
                     const char *post, u32 line) {
    char buf[320]; int n = 0;
    bput(buf, &n, (int)sizeof(buf), "[qithon] ");
    bput(buf, &n, (int)sizeof(buf), what);
    bput(buf, &n, (int)sizeof(buf), ": ");
    bput(buf, &n, (int)sizeof(buf), pre);
    if (len > 40) len = 40;
    bputn(buf, &n, (int)sizeof(buf), g_src + off, (int)len);
    bput(buf, &n, (int)sizeof(buf), post);
    q_emit_tail(buf, &n, (int)sizeof(buf), line);
    q_out(buf, n);
    q_exit(1);
}

/* ---- 总入口 ---- */
/* ============================================================
 * 阶段 8: qithon 字节码编译 (.jky → .qbc)
 *
 * .qbc = 词法+语法完成那一刻的内存池快照 (AST 序列化)。
 * 文件不可读 (二进制节点数组), VM 装载后跳过词法/语法直接执行。
 * 类比 Java: .jky=源码, .qbc=.class, qithon VM=JVM。
 *
 * 格式 (小端, 与 x86_64 ABI 一致):
 *   header(24B): magic + src_len + strs_top + node_top + func_n + prog
 *   g_src[src_len]          (源码文本, 供变量名/函数名查找)
 *   g_strs[strs_top]        (字符串池, 字面量在里)
 *   g_nodes[node_top*48]    (AST 节点; NLIT/Q_STR 的 lit.as.s 转/从偏移)
 *   g_funcs[func_n*60]      (函数表: name[48]+params(4)+body(4)+nargs(4), 定长无指针)
 * ============================================================ */
#define QBC_MAGIC 0x51424301u   /* 'Q' 'B' 'C' 0x01 */
#define QBC_HDR_SZ 24

/* 编译阶段: lex + parse → 返回程序根节点号 (不执行) */
static u32 q_compile(void) {
    g_strs_top = 0;
    g_node_top = 1;
    g_func_n = 0; g_glob_n = 0; g_frame_top = 0; g_arr_used = 0;
    bkt_init();   /* 10-17: 哈希桶复位 (与 g_glob_n 同步; 否则旧链指向脏槽) */
    g_ret = qnone();
#ifdef QITHON_HOST_TEST
    g_rand = (u64)clock() * 2654435761ULL + 88172645463325252ULL;
#else
    g_rand = q_rdtsc() ^ 88172645463325252ULL;
#endif
    if (!g_rand) g_rand = 88172645463325252ULL;

    q_sout("[qithon] GRND qithon 树遍历解释器 v1 启动\n");

    lex();
    u32 prog = parse_block();
    if (pk()->kind != T_EOF)
        q_fail("语法错误", "程序结构不完整 (多余的『结束』或缺少配对)", pk()->line);

    q_sout("[qithon] 词法+语法完成: 源码 ");
    { char *s = q_fmt_i(g_src_len); q_sout(s); }
    q_sout(" 字节, 记号 ");
    { char *s = q_fmt_i(g_tok_n - 1); q_sout(s); }
    q_sout(" 个, AST 节点 ");
    { char *s = q_fmt_i((i64)(g_node_top - 1)); q_sout(s); }
    q_sout(" 个\n");

    return prog;
}

/* 执行阶段: 找『主』函数调用, 否则执行顶层语句 */
static int q_execute(u32 prog) {
    /* 10-31 性能优化: 执行前一次性建 native/函数名哈希表
     * (.qbc/.jky 两条装载路径的唯一公共执行入口; 此时函数表已定型) */
    nat_hash_init();
    fn_hash_init();
    int main_idx = fn_find("主", 3);
    if (main_idx >= 0) {
        qfunc *f = &g_funcs[main_idx];
        if (f->nargs != 0) q_fail("运行错误", "入口函数『主』不能带参数", 0);
        if (g_frame_top >= FRAME_MAX) q_fail("运行错误", "调用层数过深", 0);
        qframe *fr = &g_frames[g_frame_top++];
        fr->n = 0;
        int st = exec_block(f->body);
        (void)st;
        g_frame_top--;
    } else {
        exec_block(prog);
    }
    q_sout("[qithon] 程序执行完成\n");
    return 0;
}

static int q_run(void) {
    u32 prog = q_compile();
    return q_execute(prog);
}

/* 序列化: NLIT/Q_STR 节点的 lit.as.s (指针) → 偏移 (相对 g_strs) */
static void qbc_fixup_ptrs_to_offsets(void) {
    for (int i = 1; i < g_node_top; i++) {
        if (g_nodes[i].kind == NLIT && g_nodes[i].lit.type == Q_STR)
            g_nodes[i].lit.as.i = (i64)(g_nodes[i].lit.as.s - g_strs);
    }
}

/* 反序列化: 偏移 → 指针 */
static void qbc_fixup_offsets_to_ptrs(void) {
    for (int i = 1; i < g_node_top; i++) {
        if (g_nodes[i].kind == NLIT && g_nodes[i].lit.type == Q_STR)
            g_nodes[i].lit.as.s = g_strs + (int)g_nodes[i].lit.as.i;
    }
}

/* ============================================================
 * 平台层: GRND freestanding (syscall) / 宿主机 (stdio)
 * ============================================================ */
#ifndef QITHON_HOST_TEST

#define SYS_write  0
#define SYS_yield  1           /* yield() 让出 CPU */
#define SYS_exit   3
#define SYS_getpid 2                  /* 阶段 8.10: 任务管理器标自身行用 */
#define SYS_open  10
#define SYS_read  11
#define SYS_close 12
#define SYS_exec  13          /* exec(path, arg) */
#define SYS_dir_select 14      /* dir_select(prefix) -> 条目数 */
#define SYS_dir_fetch  15      /* dir_fetch(idx, buf, len) */
#define SYS_time       16      /* time() -> 单调 tick (~10ms) */
#define SYS_win_create  20
#define SYS_win_title   21
#define SYS_win_size    22
#define SYS_win_label   23
#define SYS_win_button  24
#define SYS_win_settext 25
#define SYS_win_poll    26
#define SYS_win_clear   27
#define SYS_win_reset   28
#define SYS_spawn       29         /* 阶段 8: spawn(path, arg) -> pid */
#define SYS_check_child 30         /* 阶段 8: check_child(pid) */
#define SYS_win_paint   31         /* 阶段 8: win_paint(win, color) */
#define SYS_ev_info     32         /* 阶段 8.1: 右键/空白点击信息 */
#define SYS_win_close   33         /* 阶段 8.1: 关自己的窗口 */
#define SYS_win_at      34         /* 阶段 8.1: 移动自己的窗口 */
#define SYS_screen      35         /* 阶段 8.1: 屏幕尺寸 (自适应布局) */
#define SYS_win_menuitem 36        /* 阶段 8.2: 菜单项 */
#define SYS_win_icon     37         /* 阶段 8.2: 桌面图标 */
#define SYS_win_select   38         /* 阶段 8.2: 选中控件高亮 */
#define SYS_key_poll     39         /* 阶段 8.5: 弹键盘事件 */
#define SYS_disk_ok      40         /* 阶段 8.6: FAT16 挂载状态 */
#define SYS_disk_write   41         /* disk_write(name, buf, len) */
#define SYS_disk_read    42         /* disk_read(name, buf, cap) */
#define SYS_disk_list    43         /* disk_list() -> 根目录文件数 (缓存) */
#define SYS_disk_item    44         /* disk_item(idx, buf, cap) -> 大小 */
#define SYS_disk_del     80         /* 9a 续: disk_del(name) (UAC 清请求; 45=win_input 已占) */
#define SYS_secure_mode  77         /* 8.23d: secure_mode(1/0) UAC/锁屏安全模式 */
#define SYS_mouse_pos    78         /* 8.23d: mouse_pos() -> x|y<<12 */
#define SYS_mouse_warp  81         /* 10-31i: mouse_warp(x,y) 光标归中 (锁屏解锁; 79=sleep_ms, 80=disk_del 已占) */
#define SYS_sleep_ms     79         /* 8.23f: sleep_ms(ms) hlt 真睡 (根治忙轮询烧 CPU) */
#define SYS_win_input    45         /* 8.8: 输入框控件 */
#define SYS_win_textarea 82         /* 12-14: 多行文本区 (记事本) */
#define SYS_win_image    46         /* 8.8: 图片控件 */
#define SYS_win_gettext  47
#define SYS_set_fontsize   48
#define SYS_get_fontsize   49
#define SYS_win_layer      50
#define SYS_ps            51         /* 阶段 8.9: 进程数 (刷新缓存) */
#define SYS_ps_item       52         /* 阶段 8.9: ps_item(idx, buf, cap) -> pid */
#define SYS_kill          53         /* 阶段 8.9: kill(pid) 终止其他进程 */
#define SYS_ctrl_hover   54         /* 8.14: ctrl_hover(ctrl_id) -> 鼠标在控件内? */
#define SYS_win_vscroll   55       /* 8.15: vscroll(win, y|h<<12) -> 控件号 (x 自动贴右缘) */
#define SYS_vscroll_get   56       /* 8.15: vscroll_get(ctrl) -> 当前滚动值 */
#define SYS_vscroll_set   57       /* 8.15: vscroll_set(ctrl, vmax) 设最大值 (值钒位) */
#define SYS_vscroll_pos   58       /* 8.15: vscroll_pos(ctrl, value) 设当前值 */
#define SYS_win_resizable 59       /* 8.17: win_resizable(win, on) 设可拉伸 (0=禁, 1=开) */
/* 阶段 9a (8.23): 用户与权限 (号段与 kernel/proc/proc.h 同步!) */
#define SYS_login        60       /* login(name, pass) -> uid / -1 */
#define SYS_setuid       61       /* setuid(name); uid0 可设任意 */
#define SYS_user_add     62       /* user_add(name, pass, allowed_csv); 仅 uid0 */
#define SYS_user_del     63       /* user_del(name); 仅 uid0 */
#define SYS_user_count   64       /* user_count() */
#define SYS_user_item    65       /* user_item(idx, buf, len) */
#define SYS_whoami       66       /* whoami(buf, len) */
#define SYS_allow_count  67       /* allow_count() */
#define SYS_allow_item   68       /* allow_item(idx, buf, len) */
#define SYS_shutdown     69       /* shutdown(); 仅 uid0 */
/* 9a (8.23 续): UAC/权限/控件几何 (号段与 kernel/proc/proc.h 同步!) */
#define SYS_priv_spawn    70       /* priv_spawn(app, admin_pass, arg) -> pid/-1 */
#define SYS_perm_set      71       /* perm_set(user, app, allow); 仅 uid0 */
#define SYS_perm_query    72       /* perm_query(user, app) -> 1/0 */
#define SYS_ctrl_radius   73       /* ctrl_radius(ctrl, r) 设圆角 (.jui radius) */
#define SYS_ctrl_get_pos  75       /* ctrl_get_pos(ctrl) -> x|y<<12 */
#define SYS_ctrl_set_pos  76       /* ctrl_set_pos(ctrl, x, y) 移动控件 */

static long sys3(long nr, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                      : "rcx", "r11", "memory");
    return ret;
}
static long sys0(long nr) {
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(nr) : "rcx", "r11", "memory");
    return ret;
}
static u64 q_rdtsc(void) {
    u32 lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

static void q_out(const char *s, int len) {
    sys3(SYS_write, 1, (long)s, (long)len);
}
/* exit(code): code=0 正常 (全部退出后内核重启文件管理器);
 * code=1 请求回桌面 (阶段 4 演示循环); q_fail 也走 1 —— 崩溃不停留在桌面,
 * 避免解析崩溃导致的重启死循环 */
static void q_exit(int code) {
    sys3(SYS_exit, (long)code, 0, 0);
    for (;;) __asm__ volatile ("hlt");
}

/* ---- 平台桥实现 (内核 = syscall) ---- */
static long q_dir_count(const char *prefix) {
    return sys3(SYS_dir_select, (long)prefix, 0, 0);
}
static long q_dir_item(long idx, char *buf, int cap) {
    return sys3(SYS_dir_fetch, idx, (long)buf, (long)cap);
}
static long q_read_file(const char *path, char *buf, int cap) {
    long fd = sys3(SYS_open, (long)path, 0, 0);
    if (fd < 0) return -1;
    long total = 0;
    while (total < cap - 1) {
        long n = sys3(SYS_read, fd, (long)(buf + total),
                      (long)(cap - 1 - (int)total));
        if (n <= 0) break;
        total += n;
    }
    sys3(SYS_close, fd, 0, 0);
    return total;   /* 0 = 空文件, -1 = 打不开 */
}
static long q_run_file(const char *path) {
    /* exec qithon 自身 + 参数页传脚本路径; 成功则本进程被替换, 不返回 */
    return sys3(SYS_exec, (long)"/apps/qithon.bin", (long)path, 0);
}
static long q_time_ticks(void) { return sys0(SYS_time); }

/* GUI 桥: UTF-8 直传 syscall (阶段 7 起内核 fb 走 UTF-8 矢量字体) */
static long q_gui_create(const char *utf8, int w, int h) {
    return sys3(SYS_win_create, (long)utf8, w, h);
}
static long q_gui_title(long win, const char *utf8) {
    return sys3(SYS_win_title, win, (long)utf8, 0);
}
static long q_gui_size(long win, int w, int h) {
    return sys3(SYS_win_size, win, w, h);
}
static long q_gui_label(long win, long xy, const char *utf8) {
    return sys3(SYS_win_label, win, xy, (long)utf8);
}
static long q_gui_button(long win, long xyw, const char *utf8) {
    return sys3(SYS_win_button, win, xyw, (long)utf8);
}
static long q_gui_settext(long ctrl, const char *utf8) {
    return sys3(SYS_win_settext, ctrl, (long)utf8, 0);
}
static long q_gui_poll(void) { return sys0(SYS_win_poll); }
static long q_gui_clear(long win) { return sys3(SYS_win_clear, win, 0, 0); }
static long q_gui_hover(long ctrl_id) { return sys3(SYS_ctrl_hover, ctrl_id, 0, 0); }
static long q_gui_reset(void) { return sys0(SYS_win_reset); }

/* 阶段 8: 桌面环境桥 */
static void q_yield(void) { sys0(SYS_yield); }
static long q_spawn(const char *script) {
    /* 固定以 qithon 运行时装载目标脚本; 返回新进程 pid
     * 自动补 apps/ 前缀 (用户态传 "记事本.qbc" -> ramfs 查 "apps/记事本.qbc") */
    static char full[256];
    int has_slash = 0;
    for (int i = 0; script[i]; i++) if (script[i] == '/') { has_slash = 1; break; }
    if (!has_slash) {
        int sl = q_strlen(script);
        if (sl > 250) return 0;
        q_memcpy(full, "apps/", 5);
        q_memcpy(full + 5, script, sl);
        full[5 + sl] = 0;
        script = full;
    }
    return sys3(SYS_spawn, (long)"/apps/qithon.bin", (long)script, 0);
}
static long q_check_child(long pid) { return sys3(SYS_check_child, pid, 0, 0); }
static long q_gui_paint(long win, long color) {
    return sys3(SYS_win_paint, win, color, 0);
}

/* 阶段 8.2: 菜单项 / 图标 / 选中 桥 */
static long q_gui_menuitem(long win, long xyw, const char *utf8) {
    return sys3(SYS_win_menuitem, win, xyw, (long)utf8);
}
static long q_gui_icon(long win, long xyc, const char *utf8) {
    return sys3(SYS_win_icon, win, xyc, (long)utf8);
}
static long q_select_ctrl(long id) {
    return sys3(SYS_win_select, id, 0, 0);
}
static long q_key_poll(void) { return sys0(SYS_key_poll); }

/* 阶段 8.6: 磁盘 FAT16 桥 */
static long q_disk_ok(void) { return sys0(SYS_disk_ok); }
static long q_disk_write(const char *name, const char *data, long len) {
    return sys3(SYS_disk_write, (long)name, (long)data, len);
}
static long q_disk_read(const char *name, char *buf, long cap) {
    return sys3(SYS_disk_read, (long)name, (long)buf, cap);
}
static long q_disk_count(void) { return sys0(SYS_disk_list); }
static long q_disk_item(long idx, char *buf, long cap) {
    return sys3(SYS_disk_item, idx, (long)buf, cap);
}
static long q_disk_del(const char *name) {   /* 9a 续: UAC 清中转请求 */
    return sys3(SYS_disk_del, (long)name, 0, 0);
}
static long q_last_key(void) { return g_last_key; }

/* 阶段 8.8: .jui 控件桥 */
static long q_gui_input(long win, long xywh) {
    return sys3(SYS_win_input, win, xywh, 0);
}
static long q_gui_textarea(long win, long xywh) {
    return sys3(SYS_win_textarea, win, xywh, 0);
}
static long q_gui_image(long win, long xywhlen, const void *px) {
    return sys3(SYS_win_image, win, xywhlen, (long)px);
}
static long q_get_ctrl_text(long cid, char *buf, long cap) {
    return sys3(SYS_win_gettext, cid, (long)buf, cap);
}
static long q_set_fontsize(int px) { return sys3(SYS_set_fontsize, px, 0, 0); }
static long q_get_fontsize(void) { return sys0(SYS_get_fontsize); }
static long q_win_layer(long win, long layer) { return sys3(SYS_win_layer, win, layer, 0); }

/* ---- 阶段 9a (8.23): 用户与权限 native 桥 ----
 * 命名避关键字前缀: 登录/用户名/关机 安全; 取用户数/取用户名 以"取"开头
 * 但 "取" 不是关键字 (只有 取入/取余), 词法完整标识符不撞 */
static long q_login(const char *name, const char *pass) {
    return sys3(SYS_login, (long)name, (long)pass, 0);
}
static long q_setuid(const char *name) {
    return sys3(SYS_setuid, (long)name, 0, 0);
}
static long q_whoami(char *buf, long cap) {
    return sys3(SYS_whoami, (long)buf, cap, 0);
}
static long q_user_count(void) { return sys3(SYS_user_count, 0, 0, 0); }
static long q_user_item(long idx, char *buf, long cap) {
    return sys3(SYS_user_item, idx, (long)buf, cap);
}
static long q_user_add(const char *name, const char *pass, const char *apps) {
    return sys3(SYS_user_add, (long)name, (long)pass, (long)apps);
}
static long q_user_del(const char *name) {
    return sys3(SYS_user_del, (long)name, 0, 0);
}
static long q_allow_count(void) { return sys3(SYS_allow_count, 0, 0, 0); }
static long q_allow_item(long idx, char *buf, long cap) {
    return sys3(SYS_allow_item, idx, (long)buf, cap);
}
static long q_shutdown(void) { return sys3(SYS_shutdown, 0, 0, 0); }
/* 9a (8.23 续): UAC 提权 / 权限管理 / 控件几何 */
static long q_priv_spawn(const char *app, const char *pass, const char *arg) {
    return sys3(SYS_priv_spawn, (long)app, (long)pass, (long)arg);
}
static long q_perm_set(const char *user, const char *app, long allow) {
    return sys3(SYS_perm_set, (long)user, (long)app, allow);
}
static long q_perm_query(const char *user, const char *app) {
    return sys3(SYS_perm_query, (long)user, (long)app, 0);
}
static long q_ctrl_radius(long ctrl, long r) {
    return sys3(SYS_ctrl_radius, ctrl, r, 0);
}
static long q_ctrl_get_pos(long ctrl) {
    return sys3(SYS_ctrl_get_pos, ctrl, 0, 0);
}
static long q_ctrl_set_pos(long ctrl, long x, long y) {
    return sys3(SYS_ctrl_set_pos, ctrl, x, y);
}
static long q_secure_mode(long on) {
    return sys3(SYS_secure_mode, on, 0, 0);
}
static long q_mouse_pos(void) {
    return sys3(SYS_mouse_pos, 0, 0, 0);
}
static long q_mouse_warp(long x, long y) {
    return sys3(SYS_mouse_warp, x, y, 0);
}
static long q_sleep_ms(long ms) {
    return sys3(SYS_sleep_ms, ms, 0, 0);
}

/* 阶段 8.9: 任务管理器桥 */
static long q_ps_count(void) { return sys0(SYS_ps); }
static long q_ps_item(long idx, char *buf, long cap) {
    return sys3(SYS_ps_item, idx, (long)buf, cap);
}
static long q_kill(long pid) { return sys3(SYS_kill, pid, 0, 0); }
static long q_self_pid(void) { return sys0(SYS_getpid); }

/* 8.15: 滚动条桥 (创建/读值/设最大) */
static long q_gui_vscroll(long win, long yh) {
    return sys3(SYS_win_vscroll, win, yh, 0);
}
static long q_vscroll_get(long cid) { return sys3(SYS_vscroll_get, cid, 0, 0); }
static long q_vscroll_set(long cid, long vmax) {
    return sys3(SYS_vscroll_set, cid, vmax, 0);
}
static long q_vscroll_pos(long cid, long pos) {
    return sys3(SYS_vscroll_pos, cid, pos, 0);
}
static long q_gui_resizable(long win, long on) {
    return sys3(SYS_win_resizable, win, on, 0);
}

/* 阶段 8.1: 右键菜单 / 自适应布局桥 */
static long q_ev_info(void) { return sys0(SYS_ev_info); }
static long q_win_close(long win) { return sys3(SYS_win_close, win, 0, 0); }
static long q_win_at(long win, long x, long y) {
    return sys3(SYS_win_at, win, x, y);
}
static long q_screen(void) { return sys0(SYS_screen); }

static const char Q_DEFAULT_SCRIPT[] = "/apps/demo.jky";
static char g_script[256];

/* 入口必须位于二进制最前 (0x400000): 内核预置现场固定跳该地址,
 * 多函数程序不保证 .text 首函数是 _start, 故用专用段锚定 (见 user.ld) */
__attribute__((section(".text.entry")))
void _start(void) {
    /* 阶段 6/8.14: 内核参数页 (代码区 192 页之后的独立页) 存脚本路径;
     * 无参数 (首字节 0) 时回落默认演示脚本。
     * 8.14 前参数页在 0x47F000 (代码区最后一页), qithon BSS 一涨就踩掉参数
     * —— 现挪出代码区, 与 proc.h USER_ARG_PAGE 保持一致。
     * 地址 = 0x400000 + 192*4096 = 0x4C0000。此处是硬编码 (用户程序不便
     * include 内核头): proc.h 的 USER_CODE_PAGES 再改时必须同步这里!
     * (曾错位成 0x4A0000 差 32 页, qithon 读到全零页误判无参数,
     *  桌面进程全跑成 demo.jky 无限崩溃循环) */
    const char *argp = (const char *)(0x400000ULL + 192 * 4096);
    int al = 0;
    while (al < 255 && argp[al]) { g_script[al] = argp[al]; al++; }
    g_script[al] = 0;
    const char *script = (al > 0) ? g_script : Q_DEFAULT_SCRIPT;

    /* 重置窗口管理器: 清掉上一进程残留的窗口 (本进程重新建) */
    q_gui_reset();

    long fd = sys3(SYS_open, (long)script, 0, 0);
    if (fd < 0 && script != Q_DEFAULT_SCRIPT) {
        script = Q_DEFAULT_SCRIPT;
        fd = sys3(SYS_open, (long)Q_DEFAULT_SCRIPT, 0, 0);
    }
    if (fd < 0) q_fail("加载错误", "找不到脚本 (请检查 initramfs)", 0);

    /* 阶段 8: 先读 24 字节探测是否 .qbc (AST 字节码) */
    u8 hdr[24];
    long hn = sys3(SYS_read, fd, (long)hdr, QBC_HDR_SZ);
    if (hn >= 4 && *(u32*)hdr == QBC_MAGIC) {
        /* ---- .qbc 装载路径: 分段读入各池, 跳过词法/语法 ---- */
        u32 src_len  = *(u32*)(hdr + 4);
        u32 strs_top = *(u32*)(hdr + 8);
        u32 node_top = *(u32*)(hdr + 12);
        u32 func_n   = *(u32*)(hdr + 16);
        u32 prog     = *(u32*)(hdr + 20);
        /* 读源码 → g_src (供变量名/函数名查找) */
        long rd = sys3(SYS_read, fd, (long)g_src, src_len);
        if (rd != src_len) q_fail("加载错误", ".qbc 源码段读取失败", 0);
        g_src[src_len] = 0;
        g_src_len = (int)src_len;
        /* 读字符串池 → g_strs */
        rd = sys3(SYS_read, fd, (long)g_strs, strs_top);
        if (rd != strs_top) q_fail("加载错误", ".qbc 字符串段读取失败", 0);
        g_strs_top = (int)strs_top;
        /* 读节点 → g_nodes */
        long node_bytes = (long)node_top * (long)sizeof(qnode);
        rd = sys3(SYS_read, fd, (long)g_nodes, node_bytes);
        if (rd != node_bytes) q_fail("加载错误", ".qbc 节点段读取失败", 0);
        g_node_top = (int)node_top;
        /* 读函数表 → g_funcs (定长无指针, 直接读) */
        if (func_n > 0) {
            long fb = (long)func_n * (long)sizeof(qfunc);
            rd = sys3(SYS_read, fd, (long)g_funcs, fb);
            if (rd != fb) q_fail("加载错误", ".qbc 函数表段读取失败", 0);
        }
        g_func_n = (int)func_n;
        sys3(SYS_close, fd, 0, 0);
        /* 偏移 → 指针 */
        qbc_fixup_offsets_to_ptrs();
        /* 初始化运行时状态 (g_func_n 已从文件装载) */
        g_glob_n = 0; g_frame_top = 0; g_arr_used = 0;
        bkt_init();   /* 10-17: 同步复位哈希桶 */
        g_ret = qnone();
        g_rand = q_rdtsc() ^ 88172645463325252ULL;
        if (!g_rand) g_rand = 88172645463325252ULL;
        q_sout("[qithon] .qbc 装载完成: 节点 ");
        { char *s = q_fmt_i((i64)(g_node_top - 1)); q_sout(s); }
        q_sout(" 个, 函数 ");
        { char *s = q_fmt_i((i64)g_func_n); q_sout(s); }
        q_sout(" 个, 直接执行\n");
        q_execute(prog);
        q_exit(0);
        for (;;) __asm__ volatile ("hlt");
    }

    /* ---- 文本路径: 回退 header 到 g_src, 继续读 ---- */
    if (hn > 0) {
        q_memcpy(g_src, (const char*)hdr, (int)hn);
    }
    long total = hn;
    while (total < SRC_MAX - 1) {
        long n = sys3(SYS_read, fd, (long)(g_src + total),
                      (long)(SRC_MAX - 1 - (int)total));
        if (n <= 0) break;
        total += n;
    }
    sys3(SYS_close, fd, 0, 0);
    if (total <= 0) q_fail("加载错误", "脚本为空或读取失败", 0);
    g_src[total] = 0;
    g_src_len = (int)total;
    q_run();
    q_exit(0);   /* 脚本正常结束: 内核随后重启文件管理器 */
    for (;;) __asm__ volatile ("hlt");
}

#else /* QITHON_HOST_TEST */

static void q_out(const char *s, int len) {
    fwrite(s, 1, (size_t)len, stdout);
}
static void q_exit(int code) {
    exit(code);
}

/* ---- 平台桥实现 (宿主 = 打印桩; 目录/控件号模拟内核行为) ----
 * 自测目的: 验证 FM 脚本的 解析/建列表/编号推导/目录逻辑 全链路 */
static char g_host_prefix[64];
static long host_ctrl_seq = 0;   /* 窗口 1 的控件序号 (0 基, 公式同内核) */

static long q_dir_count(const char *prefix) {
    int i = 0;
    while (prefix[i] && i < 63) { g_host_prefix[i] = prefix[i]; i++; }
    g_host_prefix[i] = 0;
    if (i == 0) return 2;                    /* 根: apps/ boot/ */
    if (strcmp(prefix, "apps/") == 0) return 10;
    if (strcmp(prefix, "boot/") == 0) return 1;
    return 0;
}
static long q_dir_item(long idx, char *buf, int cap) {
    static const char *ROOT[] = { "apps/", "boot/" };
    static const char *APPS[] = { "demo.jky", "hello.txt", "prog_a.bin",
                                  "prog_b.bin", "qithon.bin", "文件管理器.jky",
                                  "文件查看器.jky", "桌面.jky",
                                  "文件管理器.jkl", "文件查看器.jkl" };
    static const char *BOOT[] = { "kernel.elf" };
    const char **tab; long n;
    if (g_host_prefix[0] == 0)        { tab = ROOT; n = 2; }
    else if (strcmp(g_host_prefix, "apps/") == 0) { tab = APPS; n = 10; }
    else                              { tab = BOOT; n = 1; }
    if (idx < 0 || idx >= n) return -1;
    int L = (int)strlen(tab[idx]);
    if (L > cap - 1) L = cap - 1;
    memcpy(buf, tab[idx], (size_t)L);
    buf[L] = 0;
    return L;
}
static long q_read_file(const char *path, char *buf, int cap) {
    /* 自测 CWD = 远端 apps/ 目录, initramfs 在 ../initramfs */
    char rp[300];
    const char *p = path;
    while (*p == '/') p++;
    snprintf(rp, sizeof(rp), "../initramfs/%s", p);
    FILE *f = fopen(rp, "rb");
    if (!f) return -1;
    int n = (int)fread(buf, 1, (size_t)cap - 1, f);
    fclose(f);
    return n;
}
static long q_run_file(const char *path) {
    printf("[gui] 运行文件: %s\n", path);
    return 0;   /* 桩: 模拟 exec 成功后继续往下走 */
}
/* 9a (8.23): 用户与权限桩 (宿主自测无内核, 登录/锁屏脚本只验证语法链) */
static long q_login(const char *name, const char *pass) {
    printf("[gui] 登录: %s\n", name); (void)pass; return 0;
}
static long q_setuid(const char *name) {
    printf("[gui] 设为用户: %s\n", name); return 0;
}
static long q_whoami(char *buf, long cap) {
    if (cap > 0) { snprintf(buf, (size_t)cap, "管理员"); }
    return 0;
}
static long q_user_count(void) { return 2; }
static long q_user_item(long idx, char *buf, long cap) {
    const char *s = (idx == 0) ? "管理员" : "访客";
    if (cap > 0) snprintf(buf, (size_t)cap, "%s", s);
    return 0;
}
static long q_user_add(const char *name, const char *pass, const char *apps) {
    printf("[gui] 添加用户: %s 清单=%s\n", name, apps ? apps : "");
    (void)pass; return 0;
}
static long q_user_del(const char *name) {
    printf("[gui] 删除用户: %s\n", name); return 0;
}
static long q_allow_count(void) { return 1; }
static long q_allow_item(long idx, char *buf, long cap) {
    if (idx == 0 && cap > 0) snprintf(buf, (size_t)cap, "*");
    return 0;
}
static long q_shutdown(void) { printf("[gui] 关机\n"); return 0; }
/* 9a (8.23 续): UAC/权限/控件几何桩 (宿主自测) */
static long q_priv_spawn(const char *app, const char *pass, const char *arg) {
    printf("[gui] 提权启动: %s (口令=%s)\n", app, pass); (void)arg; return 1;
}
static long q_perm_set(const char *user, const char *app, long allow) {
    printf("[gui] 改权限: %s %s %s\n", user, app, allow ? "允许" : "拒绝");
    return 0;
}
static long q_perm_query(const char *user, const char *app) {
    printf("[gui] 查权限: %s / %s\n", user, app); return 1;
}
static long q_ctrl_radius(long ctrl, long r) {
    printf("[gui] 控件 %ld 圆角=%ld\n", ctrl, r); return 0;
}
static long q_ctrl_get_pos(long ctrl) {
    printf("[gui] 取控件位置: %ld\n", ctrl); return 0;
}
static long q_ctrl_set_pos(long ctrl, long x, long y) {
    printf("[gui] 移动控件: %ld -> (%ld,%ld)\n", ctrl, x, y); return 0;
}
static long secure_mode_stub(long on) { (void)on; return 0; }
static long q_secure_mode(long on) {   /* 8.23d: host 桩 (静默, 防锁屏自测刷屏) */
    return on ? secure_mode_stub(on) : secure_mode_stub(on);
}
static long q_mouse_pos(void) {        /* 8.23d: host 桩 (静默: 锁屏自测循环百万次调用, 不能 printf) */
    return 512 | (384L << 12);
}
static long q_mouse_warp(long x, long y) { (void)x; (void)y; return 0; }  /* 10-31i: host 桩 (静默) */
static long q_sleep_ms(long ms) {     /* 8.23f: host 桩 (静默防刷屏; 宿主无需真睡) */
    (void)ms; return 0;
}
static long q_gui_create(const char *utf8, int w, int h) {
    printf("[gui] 创建窗口 '%s' (%dx%d)\n", utf8, w, h);
    host_ctrl_seq = 0;
    return 1;
}
static long q_gui_title(long win, const char *utf8) {
    printf("[gui] 窗口 %ld 标题: %s\n", win, utf8);
    return 0;
}
static long q_gui_size(long win, int w, int h) {
    printf("[gui] 窗口 %ld 大小: %dx%d\n", win, w, h);
    return 0;
}
static long q_gui_label(long win, long xy, const char *utf8) {
    printf("[gui] 标签@(%ld,%ld): %s\n", xy & 0xFFF, (xy >> 12) & 0xFFF, utf8);
    return (win - 1) * 16 + (host_ctrl_seq++) + 1;
}
static long q_gui_button(long win, long xyw, const char *utf8) {
    printf("[gui] 按钮@(%ld,%ld,%ld): %s\n",
           xyw & 0xFFF, (xyw >> 12) & 0xFFF, (xyw >> 24) & 0xFFFFF, utf8);
    return (win - 1) * 16 + (host_ctrl_seq++) + 1;
}
static long q_gui_settext(long ctrl, const char *utf8) {
    printf("[gui] 控件 %ld 改文本: %s\n", ctrl, utf8);
    return 0;
}
static long q_gui_poll(void) {
    return -1;   /* 桩: 无事件 -> 事件循环立即结束 (窗口关闭) */
}
static long q_gui_clear(long win) {
    printf("[gui] 清空窗口 %ld 的控件\n", win);
    host_ctrl_seq = 0;
    return 0;
}
static long q_gui_hover(long ctrl_id) {
    printf("[gui] 悬停检测: 控件 %ld (宿主无鼠标, 恒 0)\n", ctrl_id);
    return 0;   /* 桩: 宿主模式无鼠标 */
}
static long q_gui_reset(void) {
    printf("[gui] 重置窗口管理器\n");
    host_ctrl_seq = 0;
    return 0;
}
/* 阶段 8: 桌面环境桩 (10-31: q_yield/q_key_poll 静音 —— 锁屏自测循环每轮调用,
 * 曾把构建日志刷出百万行) */
static void q_yield(void) {
}
static long q_spawn(const char *script) {
    printf("[gui] 启动应用: %s\n", script);
    return 3;   /* 模拟新进程 pid */
}
static long q_check_child(long pid) {
    printf("[gui] 查子进程 %ld\n", pid);
    return 1;   /* 桩: 视为已退出 -> 等待循环立即结束 */
}
static long q_gui_paint(long win, long color) {
    printf("[gui] 窗口 %ld 涂色 %ld\n", win, color);
    return 0;
}
/* 阶段 8.2: 菜单项 / 图标 / 选中 桩 */
static long q_gui_menuitem(long win, long xyw, const char *utf8) {
    printf("[gui] 菜单项@(%ld,%ld,%ld): %s\n",
           xyw & 0xFFF, (xyw >> 12) & 0xFFF, (xyw >> 24) & 0xFFFFF, utf8);
    return (win - 1) * 16 + (host_ctrl_seq++) + 1;
}
static long q_gui_icon(long win, long xyc, const char *utf8) {
    printf("[gui] 图标@(%ld,%ld) 色%ld: %s\n",
           xyc & 0xFFF, (xyc >> 12) & 0xFFF, (xyc >> 24) & 0xFFFFFF, utf8);
    return (win - 1) * 16 + (host_ctrl_seq++) + 1;
}
static long q_select_ctrl(long id) {
    printf("[gui] 选中控件 %ld\n", id);
    return 0;
}
static long q_key_poll(void) {
    return 0;   /* 桩: 无事件 (10-31 静音: 锁屏循环高频调用防刷屏) */
}
/* 阶段 8.1: 右键菜单 / 自适应布局桩 */
static long q_ev_info(void) {
    return 1 | (100L << 8) | (100L << 20);   /* 窗口 1 @ (100,100) */
}
static long q_win_close(long win) {
    printf("[gui] 关闭窗口 %ld\n", win);
    return 0;
}
static long q_win_at(long win, long x, long y) {
    printf("[gui] 移动窗口 %ld -> (%ld,%ld)\n", win, x, y);
    return 0;
}
static long q_screen(void) {
    return 1024 | (768L << 16);   /* 桩: 1024x768 */
}
/* 阶段 8.6: 磁盘 FAT16 桩 (自测只验语法/调用链) */
static long q_disk_ok(void) {
    printf("[gui] 磁盘就绪\n");
    return 1;
}
static long q_disk_write(const char *name, const char *data, long len) {
    printf("[gui] 保存磁盘文件 %s (%ld B): %s\n", name, len, data);
    return 0;
}
static long q_disk_read(const char *name, char *buf, long cap) {
    printf("[gui] 读磁盘文件 %s\n", name);
    (void)buf; (void)cap;
    return -1;   /* 桩: 模拟不存在 */
}
static long q_disk_count(void) {
    printf("[gui] 磁盘文件数\n");
    return 0;
}
static long q_disk_item(long idx, char *buf, long cap) {
    printf("[gui] 磁盘文件名 %ld\n", idx);
    (void)buf; (void)cap;
    return -1;
}
static long q_disk_del(const char *name) {   /* 9a 续: host 桩 */
    printf("[gui] 删除磁盘文件: %s\n", name);
    return 0;
}
static long q_last_key(void) {
    printf("[gui] 取最后按键\n");
    return 0;
}
static long q_gui_input(long win, long xywh) {
    printf("[gui] 输入框 win%ld @(%ld,%ld,%ld,%ld)\n", win,
           xywh & 0xFFF, (xywh >> 12) & 0xFFF,
           (xywh >> 24) & 0xFFF, (xywh >> 36) & 0xFFF);
    return (win - 1) * 16 + (host_ctrl_seq++) + 1;
}
static long q_gui_textarea(long win, long xywh) {   /* 12-14 host 桩 */
    printf("[gui] 大输入区 win%ld @(%ld,%ld,%ld,%ld)\n", win,
           xywh & 0xFFF, (xywh >> 12) & 0xFFF,
           (xywh >> 24) & 0xFFF, (xywh >> 36) & 0xFFF);
    return (win - 1) * 16 + (host_ctrl_seq++) + 1;
}
static long q_gui_image(long win, long xywhlen, const void *px) {
    (void)px;
    printf("[gui] 图片 win%ld @(%ld,%ld,%ld×%ld)\n", win,
           xywhlen & 0xFFF, (xywhlen >> 12) & 0xFFF,
           (xywhlen >> 24) & 0xFFF, (xywhlen >> 36) & 0xFFF);
    return (win - 1) * 16 + (host_ctrl_seq++) + 1;
}
static long q_get_ctrl_text(long cid, char *buf, long cap) {
    (void)cap;
    printf("[gui] 取控件文本 %ld\n", cid);
    if (buf && cap > 0) buf[0] = 0;
    return 0;
}
static long q_set_fontsize(int px) { printf("[gui] 设字号 %d\n", px); return 0; }
static long q_get_fontsize(void) { printf("[gui] 取字号\n"); return 20; }
static long q_win_layer(long win, long layer) { printf("[gui] 设窗口层级 win%ld layer%ld\n", win, layer); return 0; }
/* 阶段 8.9: 任务管理器桩 (自测验语法/调用链) */
static long q_ps_count(void) { printf("[gui] 进程数\n"); return 2; }
static long q_ps_item(long idx, char *buf, long cap) {
    (void)cap;
    printf("[gui] 取进程项 %ld\n", idx);
    if (idx == 0) { if (buf) { buf[0] = 'q'; buf[1] = 0; } return 1; }
    if (idx == 1) { if (buf) { buf[0] = 'a'; buf[1] = 0; } return 2; }
    if (buf) buf[0] = 0;
    return -1;
}
static long q_kill(long pid) { printf("[gui] 杀进程 %ld\n", pid); return 0; }
static long q_self_pid(void) { printf("[gui] 取自身进程号\n"); return 1; }
/* 8.15: 滚动条桩 (自测验语法/调用链) */
static long q_gui_vscroll(long win, long yh) {
    printf("[gui] 滚动条@win%ld (y=%ld, h=%ld)\n", win, yh & 0xFFF, (yh >> 12) & 0xFFF);
    return (win - 1) * 16 + (host_ctrl_seq++) + 1;
}
static long q_vscroll_get(long cid) {
    printf("[gui] 取滚动值: 控件 %ld (宿主桩, 恒 0)\n", cid);
    return 0;
}
static long q_vscroll_set(long cid, long vmax) {
    printf("[gui] 设滚动最大: 控件 %ld -> %ld\n", cid, vmax);
    return 0;
}
static long q_vscroll_pos(long cid, long pos) {
    printf("[gui] 设滚动位置: 控件 %ld -> %ld\n", cid, pos);
    return 0;
}
static long q_gui_resizable(long win, long on) {
    printf("[gui] 窗口拉伸: win%ld %s\n", win, on ? "开" : "关");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("[qithon] 用法: qtest_host <file.jky> [--compile out.qbc]\n");
        return 1;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { printf("[qithon] 无法打开 %s\n", argv[1]); return 1; }
    int n = (int)fread(g_src, 1, SRC_MAX - 1, f);
    fclose(f);
    g_src[n] = 0;
    g_src_len = n;
    if (n <= 0) { printf("[qithon] 文件为空或读取失败\n"); return 1; }

    /* 编译模式: lex+parse → 序列化 .qbc (不执行) */
    if (argc >= 4 && strcmp(argv[2], "--compile") == 0) {
        u32 prog = q_compile();
        qbc_fixup_ptrs_to_offsets();
        FILE *out = fopen(argv[3], "wb");
        if (!out) { printf("[qithon] 无法写入 %s\n", argv[3]); return 1; }
        u32 hdr[6] = { QBC_MAGIC, (u32)g_src_len, (u32)g_strs_top,
                       (u32)g_node_top, (u32)g_func_n, prog };
        fwrite(hdr, 4, 6, out);
        fwrite(g_src, 1, (size_t)g_src_len, out);
        fwrite(g_strs, 1, (size_t)g_strs_top, out);
        fwrite(g_nodes, sizeof(qnode), (size_t)g_node_top, out);
        fwrite(g_funcs, sizeof(qfunc), (size_t)g_func_n, out);
        fclose(out);
        printf("[qithon] 编译完成: %s -> %s (节点 %d, 函数 %d, 源码 %dB, 字符串 %dB, 总 %dB)\n",
               argv[1], argv[3], g_node_top - 1, g_func_n, g_src_len, g_strs_top,
               (int)(24 + g_src_len + g_strs_top + g_node_top * (int)sizeof(qnode)
                      + g_func_n * (int)sizeof(qfunc)));
        return 0;
    }

    return q_run();
}

#endif
