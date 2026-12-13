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
 * GRND Kernel - 窗口管理器 (WM)  [阶段 4]
 *
 * 雏形窗口管理器: 窗口(标题栏+客户区) + 标签/按钮控件 + 鼠标事件分发。
 * - 渲染: fb 绘制原语 (矩形/文字/保存恢复)
 * - 事件: 鼠标坐标/按键来自 ps2 全局量, WM 每帧检测点击/拖动
 * - 拖动: 按住标题栏拖动整窗口 (保存/恢复背景)
 * - 按钮: 左键按下高亮, 松开在按钮内则触发回调
 * ============================================================ */
#include "wm.h"
#include "../fb/fb.h"
#include "../fb/font.h"   /* 阶段 7: 矢量字体渲染 */
#include "../fb/wallpaper.h"  /* 10-16: 开机锁屏 JPEG 壁纸 + 时钟 */
#include "../drivers/ps2.h"
#include "../drivers/virtio_gpu.h"  /* 8.21: 硬件光标 (激活时跳过软件光标) */
#include "../proc/proc.h"  /* 阶段 8: proc_tick_total (状态栏时钟) */
#include "../fs/ramfs.h"   /* 9a (8.23): 大开始菜单枚举 /apps/*.jkl */
#include "../drivers/rtc.h"  /* 10-17: 任务栏时钟走 RTC (原开机秒数, 从零计) */
#include "../lib/print.h"
#include "../lib/string.h"

static wm_window_t g_windows[WM_MAX_WINDOWS];
static int g_win_count = 0;
static wm_window_t *g_active = 0;   /* 活动窗口 (鼠标交互目标) */

/* ---- 阶段 8.8: .jui 图片控件像素池 (循环分配, ≤128×128×4=64KB/槽) ---- */
#define WM_IMG_SLOTS 16
#define WM_IMG_BYTES (64 * 1024)
static u32 g_imgpool[WM_IMG_SLOTS][WM_IMG_BYTES / 4];
static int g_img_next = 0;
static int g_focus_input = -1;   /* 焦点输入框 (全局 1 基控件号, -1=无) */
static int g_default_px = WM_DEFAULT_PX;  /* 阶段 8.8: 全局默认字号 (设置应用改) */

/* 阶段 8.8: 控件字号用 g_default_px; 旧代码 `px ? px : WM_DEFAULT_PX` 改为
 * `px ? px : DEF_PX`, 使设置应用改字号后新控件自动用新值 */
#define DEF_PX (g_default_px ? g_default_px : WM_DEFAULT_PX)

void wm_set_default_px(int px) {
    if (px >= 12 && px <= 48) { g_default_px = px; wm_mark_dirty(); }
}
int wm_get_default_px(void) { return g_default_px; }

void wm_set_layer(int win_idx, int layer) {
    if (win_idx < 0 || win_idx >= g_win_count) return;
    g_windows[win_idx].layer = layer;
    wm_mark_dirty();
}

/* 阶段 8.2: z 序表 —— g_z[0]=最顶, g_z[g_zn-1]=最底, 存窗口槽索引。
 * 渲染从底到顶画, 命中从顶到底找; 点击命中的窗口提升到顶。
 * 与槽索引解耦: 控件全局编号仍用槽号, 提升不改编号。 */
static int g_z[WM_MAX_WINDOWS];
static int g_zn = 0;
static void z_push(int idx) {
    /* 阶段 8.8: layer 1(壁纸) 和 layer 2(图标) 不参与 z 竞争 */
    if (g_windows[idx].layer != 0) return;
    int w = 0;
    for (int i = 0; i < g_zn; i++) if (g_z[i] != idx) g_z[w++] = g_z[i];
    for (int i = w; i > 0; i--) g_z[i] = g_z[i - 1];
    g_z[0] = idx;
    g_zn = w + 1;
}
static void z_drop(int idx) {
    int w = 0;
    for (int i = 0; i < g_zn; i++) if (g_z[i] != idx) g_z[w++] = g_z[i];
    g_zn = w;
}

/* ---- 阶段 6: syscall 支撑 ---- */
static int g_dirty = 1;             /* 需要重绘 (含鼠标) */
static int g_kb_dirty_win = -1;    /* 10-31j: 键盘输入只重绘该窗口 (省全屏 wm_render) */
static int g_click_ctrl = 0;        /* 点击锁存: 控件 1 基编号, 0=无 */

/* ---- 阶段 8.1: 右键 / 空白点击事件锁存 (wm_sys_poll 报 -2/-3) ---- */
static int g_ev_kind = 0;           /* 待报事件: 2=右键 3=空白点击; 信息不清, 下次覆盖 */
static int g_ev_win = 0;           /* 命中窗口 0 基 (-1=无) */
static int g_ev_x = 0, g_ev_y = 0; /* 按下时坐标 */
static int g_press_empty = 0;       /* 左键按下落在无按钮处 (松开报 -3) */

/* 9a (8.23): 图标拖动 —— 图标控件按下后移动超阈值转为拖动 (实时改控件 x/y);
 * 未超阈值仍走原单击/双击链 (Windows 手感)。位置态: 内存 (进程退出/重建图标还原) */
static wm_ctrl_t *g_icon_drag = 0;        /* 拖动中的图标控件 */
static wm_window_t *g_icon_drag_win = 0;  /* 其窗口 (坐标换算) */
static int g_icon_drag_sx = 0, g_icon_drag_sy = 0;   /* 按下起点 (屏) */
static int g_icon_drag_cx = 0, g_icon_drag_cy = 0;   /* 按下时控件原位 */

/* 阶段 8.2: 选中控件 (单击选中高亮, 1 基全局编号, 0=无) */
static int g_sel_ctrl = 0;

/* 颜色方案 (0xRRGGBB) */
#define C_TITLEBAR    0x1A5276
#define C_TITLEBAR_ON 0x2874A6    /* 活动/选中标题栏 */
#define C_WIN_BG      0xF0F0F0
#define C_WIN_BORDER  0x666666
#define C_TEXT        0x333333
#define C_TEXT_INV    0xFFFFFF
#define C_BTN_BG      0xE0E0E0
#define C_BTN_HOVER   0xB0D4F0
#define C_BTN_CLICK   0x7090C0

#define WM_TASKBAR_H 40   /* 阶段 8.5: 底部任务栏高度 (8.11 起多处引用, 提前定义) */

void wm_init(void) {
    kmemset(g_windows, 0, sizeof(g_windows));
    g_win_count = 0;
    g_active = 0;
    g_zn = 0;
    g_sel_ctrl = 0;
}

wm_window_t *wm_create_window(const char *title, int w, int h) {
    int idx = wm_alloc_slot();
    if (idx < 0) return 0;
    if (idx >= g_win_count) g_win_count = idx + 1;
    wm_window_t *win = &g_windows[idx];
    kmemset(win, 0, sizeof(*win));
    win->title = title;
    win->w = w;
    win->h = h;
    /* 无框窗口: 空标题 (SYS_win_create 传 "") -> 桌面背景等 */
    win->plain = (title && title[0] == 0);
    win->bg_color = C_WIN_BG;
    /* 居中; 全屏尺寸不再被 10px 边距钳位 (桌面背景需铺满) */
    win->x = (fb_width() - w) / 2;
    win->y = (fb_height() - h) / 2;
    if (w < fb_width())  { if (win->x < 10) win->x = 10; }
    else win->x = 0;
    if (h < fb_height()) { if (win->y < 10) win->y = 10; }
    else win->y = 0;
    win->visible = 1;
    win->resizable = 1;   /* 8.17: 默认可拉伸 (设置应用等设 0 禁用) */
    z_push(idx);   /* 阶段 8.2: 新窗口默认置顶 (菜单弹出在最上) */
    return win;
}

/* 预定下一个窗口槽 (阶段 8): 优先复用属主已退出的废弃槽 */
int wm_alloc_slot(void) {
    for (int i = 0; i < g_win_count; i++)
        if (g_windows[i].dead) return i;
    if (g_win_count < WM_MAX_WINDOWS) return g_win_count;
    return -1;
}

wm_ctrl_t *wm_add_label(wm_window_t *win, int x, int y, const char *text, int px) {
    if (win->ctrl_count >= WM_MAX_CTRLS) return 0;
    wm_ctrl_t *c = &win->ctrls[win->ctrl_count++];
    kmemset(c, 0, sizeof(*c));
    c->type = WM_CTRL_LABEL;
    c->x = x; c->y = y;
    c->px = px ? px : DEF_PX;
    /* 宽度不在此算 (font_text_width_sz 要读字体数据, 用户 CR3 下未映射);
      * label 宽度仅渲染时用, 不参与命中测试, 留 0 即可。高度用行高(纯算术, 安全)。n     */
    c->w = 0;
    c->h = font_line_height(c->px);
    c->text = text;
    return c;
}

wm_ctrl_t *wm_add_button(wm_window_t *win, int x, int y, int w, int h,
                          const char *text, void (*on_click)(wm_ctrl_t *), int px) {
    if (win->ctrl_count >= WM_MAX_CTRLS) return 0;
    wm_ctrl_t *c = &win->ctrls[win->ctrl_count++];
    kmemset(c, 0, sizeof(*c));
    c->type = WM_CTRL_BUTTON;
    c->x = x; c->y = y; c->w = w; c->h = h;
    c->px = px ? px : DEF_PX;
    c->text = text;
    c->on_click = on_click;
    return c;
}

/* 阶段 8.2: 菜单项 (无边框/左对齐/按下高亮, 右键菜单用) */
wm_ctrl_t *wm_add_menuitem(wm_window_t *win, int x, int y, int w,
                           const char *text, int px) {
    if (win->ctrl_count >= WM_MAX_CTRLS) return 0;
    wm_ctrl_t *c = &win->ctrls[win->ctrl_count++];
    kmemset(c, 0, sizeof(*c));
    c->type = WM_CTRL_MENU;
    c->x = x; c->y = y; c->w = w; c->h = 30;
    c->px = px ? px : DEF_PX;
    c->text = text;
    return c;
}

/* 阶段 8.2: 桌面图标 (色块缩略图 44×44 + 下方文字, 命中含文字区) */
wm_ctrl_t *wm_add_icon(wm_window_t *win, int x, int y, u32 color,
                       const char *text, int px) {
    if (win->ctrl_count >= WM_MAX_CTRLS) return 0;
    wm_ctrl_t *c = &win->ctrls[win->ctrl_count++];
    kmemset(c, 0, sizeof(*c));
    c->type = WM_CTRL_ICON;
    c->x = x; c->y = y; c->w = 48; c->h = 50 + font_line_height(px ? px : DEF_PX);
    c->px = px ? px : DEF_PX;
    c->color = color;
    c->text = text;
    return c;
}

/* ---- 阶段 8.8: .jui 控件 ---- */
wm_ctrl_t *wm_add_input(wm_window_t *win, int x, int y, int w, int h,
                        const char *text, int px) {
    if (win->ctrl_count >= WM_MAX_CTRLS) return 0;
    wm_ctrl_t *c = &win->ctrls[win->ctrl_count++];
    kmemset(c, 0, sizeof(*c));
    c->type = WM_CTRL_INPUT;
    c->x = x; c->y = y; c->w = w; c->h = h;
    c->px = px ? px : DEF_PX;
    c->text = text;
    return c;
}

wm_ctrl_t *wm_add_image(wm_window_t *win, int x, int y, int w, int h,
                        const u32 *rgba, int iw, int ih, int px) {
    if (win->ctrl_count >= WM_MAX_CTRLS) return 0;
    if (iw * ih * 4 > WM_IMG_BYTES) return 0;
    wm_ctrl_t *c = &win->ctrls[win->ctrl_count++];
    kmemset(c, 0, sizeof(*c));
    c->type = WM_CTRL_IMAGE;
    c->x = x; c->y = y; c->w = w; c->h = h;
    c->px = px ? px : DEF_PX;
    c->img_slot = g_img_next;
    c->img_w = iw; c->img_h = ih;
    g_img_next = (g_img_next + 1) % WM_IMG_SLOTS;
    if (rgba) kmemcpy(g_imgpool[c->img_slot], rgba, (u64)iw * ih * 4);
    return c;
}

/* ---- 12-14: 多行文本区 (记事本输入模块) ----
 * WM_CTRL_TEXTAREA: 左上对齐 + 自动换行 (到 w 边界折行) + 视口滚动
 * (内容超 h 时 vscroll 联动; 不超则无滚动)。文本池 4KB/控件 × 8 槽。 */
#define TAREA_SLOTS  8
#define TAREA_BYTES  4096
static char g_tarea[TAREA_SLOTS][TAREA_BYTES];
static int  g_tarea_next;

wm_ctrl_t *wm_add_textarea(wm_window_t *win, int x, int y, int w, int h,
                           int px) {
    if (win->ctrl_count >= WM_MAX_CTRLS) return 0;
    wm_ctrl_t *c = &win->ctrls[win->ctrl_count++];
    kmemset(c, 0, sizeof(*c));
    c->type = WM_CTRL_TEXTAREA;
    c->x = x; c->y = y; c->w = w; c->h = h;
    c->px = px ? px : DEF_PX;
    int slot = -1;
    /* 复用 text 指针==NULL 的死槽 (控件回收时 text 清 0) */
    for (int i = 0; i < TAREA_SLOTS; i++) {
        int used = 0;
        for (int wi = 0; wi < g_win_count && !used; wi++)
            for (int ci = 0; ci < g_windows[wi].ctrl_count; ci++)
                if (g_windows[wi].ctrls[ci].type == WM_CTRL_TEXTAREA &&
                    g_windows[wi].ctrls[ci].text == g_tarea[i])
                    { used = 1; break; }
        if (!used) { slot = i; break; }
    }
    if (slot < 0) slot = g_tarea_next++ % TAREA_SLOTS;  /* 全占则轮转覆盖 */
    c->text = g_tarea[slot];
    c->text[0] = 0;
    c->scroll = 0;
    return c;
}

/* TEXTAREA 追加一个字节 (键盘喂入): \n=换行 \b:BS=退格(含删\n) */
void wm_textarea_putc(wm_ctrl_t *c, char ch) {
    if (!c || c->type != WM_CTRL_TEXTAREA || !c->text) return;
    int len = (int)kstrlen(c->text);
    if (ch == '\b') {                            /* 退格 */
        if (len > 0) c->text[len - 1] = 0;
        return;
    }
    if (len >= TAREA_BYTES - 1) return;          /* 满 */
    c->text[len] = ch; c->text[len + 1] = 0;
}

/* 自动视口: 光标 (逻辑末行) 可见即可 —— 返回需滚到的首行 */
static int tarea_tail_scroll(wm_ctrl_t *c) {
    /* 逻辑行数: 按 w-8 宽度估算字符折行 (CJK 宽度 2, ASCII 1;
     * font_text_width 精确但每行调用代价大, 估算法足够滚动条联动) */
    int width_px = c->w - 8;
    if (width_px < 16) width_px = 16;
    int line_px = 3;                              /* 平均字符宽 ~字号一半 */
    if (c->px > 8) line_px = c->px / 2;           /* ASCII 均宽近似 */
    int per_line = width_px / (line_px > 0 ? line_px : 8);
    if (per_line < 1) per_line = 1;
    int lines = 1, col = 0;
    for (int i = 0; c->text[i]; i++) {
        if (c->text[i] == '\n') { lines++; col = 0; continue; }
        if ((signed char)c->text[i] < 0) continue; /* UTF-8 后续字节 */
        col++;
        if (col >= per_line) { lines++; col = 0; } /* 折行 */
    }
    int vis = (c->h - 8) / font_line_height(c->px);
    if (vis < 1) vis = 1;
    c->vmax = lines > vis ? lines - vis : 0;
    if (c->scroll > c->vmax) c->scroll = c->vmax;
    return c->scroll;
}

/* 渲染 TEXTAREA (draw_window 调用): 视口裁剪 + 逐行画 */
static void draw_textarea(int cx, int cy, wm_ctrl_t *c, int focused) {
    /* 背景 + 边框 (焦点蓝/非焦点灰) */
    u32 border = focused ? 0x3060D0 : 0x909090;
    fb_draw_rect(cx, cy, c->w, c->h, 0xFFFFFF);
    fb_draw_rect(cx, cy, c->w, 1, border);
    fb_draw_rect(cx, cy + c->h - 1, c->w, 1, border);
    fb_draw_rect(cx, cy, 1, c->h, border);
    fb_draw_rect(cx + c->w - 1, cy, 1, c->h, border);
    tarea_tail_scroll(c);                          /* 视口跟随光标 */
    int vis = (c->h - 8) / font_line_height(c->px);
    if (vis < 1) vis = 1;
    /* 逐逻辑行渲染 (含自动折行); 只画 scroll..scroll+vis 行 */
    int line = 0;
    char *p = c->text;
    while (*p && line < c->scroll + vis) {
        /* 收集一行 (到 \n 或折行估算满) */
        char buf[TAREA_BYTES];
        int n = 0, col = 0;
        while (*p && *p != '\n') {
            if ((signed char)*p < 0) { buf[n++] = *p++; continue; } /* UTF-8 */
            buf[n++] = *p++;
            if (++col >= 128) break;              /* 防爆 */
        }
        if (*p == '\n') p++;
        buf[n] = 0;
        if (line >= c->scroll) {
            int ry = cy + 4 + (line - c->scroll) * font_line_height(c->px);
            if (ry + font_line_height(c->px) <= cy + c->h - 2)
                font_draw_text_sz(cx + 4, ry, buf, 0x111111, 0xFFFFFF, c->px);
        }
        line++;
    }
    /* 内容超高 -> 右缘画滚动条指示 (宽 12) */
    if (c->vmax > 0) {
        int tr_x = cx + c->w - 12;
        fb_draw_rect(tr_x, cy + 1, 11, c->h - 2, 0xD8DCE4);
        int vis2 = (c->h - 8) / font_line_height(c->px);
        int total = c->vmax + vis2;
        int th = (c->h - 8) * vis2 / (total > 0 ? total : 1);
        if (th < 12) th = 12;
        int ty = cy + 4 + (c->h - 8 - th) * c->scroll / c->vmax;
        fb_draw_rect(tr_x + 1, ty, 9, th, 0x6070A0);
    }
}

/* ---- 8.15: 垂直滚动条 ---- */
wm_ctrl_t *wm_add_vscroll(wm_window_t *win, int y, int h, int vmax) {
    if (win->ctrl_count >= WM_MAX_CTRLS) return 0;
    wm_ctrl_t *c = &win->ctrls[win->ctrl_count++];
    kmemset(c, 0, sizeof(*c));
    c->type = WM_CTRL_VSCROLL;
    c->x = win->w - 24;   /* 自动贴窗口右缘 (窗口宽 700 -> x=676) */
    c->y = y;
    c->w = 16;
    c->h = h < 32 ? 32 : h;
    c->vmax = vmax < 0 ? 0 : vmax;
    c->value = 0;
    return c;
}

int wm_vscroll_get(int ctrl_id) {
    if (ctrl_id < 1) return -1;
    int wi = (ctrl_id - 1) / WM_MAX_CTRLS;
    int ci = (ctrl_id - 1) % WM_MAX_CTRLS;
    if (wi >= WM_MAX_WINDOWS) return -1;
    wm_window_t *win = &g_windows[wi];
    if (win->ctrl_count <= ci) return -1;
    wm_ctrl_t *c = &win->ctrls[ci];
    if (c->type != WM_CTRL_VSCROLL) return -1;
    return c->value;
}

void wm_vscroll_set(int ctrl_id, int vmax) {
    if (ctrl_id < 1) return;
    int wi = (ctrl_id - 1) / WM_MAX_CTRLS;
    int ci = (ctrl_id - 1) % WM_MAX_CTRLS;
    if (wi >= WM_MAX_WINDOWS) return;
    wm_window_t *win = &g_windows[wi];
    if (win->ctrl_count <= ci) return;
    wm_ctrl_t *c = &win->ctrls[ci];
    if (c->type != WM_CTRL_VSCROLL) return;
    c->vmax = vmax < 0 ? 0 : vmax;
    if (c->value > c->vmax) c->value = c->vmax;
    wm_mark_dirty();
}

void wm_vscroll_pos(int ctrl_id, int value) {
    if (ctrl_id < 1) return;
    int wi = (ctrl_id - 1) / WM_MAX_CTRLS;
    int ci = (ctrl_id - 1) % WM_MAX_CTRLS;
    if (wi >= WM_MAX_WINDOWS) return;
    wm_window_t *win = &g_windows[wi];
    if (win->ctrl_count <= ci) return;
    wm_ctrl_t *c = &win->ctrls[ci];
    if (c->type != WM_CTRL_VSCROLL) return;
    if (value < 0) value = 0;
    if (value > c->vmax) value = c->vmax;
    c->value = value;
    wm_mark_dirty();
}

/* 8.17: 设窗口可拉伸 (1=开; 0=禁 —— 无最大化键/右键菜单项/右下角缩放/边缘双向箭头) */
void wm_set_resizable(int win_idx, int on) {
    if (win_idx < 0 || win_idx >= g_win_count) return;
    wm_window_t *w = &g_windows[win_idx];
    w->resizable = on ? 1 : 0;
    /* 8.17: 禁拉时已最大化的窗口还原 (不可拉伸的窗口不应处于最大化状态) */
    if (!on && w->maximized) wm_restore(w);
    wm_mark_dirty();
}

void wm_set_focus_input(int ctrl_id) {
    g_focus_input = ctrl_id;
    wm_mark_dirty();
}
int wm_get_focus_input(void) { return g_focus_input; }

const char *wm_ctrl_text(int ctrl_id) {
    int wi = (ctrl_id - 1) / WM_MAX_CTRLS;
    int ci = (ctrl_id - 1) % WM_MAX_CTRLS;
    if (ctrl_id < 1 || wi >= WM_MAX_WINDOWS || ci >= WM_MAX_CTRLS) return 0;
    wm_window_t *win = &g_windows[wi];
    if (win->ctrl_count <= ci || win->dead) return 0;
    return win->ctrls[ci].text;
}

/* 焦点输入框吃键盘: wm_sys_poll 每帧调用。
 * 字符追加/退格删尾 (只吃属主 pid 的); 不吃的 push_back 还给用户态 取按键。
 * 返回 1=文本有更新需重绘。
 * 12-12c 死键根因修复: 原"遇不吃键 push_back+break"会把队列永久堵死 ——
 * Shift抬起等非打印事件塞回队头后, 下轮 poll 又在同一键前停下,
 * 用户态 取按键 永远收不到队列后部 (心跳实锤: 打字半天"键 1"纹丝不动)。
 * 改法: 一次弹空队列逐个分类 —— 可打印/退格给输入框, 其余堆到用户
 * 态队列 (顺序保持), 双方都畅通。 */
/* 12-13g: 系统调用侧直喂 —— SYS_key_poll 弹到 CHAR/退格且焦点输入框
 * 有效时直接把字符追加进文本, 返回 1 (事件已消费)。
 * 对账实锤: 事件到达瞬间总落在 NWSHOW 的 q_key_poll
 * 轰炸窗口 (317万次调用拿走全部 CHAR), wm_sys_poll 侧
 * 永远扑空 —— 判定与消费分离就有竞速窗口, 合一即无。 */
int wm_feed_key_input(long pid, const void *evp) {
    const ps2_event_t *ev = (const ps2_event_t *)evp;
    if (g_focus_input < 1) return 0;
    int wi = (g_focus_input - 1) / WM_MAX_CTRLS;
    int ci = (g_focus_input - 1) % WM_MAX_CTRLS;
    if (wi >= WM_MAX_WINDOWS || ci >= WM_MAX_CTRLS) return 0;
    wm_window_t *win = &g_windows[wi];
    if (win->dead || !win->visible || win->ctrl_count <= ci) return 0;
    if (win->owner_pid != pid) return 0;
    wm_ctrl_t *c = &win->ctrls[ci];
    /* 12-14: TEXTAREA (多行) —— 回车=\n, 退格=b'\b'; INPUT 走原单行路径 */
    if (c->type == WM_CTRL_TEXTAREA) {
        int eaten = 0;
        if (ev->type == PS2_EV_CHAR && ev->ch >= 32 && ev->ch < 127) {
            wm_textarea_putc(c, ev->ch);
            eaten = 1;
        } else if (ev->type == PS2_EV_KEY && ev->key == PS2_KEY_BACKSPACE) {
            wm_textarea_putc(c, '\b');
            eaten = 1;
        } else if (ev->type == PS2_EV_KEY && ev->key == PS2_KEY_ENTER) {
            wm_textarea_putc(c, '\n');
            eaten = 1;
        }
        if (eaten) g_kb_dirty_win = wi;
        return eaten;
    }
    if (c->type != WM_CTRL_INPUT) return 0;
    int eaten = 0;
    if (ev->type == PS2_EV_CHAR && ev->ch >= 32 && ev->ch < 127) {
        int len = (int)kstrlen(c->text);
        if (len < 120) {
            char *t = (char *)c->text;
            t[len] = ev->ch; t[len + 1] = 0;
            eaten = 1;
        }
    } else if (ev->type == PS2_EV_KEY && ev->key == PS2_KEY_BACKSPACE) {
        int len = (int)kstrlen(c->text);
        if (len > 0) {
            char *t = (char *)c->text;
            t[len - 1] = 0;
            eaten = 1;
        }
    }
    if (eaten) g_kb_dirty_win = wi;
    return eaten;
}

int wm_poll_key_input(long pid) {
    static ps2_event_t g_kb_hold[32];   /* 非输入框键: 暂存后原序回填, 保序 */
    int held = 0;
    int updated = 0;
    int have_focus = 0;
    wm_ctrl_t *c = 0;
    wm_window_t *fwin = 0;
    int kd_stage = 0;                   /* 12-13 观测: 焦点判定断在哪级 */
    if (g_focus_input >= 1) {
        int wi = (g_focus_input - 1) / WM_MAX_CTRLS;
        int ci = (g_focus_input - 1) % WM_MAX_CTRLS;
        if (wi < WM_MAX_WINDOWS && ci < WM_MAX_CTRLS) {
            wm_window_t *win = &g_windows[wi];
            kd_stage = 1;               /* 索引合法 */
            if (!win->dead && win->visible && win->ctrl_count > ci &&
                win->owner_pid == pid &&
                (win->ctrls[ci].type == WM_CTRL_INPUT ||
                 win->ctrls[ci].type == WM_CTRL_TEXTAREA)) {
                c = &win->ctrls[ci];
                fwin = win;
                have_focus = 1;
            } else {
                if (win->dead) kd_stage = 10;
                else if (!win->visible) kd_stage = 20;
                else if (!(win->ctrl_count > ci)) kd_stage = 30;
                else if (win->owner_pid != pid) kd_stage = 40;
                else if (win->ctrls[ci].type != WM_CTRL_INPUT &&
                         win->ctrls[ci].type != WM_CTRL_TEXTAREA) kd_stage = 50;
            }
        }
    }
    (void)kd_stage;
    ps2_event_t ev;
    /* 12-13 键盘断流观测 v3 (每 5000 轮一条; 破案后撤):
     * stage: 0=focus_id<1(无焦点) 1=通过 10=win dead 20=不可见
     * 30=ctrl_count不足 40=owner不匹配 50=控件非INPUT
     * dt/dv/cc/ow/ty = 目标窗口与控件五元组原始值 (失败时也能看) */
    static long kd_calls = 0, kd_pop = 0, kd_eat = 0, kd_hold = 0;
    static int kd_dtw = -9, kd_dvw = -9, kd_ccw = -9, kd_oww = -9, kd_tyw = -9;
    kd_calls++;
    if (g_focus_input >= 1) {
        int wi = (g_focus_input - 1) / WM_MAX_CTRLS;
        int ci = (g_focus_input - 1) % WM_MAX_CTRLS;
        if (wi < WM_MAX_WINDOWS) {
            kd_dtw = g_windows[wi].dead;
            kd_dvw = g_windows[wi].visible;
            kd_ccw = g_windows[wi].ctrl_count;
            kd_oww = g_windows[wi].owner_pid;
            kd_tyw = ci < g_windows[wi].ctrl_count ?
                     (int)g_windows[wi].ctrls[ci].type : -9;
        }
    }
    if (kd_calls % 5000 == 1)
        printk("[kd] c=%d p=%d e=%d h=%d f=%d hv=%d pid=%d st=%d win[dt=%d dv=%d cc=%d ow=%d ty=%d]\n",
               (int)kd_calls, (int)kd_pop, (int)kd_eat, (int)kd_hold,
               g_focus_input, have_focus, (int)pid, kd_stage,
               kd_dtw, kd_dvw, kd_ccw, kd_oww, kd_tyw);
    while (ps2_pop_event(&ev)) {
        kd_pop++;
        if (have_focus) {
            int eaten = 0;
            if (ev.type == PS2_EV_CHAR && ev.ch >= 32 && ev.ch < 127) {
                int len = (int)kstrlen(c->text);
                if (len < 120) {
                    char *t = (char *)c->text;
                    t[len] = ev.ch; t[len + 1] = 0;
                    eaten = 1; updated = 1; kd_eat++;
                }
            } else if (ev.type == PS2_EV_KEY && ev.key == PS2_KEY_BACKSPACE) {
                int len = (int)kstrlen(c->text);
                if (len > 0) {
                    char *t = (char *)c->text;
                    t[len - 1] = 0;
                    eaten = 1; updated = 1;
                }
            }
            if (eaten) continue;
        }
        /* 不吃的 (无焦点 / 非打印键): 暂存, 弹空后原序回填给用户态 */
        if (held < 32) { g_kb_hold[held++] = ev; kd_hold++; }
    }
    /* 先进后出地 push_back = 逆序插入队头, 批量结果恢复原序 */
    for (int i = held - 1; i >= 0; i--) ps2_push_back(&g_kb_hold[i]);
    if (updated) g_kb_dirty_win =
        (int)(fwin - g_windows);   /* 10-31j: 只标该窗口脏, 不全屏 */
    return updated;
}

/* 可点击控件 (命中/锁存均适用) */
static int is_clickable(wm_ctrl_t *c) {
    return c->type == WM_CTRL_BUTTON || c->type == WM_CTRL_MENU ||
           c->type == WM_CTRL_ICON || c->type == WM_CTRL_VSCROLL;
}

/* 客户区起始 Y (标题栏下方; 无框窗口=窗口顶部) */
static int client_y(wm_window_t *win) {
    return win->plain ? win->y : win->y + WM_TITLE_H;
}

/* 阶段 6: 调整窗口尺寸 (重新居中 + 标记重绘) */
void wm_resize(wm_window_t *win, int w, int h) {
    if (!win || w < 50 || h < 50) return;
    /* 8.16: 幂等 —— 同尺寸直接返回。.jui 的 win 行每次 连接界面/重新加载
     * 都会重设尺寸, 不幂等则用户拖动窗口后一刷新列表就跳回居中 */
    if (win->w == w && win->h == h) return;
    win->w = w;
    win->h = h;
    win->x = (fb_width() - w) / 2;
    win->y = (fb_height() - h) / 2;
    if (w < fb_width())  { if (win->x < 10) win->x = 10; }
    else win->x = 0;
    if (h < fb_height()) { if (win->y < 10) win->y = 10; }
    else win->y = 0;
    wm_mark_dirty();
}

/* 点在窗口范围内? (10-31: 最小化窗口不可命中 —— 壁纸态下隐形窗口
 * 仍能被点击/拖动/触发三键, 用户实报"锁屏窗口能拖不能点"的诡异根源) */
static int hit_win(wm_window_t *win, int mx, int my) {
    return !win->minimized &&
           mx >= win->x && mx < win->x + win->w &&
           my >= win->y && my < win->y + win->h;
}
/* 点在标题栏? */
static int hit_titlebar(wm_window_t *win, int mx, int my) {
    return mx >= win->x && mx < win->x + win->w &&
           my >= win->y && my < win->y + WM_TITLE_H;
}

/* 阶段 8.5: 标题栏右上角三键区 (— □ ✕), 从右往左各 28px 宽 */
#define WM_BTN_W 28
#define WM_BTN_H (WM_TITLE_H - 8)
static int btn_close_x(wm_window_t *w) { return w->x + w->w - WM_BTN_W - 4; }
static int btn_max_x(wm_window_t *w)   { return w->x + w->w - WM_BTN_W * 2 - 4; }
/* 8.17: 不可拉伸窗口无最大化键 —— 最小化键贴右 (关闭键左侧) */
static int btn_min_x(wm_window_t *w) {
    return w->x + w->w - WM_BTN_W * (w->resizable ? 3 : 2) - 4;
}
static int btn_y(wm_window_t *w)       { return w->y + 4; }
static int hit_btn_close(wm_window_t *w, int mx, int my) {
    return mx >= btn_close_x(w) && mx < btn_close_x(w) + WM_BTN_W &&
           my >= btn_y(w) && my < btn_y(w) + WM_BTN_H;
}
static int hit_btn_max(wm_window_t *w, int mx, int my) {
    return mx >= btn_max_x(w) && mx < btn_max_x(w) + WM_BTN_W &&
           my >= btn_y(w) && my < btn_y(w) + WM_BTN_H;
}
static int hit_btn_min(wm_window_t *w, int mx, int my) {
    return mx >= btn_min_x(w) && mx < btn_min_x(w) + WM_BTN_W &&
           my >= btn_y(w) && my < btn_y(w) + WM_BTN_H;
}
/* 点在控件? (控件坐标是客户区相对) */
static int hit_ctrl(wm_ctrl_t *c, int mx, int my) {
    return mx >= c->x && mx < c->x + c->w &&
           my >= c->y && my < c->y + c->h;
}

/* ---- 阶段 8.11: 内核系统菜单 (全局窗口右键) ----
 * 用户要求: 桌面/任务栏/窗口右键全部可用。应用窗口的标题栏右键由内核
 * 直接弹系统菜单 (最大化/最小化/关闭), 不依赖各应用自己绑右键 ——
 * 任何窗口 (含未绑右键的应用) 右键都有响应, Windows 习惯。 */
#define SYSMENU_W   150
#define SYSMENU_IH  30
/* 8.17: sysmenu 项数随目标窗口 resizable 变 —— 不可拉伸窗口只 最小化/关闭 */
static int sysmenu_n(wm_window_t *w) { return w->resizable ? 3 : 2; }
static int g_sysm_win = -1;        /* 目标窗口索引; -1 = 菜单关闭 */
static int g_sysm_x = 0, g_sysm_y = 0;
static u64 g_sysm_open_tick = 0;   /* 10-31k: 开启时刻 (滑入动画计时) */

static void sysmenu_close(void) {
    if (g_sysm_win >= 0) { g_sysm_win = -1; wm_mark_dirty(); }
}
static void sysmenu_open(int widx, int mx, int my) {
    g_sysm_win = widx;
    g_sysm_open_tick = proc_tick_total();   /* 10-31k: 滑入动画起点 */
    g_sysm_x = mx;
    if (g_sysm_x > fb_width() - SYSMENU_W) g_sysm_x = fb_width() - SYSMENU_W;
    if (g_sysm_x < 0) g_sysm_x = 0;
    g_sysm_y = my;
    int n = sysmenu_n(&g_windows[widx]);
    if (g_sysm_y > fb_height() - WM_TASKBAR_H - n * SYSMENU_IH - 8)
        g_sysm_y = fb_height() - WM_TASKBAR_H - n * SYSMENU_IH - 8;
    if (g_sysm_y < 0) g_sysm_y = 0;
    wm_mark_dirty();
}
static const char *sysmenu_label(int i, wm_window_t *w) {
    if (!w->resizable) {   /* 0=最小化 1=关闭 (无“最大化/还原”) */
        if (i == 0) return "最小化";
        return "关闭";
    }
    if (i == 0) return w->maximized ? "还原" : "最大化";
    if (i == 1) return "最小化";
    return "关闭";
}
static void sysmenu_pick(int item) {
    wm_window_t *w = &g_windows[g_sysm_win];
    if (!w->resizable) {   /* 0=最小化 1=关闭 */
        if (item == 0) wm_minimize(w);
        else if (!(wm_secure_active() && w->owner_pid == wm_secure_owner())) /* 10-31k */
            wm_close_window(w);
    } else {
        if (item == 0) { if (w->maximized) wm_restore(w); else wm_maximize(w); }
        else if (item == 1) wm_minimize(w);
        else if (!(wm_secure_active() && w->owner_pid == wm_secure_owner())) /* 10-31k: 同✕禁关安全属主 */
            wm_close_window(w);
    }
    g_sysm_win = -1;
    wm_mark_dirty();
}
/* 画系统菜单 (wm_sys_poll 渲染路径调用, 在任务栏之后 = 永远最顶)
 * 10-31k 动画: 开启后 ~7 tick (70ms) 从上滑入 14px (二次缓出) */
static void wm_draw_sysmenu(void) {
    if (g_sysm_win < 0) return;
    wm_window_t *w = &g_windows[g_sysm_win];
    if (w->dead || !w->visible) { g_sysm_win = -1; return; }
    int n = sysmenu_n(w);
    int mw = SYSMENU_W, mh = n * SYSMENU_IH + 8;
    int slide = 0; {
        u64 dt = proc_tick_total() - g_sysm_open_tick;
        if (dt < 7) { int p = (int)dt; slide = 14 - (p * p * 14) / 49; }
        if (slide < 0) slide = 0;
    }
    int sy = g_sysm_y - slide;
    fb_draw_rect(g_sysm_x, sy, mw, mh, 0xF4F4F4);
    fb_draw_rect(g_sysm_x, sy, mw, 1, 0x888888);
    fb_draw_rect(g_sysm_x, sy + mh - 1, mw, 1, 0x888888);
    fb_draw_rect(g_sysm_x, sy, 1, mh, 0x888888);
    fb_draw_rect(g_sysm_x + mw - 1, sy, 1, mh, 0x888888);
    int mx = g_mouse_x, my = g_mouse_y;
    for (int i = 0; i < n; i++) {
        int iy = sy + 4 + i * SYSMENU_IH;
        int hov = (mx >= g_sysm_x && mx < g_sysm_x + mw &&
                   my >= iy && my < iy + SYSMENU_IH);
        if (hov) fb_draw_rect(g_sysm_x + 2, iy, mw - 4, SYSMENU_IH, 0x3377CC);
        font_draw_text_sz(g_sysm_x + 12, iy + (SYSMENU_IH - font_line_height(16)) / 2,
                          sysmenu_label(i, w), hov ? 0xFFFFFF : 0x333333,
                          hov ? 0x3377CC : FB_TRANSPARENT, 16);
    }
}

/* ---- 阶段 8.15: 开始菜单 (任务栏 NDNUTO 徽标点击弹出, 内核直接 spawn) ----
 * 用户反馈"徽标摁不了的, 点不了的" —— 原来徽标只是画的装饰矩形, 无命中判定。
 * 复用 sysmenu 的浮窗/拾取模式; 菜单项 = 固定应用列表, 点击 proc_spawn_app
 * (内核态安全 spawn, 内部切 CR3)。渲染在 sysmenu 之后 = 永远最顶。 */
/* 9a (8.23): 大开始菜单 —— 半屏面板, 动态枚举 /apps/*.jkl 快捷方式,
 * 底部 锁定/注销/关机/用户管理; 应用项鼠标悬停 ~0.8s 自动打开 (用户钦点,
 * 放大动画属后续批)。替代 8.15 的 170 宽小浮窗 (用户: "非常丑")。 */
#define START_W        (fb_width() * 45 / 100)      /* ~半屏宽 */
#define START_TOP_H    64                           /* 顶部栏 (NDNUTO + 用户名) */
#define START_BOT_H    52                           /* 底部按钮栏 */
#define START_CELL_W   200
#define START_CELL_H   56
#define START_COLS     2
#define START_MAX_APPS 16                           /* 半屏两列上限 */
#define START_HOVER_TICKS 80                         /* ~0.8s 悬停自动开 */
typedef struct {
    char name[24];        /* 图标名 (.jkl 去 suffix) */
    char qbc[64];         /* 目标 .qbc 路径 (读 .jkl 内容) */
    int  color;
} start_app_t;
static start_app_t g_start_list[START_MAX_APPS];
static int g_start_apps_n = 0;
static int g_start_open = 0;
static u64 g_start_open_tick = 0;   /* 10-31k: 开启时刻 (上滑入动画计时) */
static int g_start_x = 4, g_start_y = 0, g_start_w = 0, g_start_h = 0;
static int g_start_hov_idx = -1;        /* 当前悬停应用项 (-1=无) */
static u64 g_start_hov_since = 0;       /* 悬停起始 tick */

static int start_icon_color(const char *name) {
    int n = 0;
    while (name[n]) n++;
    switch (n % 5) {
        case 1: return 2254404;
        case 2: return 6693478;
        case 3: return 6702114;
        case 4: return 4482594;
        default: return 2245734;
    }
}
/* 9a (8.23d): 内核 CR3 访问器 —— startmenu_refresh 要读 initramfs 物理区
 * (.jkl 内容 data 指向 0xA70000 一带), 用户页表没有低区身份映射,
 * 用户 CR3 下解引用 = 内核态 #PF = 整机卡死 (用户实报: 点徽标卡死)。 */
extern u64 proc_kernel_cr3(void);   /* proc.c 导出 (syscall 上下文=用户 CR3!)

/* 枚举 ramfs /apps/*.jkl -> g_start_list (名字 + 目标 + 色块)
 * ⚠ 全程切内核 CR3 (函数返回前切回): 任何 return 路径都在退出块之后。 */
static void startmenu_refresh_impl(void) {
    g_start_apps_n = 0;
    int total = ramfs_dir_count("apps/");
    for (int i = 0; i < total && g_start_apps_n < START_MAX_APPS; i++) {
        char fn[64];
        if (ramfs_dir_entry("apps/", i, fn, sizeof(fn)) <= 0) continue;
        int l = 0;
        while (fn[l]) l++;
        if (l < 5) continue;
        /* 后缀 .jkl? (fn[l-4..l-1]) */
        if (fn[l-4] != '.' || fn[l-3] != 'j' || fn[l-2] != 'k' || fn[l-1] != 'l')
            continue;
        fn[l-4] = 0;                        /* 去后缀 = 图标名 */
        start_app_t *a = &g_start_list[g_start_apps_n];
        int k = 0;
        while (fn[k] && k < 23) { a->name[k] = fn[k]; k++; }
        a->name[k] = 0;
        /* 读 /apps/<名>.jkl 内容 = 目标路径 (initramfs 物理区! 须内核 CR3) */
        char path[80];
        int p = 0;
        const char pre[] = "/apps/";
        while (pre[p]) { path[p] = pre[p]; p++; }
        for (k = 0; fn[k] && p < 78; k++) path[p++] = fn[k];
        path[p] = 0;
        path[p++] = '.'; path[p++] = 'j'; path[p++] = 'k'; path[p++] = 'l';
        path[p] = 0;
        const ramfs_entry_t *e = ramfs_lookup(path);
        if (!e || !e->size) continue;
        int m = 0;
        const char *src = (const char *)e->data;
        while (m < 62 && m < (int)e->size - 1 && src[m]) {
            a->qbc[m] = src[m]; m++;
        }
        /* 去行尾换行 */
        while (m > 0 && (a->qbc[m-1] == '\n' || a->qbc[m-1] == '\r')) m--;
        a->qbc[m] = 0;
        if (!m) continue;
        a->color = start_icon_color(a->name);
        g_start_apps_n++;
    }
}
static void startmenu_refresh(void) {
    /* 8.23d: 本函数在 syscall (用户 CR3) 上下文被调用 —— 读 .jkl 物理
     * 区必须切内核 CR3, 否则 #PF 卡死 (用户实报点徽标卡死, 本轮根治) */
    u64 saved;
    __asm__ volatile("mov %%cr3, %0" : "=r"(saved));
    if (saved != proc_kernel_cr3()) {
        __asm__ volatile("mov %0, %%cr3" :: "r"(proc_kernel_cr3()) : "memory");
    }
    startmenu_refresh_impl();
    if (saved != proc_kernel_cr3()) {
        __asm__ volatile("mov %0, %%cr3" :: "r"(saved) : "memory");
    }
}
static void startmenu_close(void) {
    if (g_start_open) { g_start_open = 0; g_start_hov_idx = -1; wm_mark_dirty(); }
}
static void startmenu_open(void) {
    startmenu_refresh();
    g_start_open = 1;
    g_start_open_tick = proc_tick_total();   /* 10-31k: 上滑入动画起点 */
    g_start_w = START_W;
    int rows = (g_start_apps_n + START_COLS - 1) / START_COLS;
    if (rows < 3) rows = 3;
    g_start_h = START_TOP_H + rows * START_CELL_H + START_BOT_H + 8;
    g_start_x = 4;
    g_start_y = fb_height() - WM_TASKBAR_H - g_start_h;
    if (g_start_y < 0) g_start_y = 0;
    g_start_hov_idx = -1;
    sysmenu_close();
    wm_mark_dirty();
}
/* 应用项命中 (-1=无); 索引 0..g_start_apps_n-1 */
static int startmenu_hit_app(int mx, int my) {
    int gx = mx - g_start_x - 8;
    int gy = my - g_start_y - START_TOP_H;
    if (gx < 0 || gy < 0) return -1;
    int col = gx / START_CELL_W, row = gy / START_CELL_H;
    if (col >= START_COLS) return -1;
    int idx = row * START_COLS + col;
    if (idx >= g_start_apps_n) return -1;
    return idx;
}
/* 底部按钮区命中: 0=锁定 1=注销 2=关机 3=用户管理 (-1=无) */
static int startmenu_hit_bot(int mx, int my) {
    int by = g_start_y + g_start_h - START_BOT_H;
    if (my < by || my >= g_start_y + g_start_h - 4 ||
        mx < g_start_x + 8 || mx >= g_start_x + g_start_w - 8) return -1;
    int bw = (g_start_w - 16) / 4;
    int idx = (mx - g_start_x - 8) / bw;
    return idx < 0 ? -1 : idx;
}
static void startmenu_launch(int idx) {
    if (idx < 0 || idx >= g_start_apps_n) return;
    g_start_open = 0;
    g_start_hov_idx = -1;
    wm_mark_dirty();
    printk("[wm] 开始菜单: 启动 %s\n", g_start_list[idx].name);
    proc_spawn_app(g_start_list[idx].qbc);
}
static const char *g_start_bot[4] = { "锁定", "注销", "关机", "用户管理" };
static void startmenu_bot_pick(int idx) {
    g_start_open = 0;
    g_start_hov_idx = -1;
    wm_mark_dirty();
    int uid = proc_desktop_uid();
    if (idx == 0) {
        proc_spawn_app("锁屏.qbc");
    } else if (idx == 1) {
        /* 注销: 结束桌面进程 -> idle hook 重启登录 (uid 延续链断开) */
        extern int proc_kill_by_name(const char *name);
        proc_kill_by_name("桌面");
    } else if (idx == 2) {
        if (uid != 0) { printk("[perm] deny shutdown uid=%d (开始菜单)\n", uid); return; }
        printk("[user] shutdown (开始菜单)\n");
        __asm__ volatile("cli");
        for (;;) __asm__ volatile("hlt");
    } else if (idx == 3) {
        proc_spawn_app("用户管理.qbc");
    }
}
/* 点击菜单区: 应用项启动 / 底部按钮执行; 区外关闭 */
static void startmenu_pick(int mx, int my) {
    int app = startmenu_hit_app(mx, my);
    if (app >= 0) { startmenu_launch(app); return; }
    int bot = startmenu_hit_bot(mx, my);
    if (bot >= 0) { startmenu_bot_pick(bot); return; }
    startmenu_close();
}
/* 悬停自动开: wm_sys_poll 每轮调 (菜单开着时); 同一项悬停超时 -> 启动 */
static void startmenu_hover_check(void) {
    if (!g_start_open) return;
    int idx = startmenu_hit_app(g_mouse_x, g_mouse_y);
    if (idx != g_start_hov_idx) {
        g_start_hov_idx = idx;
        g_start_hov_since = proc_tick_total();
        if (idx >= 0) wm_mark_dirty();      /* 高亮变化重绘 */
        return;
    }
    if (idx >= 0 && g_start_hov_since &&
        proc_tick_total() - g_start_hov_since >= START_HOVER_TICKS) {
        startmenu_launch(idx);              /* 悬停 ~0.8s 自动打开 */
    }
}
/* 画大开始菜单 (渲染管线最后, sysmenu 之上) */
static void wm_draw_startmenu(void) {
    if (!g_start_open) return;
    /* 10-31k 动画: 开启后 ~9 tick (90ms) 自任务栏上滑入 20px (二次缓出)。
     * 临时平移 g_start_y 绘制, 画完还原 —— 命中逻辑不受影响 (动画短于人反应) */
    int save_y = g_start_y;
    {
        u64 dt = proc_tick_total() - g_start_open_tick;
        if (dt < 9) { int p = (int)dt; g_start_y += 20 - (p * p * 20) / 81; }
    }
    int mw = g_start_w, mh = g_start_h;
    fb_draw_rect(g_start_x, g_start_y, mw, mh, 0x20202C);
    fb_draw_rect(g_start_x, g_start_y, mw, 1, 0x4A90E2);
    fb_draw_rect(g_start_x, g_start_y + mh - 1, mw, 1, 0x4A90E2);
    fb_draw_rect(g_start_x, g_start_y, 1, mh, 0x4A90E2);
    fb_draw_rect(g_start_x + mw - 1, g_start_y, 1, mh, 0x4A90E2);
    /* 顶部栏: NDNUTO 大字 + 会话用户名 */
    fb_draw_rect(g_start_x + 2, g_start_y + 2, mw - 4, START_TOP_H - 6, 0x3377CC);
    font_draw_text_sz(g_start_x + 18, g_start_y + 16, "NDNUTO", 0xFFFFFF, 0x3377CC, 26);
    {
        int uid = proc_desktop_uid();
        const char *un = user_name_by_uid(uid >= 0 ? uid : 0);
        if (!un) un = "?";
        font_draw_text_sz(g_start_x + mw - 160, g_start_y + 20, un, 0xFFFFFF, 0x3377CC, 18);
    }
    /* 应用网格: 两列大格 (色块 40 + 名字; 悬停高亮) */
    for (int i = 0; i < g_start_apps_n; i++) {
        int col = i % START_COLS, row = i / START_COLS;
        int gx = g_start_x + 8 + col * START_CELL_W;
        int gy = g_start_y + START_TOP_H + row * START_CELL_H;
        int hov = (i == g_start_hov_idx);
        if (hov) fb_draw_rect_round(gx, gy, START_CELL_W - 8, START_CELL_H - 8,
                                    8, 0x3377CC);
        else     fb_draw_rect_round(gx, gy, START_CELL_W - 8, START_CELL_H - 8,
                                    8, 0x2A2A3E);
        fb_draw_rect_round(gx + 8, gy + 8, 32, 32, 6, g_start_list[i].color);
        font_draw_text_sz(gx + 48, gy + (START_CELL_H - 8 - font_line_height(16)) / 2,
                          g_start_list[i].name, hov ? 0xFFFFFF : 0xDDDDDD,
                          hov ? 0x3377CC : 0x2A2A3E, 16);
    }
    /* 底部按钮栏: 锁定/注销/关机/用户管理 (悬停高亮) */
    int by = g_start_y + mh - START_BOT_H;
    int bw = (mw - 16) / 4;
    for (int i = 0; i < 4; i++) {
        int bx = g_start_x + 8 + i * bw;
        int hov = (g_mouse_x >= bx && g_mouse_x < bx + bw &&
                   g_mouse_y >= by && g_mouse_y < by + START_BOT_H - 8);
        fb_draw_rect_round(bx, by, bw - 6, START_BOT_H - 12, 8,
                           hov ? 0x4A90E2 : 0x2A2A3E);
        const char *t = g_start_bot[i];
        int tw = font_text_width_sz(t, 16);
        font_draw_text_sz(bx + (bw - 6 - tw) / 2, by + 8, t,
                          0xFFFFFF, hov ? 0x4A90E2 : 0x2A2A3E, 16);
    }
    g_start_y = save_y;   /* 10-31k: 还原滑入平移 */
}

/* 阶段 8.14: 鼠标是否悬停在控件内 (SYS_ctrl_hover -> 检测按钮语法)
 * ctrl_id 是 qithon 全局控件号 (1 基: win_idx*16+ctrl+1)。
 * 客户区相对坐标转屏幕: 加窗口偏移 + 标题栏 (plain 窗无标题栏) */
int wm_ctrl_hover(int ctrl_id) {
    if (ctrl_id < 1) return 0;
    int widx = (ctrl_id - 1) / WM_MAX_CTRLS;
    int cidx = (ctrl_id - 1) % WM_MAX_CTRLS;
    if (widx < 0 || widx >= g_win_count) return 0;
    wm_window_t *w = &g_windows[widx];
    if (!w->visible || w->dead || w->minimized) return 0;
    if (cidx < 0 || cidx >= w->ctrl_count) return 0;
    wm_ctrl_t *c = &w->ctrls[cidx];
    int off_y = w->plain ? 0 : WM_TITLE_H;
    int lx = g_mouse_x - w->x;
    int ly = g_mouse_y - w->y - off_y;
    return (lx >= c->x && lx < c->x + c->w &&
            ly >= c->y && ly < c->y + c->h) ? 1 : 0;
}

/* 9a (8.23): 控件圆角/位置读写 (SYS 73/75/76; qithon .jui radius 链 + 桌面布局) */
static wm_ctrl_t *ctrl_by_id(int ctrl_id, wm_window_t **pwin, int *pcidx) {
    if (ctrl_id < 1) return 0;
    int widx = (ctrl_id - 1) / WM_MAX_CTRLS;
    int cidx = (ctrl_id - 1) % WM_MAX_CTRLS;
    if (widx < 0 || widx >= g_win_count) return 0;
    wm_window_t *w = &g_windows[widx];
    if (!w->visible || w->dead) return 0;
    if (cidx < 0 || cidx >= w->ctrl_count) return 0;
    if (pwin) *pwin = w;
    if (pcidx) *pcidx = cidx;
    return &w->ctrls[cidx];
}
int wm_ctrl_radius(int ctrl_id, int r) {
    wm_ctrl_t *c = ctrl_by_id(ctrl_id, 0, 0);
    if (!c) return -1;
    c->radius = r;
    wm_mark_dirty();
    return 0;
}
long wm_ctrl_get_pos(int ctrl_id) {
    wm_ctrl_t *c = ctrl_by_id(ctrl_id, 0, 0);
    if (!c) return -1;
    return (long)c->x | ((long)c->y << 12);
}
int wm_ctrl_set_pos(int ctrl_id, int x, int y) {
    wm_window_t *w;
    wm_ctrl_t *c = ctrl_by_id(ctrl_id, &w, 0);
    if (!c || !w) return -1;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > 4095) x = 4095;
    if (y > 4095) y = 4095;
    c->x = x;
    c->y = y;
    wm_mark_dirty();
    return 0;
}

/* ---- 8.23d: 安全模式 (UAC/锁屏共用) ----
 * on: 全屏纯黑, 任务栏/壁纸/图标层/浮层全部隐藏, 鼠标只允许操作
 * 属主 pid 的窗口; 鼠标划动查询照常。off: 一切复原。
 * 属主 = 调用进程 (拉起它的 UAC/锁屏专属 —— 关闭即复原, 别人点不动)。 */
static int g_secure_mode = 0;
static int g_secure_pid  = 0;
int wm_secure_mode(int on, int owner_pid) {
    g_secure_mode = on ? 1 : 0;
    g_secure_pid  = on ? owner_pid : 0;
    if (on) { sysmenu_close(); startmenu_close(); g_icon_drag = 0; }
    wm_mark_dirty();
    printk("[wm] 安全模式 %s (属主 pid %d)\n", on ? "开" : "关", owner_pid);
    return 0;
}
int wm_secure_active(void) { return g_secure_mode; }
/* 10-17: 安全属主(锁屏/UAC/登录拉起者)是否自己有可见窗口。
 * SYS_yield 渲染钩子只服务"无窗口锁屏"—— 登录界面有自己的窗口走正常
 * win_poll 渲染, 若 yield 钩子也整屏 blit 壁纸 = 双渲染管线互踩
 * (键盘轮询被 3MB blit 挤爆 -> 按键 2~3 秒一次的根因之一)。 */
int wm_secure_owner_windowless(void) {
    if (!g_secure_mode) return 0;
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *w = &g_windows[i];
        if (w->dead || w->minimized) continue;
        if (w->owner_pid == g_secure_pid) return 0;   /* 有窗口: 不是锁屏态 */
    }
    return 1;
}
int wm_secure_owner(void) { return g_secure_pid; }
/* 10-31f: 锁屏态唤醒 —— 还原属主最小化窗口 (点击/键盘同语义入口)。
 * 返回 1=还原了一扇 (本次输入被吞); 0=无最小化窗口 (真锁屏, 不动)。 */
int wm_secure_restore_minimized(void) {
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *win = &g_windows[i];
        if (!win->visible || win->dead || win->plain) continue;
        if (win->owner_pid != g_secure_pid) continue;
        if (win->minimized) {
            win->minimized = 0;
            z_push(i);
            g_active = win;
            wm_mark_dirty();
            printk("[wm] 锁屏态唤醒 -> 还原属主最小化窗口 win%d\n", i + 1);
            return 1;
        }
    }
    return 0;
}
/* 8.23d: 鼠标实时位置 (锁屏壁纸划动检测; SYS_mouse_pos) */
long wm_mouse_pos(void) {
    /* 10-31: 高 8 位打包鼠标按键 (bit24=左 bit25=右) —— 锁屏手势需判"按住",
     * 原只回坐标导致"按住上滑"没实现按住判定, 鼠标随手向上一动 60px 就秒解锁。
     * 低 24 位坐标语义不变, 现有拆包 (取余 4096 / 除 4096) 不受影响。 */
    return (long)g_mouse_x | ((long)g_mouse_y << 12) |
           ((long)(g_mouse_buttons & 3) << 24);
}
/* 10-31i: 设鼠标位置 —— 锁屏手势解锁后光标归中 (exec 渲染断档期间
 * 手部余动聚合不再顶到屏角, 用户观感"惯性"); 边界钳制同渲染管线。 */
void wm_mouse_warp(int x, int y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= fb_width())  x = fb_width() - 1;
    if (y >= fb_height()) y = fb_height() - 1;
    g_mouse_x = x;
    g_mouse_y = y;
}

/* 8.17: 鼠标是否在某个可拉伸窗口的右下角缩放区 (18×18)。
 * 在 wm_sys_poll 渲染管线决定光标形状用: 命中 → 双向箭头, 否则普通箭头。 */
int wm_mouse_on_grip(void) {
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *w = &g_windows[i];
        if (!w->visible || w->dead || w->minimized || w->plain) continue;
        if (!w->resizable || w->maximized) continue;
        if (g_mouse_x >= w->x + w->w - 18 && g_mouse_x < w->x + w->w &&
            g_mouse_y >= w->y + w->h - 18 && g_mouse_y < w->y + w->h)
            return 1;
    }
    return 0;
}

/* 阶段 8.11: 键盘焦点属主 —— z 序最顶窗口的属主 pid (无窗口返回 -1)。
 * SYS_key_poll 用它路由键盘: 谁的窗口在最顶谁拿键 (终端/记事本并存不抢键) */
long wm_key_focus_pid(void) {
    /* 8.23d: 安全模式下键盘全部路由给属主 (锁屏/UAC 应用) ——
     * 否则无窗口时 focus=-1, 键盘事件丢弃, 锁屏永远收不到键 (真锁死) */
    if (g_secure_mode) return (long)g_secure_pid;
    for (int i = 0; i < g_zn; i++) {
        int idx = g_z[i];
        if (idx < 0 || idx >= g_win_count) continue;
        wm_window_t *w = &g_windows[idx];
        if (w->dead || !w->visible || w->minimized) continue;
        return (long)w->owner_pid;
    }
    return -1;
}

/* 阶段 8.5: 任务栏命中检测 (定义在 draw_window 之后; 此处前向声明) */
static int hit_taskbar(int mx, int my, int pressed);

/* ---- 绘制 ---- */
static void draw_window(wm_window_t *win) {
    int title_px = 18;
    int widx = (int)(win - g_windows);
    /* 阶段 8.5: 最小化的窗口不渲染 (任务栏画其按钮) */
    if (win->minimized) return;
    if (win->plain) {
        /* 阶段 8: 无框窗口 —— 整窗即客户区 (桌面背景), 无标题栏/边框 */
        fb_draw_rect(win->x, win->y, win->w, win->h, win->bg_color);
        /* 阶段 8.2: 小尺寸 plain (右键菜单浮层) 画 1px 边框看清边界;
         * 全屏桌面背景不画 */
        if (win->w != fb_width() || win->h != fb_height()) {
            fb_draw_rect(win->x, win->y, win->w, 1, C_WIN_BORDER);
            fb_draw_rect(win->x, win->y + win->h - 1, win->w, 1, C_WIN_BORDER);
            fb_draw_rect(win->x, win->y, 1, win->h, C_WIN_BORDER);
            fb_draw_rect(win->x + win->w - 1, win->y, 1, win->h, C_WIN_BORDER);
        }
    } else {
    /* 标题栏 */
    u32 tc = (win == g_active) ? C_TITLEBAR_ON : C_TITLEBAR;
    fb_draw_rect(win->x, win->y, win->w, WM_TITLE_H, tc);
    font_draw_text_sz(win->x + 8, win->y + (WM_TITLE_H - font_line_height(title_px)) / 2,
                      win->title, C_TEXT_INV, FB_TRANSPARENT, title_px);

    /* 阶段 8.11: 右上角三键 —— 用户要求改白色 (原红/黄/绿配色嫌丑)。
     * 符号不再用字符, 改矢量绘制 (2px 线条), 白底浅灰边 + 深灰符号。
     * 8.17: 不可拉伸窗口跳过最大化键 (bi=1), 只画 最小化+关闭 */
    int by = btn_y(win), bh = WM_BTN_H;
    int nbtn = win->resizable ? 3 : 2;
    /* 白色按钮底 + 浅灰描边 */
    for (int bi = 0; bi < nbtn; bi++) {
        int bx = (bi == 0) ? btn_min_x(win) :
                 (bi == nbtn - 1) ? btn_close_x(win) : btn_max_x(win);
        fb_draw_rect(bx, by, WM_BTN_W, bh, 0xFFFFFF);
        fb_draw_rect(bx, by, WM_BTN_W, 1, 0xB8C4CE);
        fb_draw_rect(bx, by + bh - 1, WM_BTN_W, 1, 0xB8C4CE);
        fb_draw_rect(bx, by, 1, bh, 0xB8C4CE);
        fb_draw_rect(bx + WM_BTN_W - 1, by, 1, bh, 0xB8C4CE);
    }
    /* 符号 (深灰 0x404040, 居中, 矢量绘制):
     * — 最小化: 底部横线 | □ 最大化: 方框 | 还原: 双方框 | ✕ 关闭: 斜叉 */
    u32 gc = 0x404040;
    {   /* — 最小化: 中线下方 2px 横线 */
        int bx = btn_min_x(win), cx = bx + WM_BTN_W / 2, cy = by + bh / 2 + 3;
        fb_draw_rect(cx - 6, cy, 12, 2, gc);
    }
    if (win->resizable) {   /* 8.17: 不可拉伸窗口不画最大化键符号 */
        int bx = btn_max_x(win), cx = bx + WM_BTN_W / 2, cy = by + bh / 2;
        if (win->maximized) {
            /* 还原: 后小框 (右上偏移) + 前大框 */
            fb_draw_rect(cx - 1, cy - 6, 8, 1, gc);
            fb_draw_rect(cx - 1, cy - 6, 1, 6, gc);
            fb_draw_rect(cx + 6, cy - 6, 1, 6, gc);
            fb_draw_rect(cx + 6, cy, 1, 1, gc);
            fb_draw_rect(cx - 5, cy - 2, 10, 1, gc);
            fb_draw_rect(cx - 5, cy + 5, 10, 1, gc);
            fb_draw_rect(cx - 5, cy - 2, 1, 8, gc);
            fb_draw_rect(cx + 4, cy - 2, 1, 8, gc);
        } else {
            fb_draw_rect(cx - 6, cy - 6, 12, 1, gc);
            fb_draw_rect(cx - 6, cy + 5, 12, 1, gc);
            fb_draw_rect(cx - 6, cy - 6, 1, 12, gc);
            fb_draw_rect(cx + 5, cy - 6, 1, 12, gc);
        }
    }   /* 8.17: 结束 if (resizable) */
    {   /* ✕ 关闭: 2px 斜叉 (像素级画线) */
        int bx = btn_close_x(win), cx = bx + WM_BTN_W / 2, cy = by + bh / 2;
        for (int i = -5; i <= 4; i++) {
            fb_put_pixel(cx + i, cy + i, gc);
            fb_put_pixel(cx + i + 1, cy + i, gc);
            fb_put_pixel(cx + i, cy - i, gc);
            fb_put_pixel(cx + i + 1, cy - i, gc);
        }
    }

    /* 客户区 */
    fb_draw_rect(win->x, client_y(win), win->w, win->h - WM_TITLE_H, win->bg_color);

    /* 外边框 1px */
    fb_draw_rect(win->x, win->y, win->w, 1, C_WIN_BORDER);
    fb_draw_rect(win->x, win->y + win->h - 1, win->w, 1, C_WIN_BORDER);
    fb_draw_rect(win->x, win->y, 1, win->h, C_WIN_BORDER);
    fb_draw_rect(win->x + win->w - 1, win->y, 1, win->h, C_WIN_BORDER);
    }

    /* 控件 */
    for (int i = 0; i < win->ctrl_count; i++) {
        wm_ctrl_t *c = &win->ctrls[i];
        int cx = win->x + c->x;
        int cy = client_y(win) + c->y;
        int px = c->px ? c->px : DEF_PX;
        int selected = ((widx * WM_MAX_CTRLS + i + 1) == g_sel_ctrl);
        if (c->type == WM_CTRL_LABEL) {
            font_draw_text_sz(cx, cy, c->text, C_TEXT, FB_TRANSPARENT, px);
        } else if (c->type == WM_CTRL_BUTTON) {
            u32 bg = c->clicked ? C_BTN_CLICK : C_BTN_BG;
            /* 9a (8.23): radius>0 圆角按钮 (JUI radius=N); 直角走原路径 */
            if (c->radius > 0) {
                fb_draw_rect_round(cx, cy, c->w, c->h, c->radius, bg);
                /* 圆角边框: 上下横线内缩 r, 竖线不画角区 (简化描边) */
                int r = c->radius;
                if (r > c->w / 2) r = c->w / 2;
                if (r > c->h / 2) r = c->h / 2;
                for (int t = r; t < c->w - r; t++) {
                    fb_put_pixel(cx + t, cy, C_WIN_BORDER);
                    fb_put_pixel(cx + t, cy + c->h - 1, C_WIN_BORDER);
                }
                for (int t = r; t < c->h - r; t++) {
                    fb_put_pixel(cx, cy + t, C_WIN_BORDER);
                    fb_put_pixel(cx + c->w - 1, cy + t, C_WIN_BORDER);
                }
            } else {
            fb_draw_rect(cx, cy, c->w, c->h, bg);
            /* 边框 */
            fb_draw_rect(cx, cy, c->w, 1, C_WIN_BORDER);
            fb_draw_rect(cx, cy + c->h - 1, c->w, 1, C_WIN_BORDER);
            fb_draw_rect(cx, cy, 1, c->h, C_WIN_BORDER);
            fb_draw_rect(cx + c->w - 1, cy, 1, c->h, C_WIN_BORDER);
            }
            /* 文字居中 */
            int tw = font_text_width_sz(c->text, px);
            int lh = font_line_height(px);
            int tx = cx + (c->w - tw) / 2;
            int ty = cy + (c->h - lh) / 2;
            if (tx < cx + 4) tx = cx + 4;
            font_draw_text_sz(tx, ty, c->text, C_TEXT, bg, px);
        } else if (c->type == WM_CTRL_MENU) {
            /* 阶段 8.2: 菜单项 —— 无边框左对齐; 按下/选中高亮底反白
             * 阶段 8.10: 加持久选中高亮 (任务管理器点行反馈, 修复"无法选中"观感) */
            int lh = font_line_height(px);
            int ty = cy + (c->h - lh) / 2;
            if (c->clicked || selected) {
                fb_draw_rect(cx, cy, c->w, c->h, 0x3377CC);
                font_draw_text_sz(cx + 10, ty, c->text, 0xFFFFFF, 0x3377CC, px);
            } else {
                font_draw_text_sz(cx + 10, ty, c->text, C_TEXT, FB_TRANSPARENT, px);
            }
        } else if (c->type == WM_CTRL_ICON) {
            /* 阶段 8.2: 桌面图标 —— 色块缩略图 + 描边 + 下方白字; 选中画外扩白框 */
            if (selected)
                fb_draw_rect(cx - 3, cy - 3, 50, 50, 0xFFFFFF);
            fb_draw_rect(cx, cy, 44, 44, c->color);
            fb_draw_rect(cx, cy, 44, 2, 0x2A2A2A);
            fb_draw_rect(cx, cy + 42, 44, 2, 0x2A2A2A);
            fb_draw_rect(cx, cy, 2, 44, 0x2A2A2A);
            fb_draw_rect(cx + 42, cy, 2, 44, 0x2A2A2A);
            int tw = font_text_width_sz(c->text, px);
            /* 8.15: 图标文字加阴影 —— 白字直画壁纸/亮背景看不清 (用户反馈) */
            font_draw_text_shadow(cx + 22 - tw / 2, cy + 50, c->text,
                                  0xFFFFFF, 0x000000, px);
        } else if (c->type == WM_CTRL_INPUT) {
            /* 阶段 8.8: 输入框 —— 白底 + 边框(焦点蓝/非焦点灰) + 文本 + 末尾光标竖线 */
            int gid = widx * WM_MAX_CTRLS + i + 1;
            int focused = (gid == g_focus_input);
            u32 border = focused ? 0x3060D0 : 0x909090;
            fb_draw_rect(cx, cy, c->w, c->h, 0xFFFFFF);
            fb_draw_rect(cx, cy, c->w, 1, border);
            fb_draw_rect(cx, cy + c->h - 1, c->w, 1, border);
            fb_draw_rect(cx, cy, 1, c->h, border);
            fb_draw_rect(cx + c->w - 1, cy, 1, c->h, border);
            font_draw_text_sz(cx + 6, cy + (c->h - font_line_height(px)) / 2,
                              c->text, 0x111111, 0xFFFFFF, px);
            if (focused) {
                int tw = font_text_width_sz(c->text, px);
                if (tw > c->w - 16) tw = c->w - 16;
                fb_draw_rect(cx + 8 + tw, cy + 4, 2, c->h - 8, 0x111111);
            }
        } else if (c->type == WM_CTRL_TEXTAREA) {
            /* 12-14: 多行文本区 (记事本输入模块): 左上对齐+自动换行+视口 */
            int gid = widx * WM_MAX_CTRLS + i + 1;
            int focused = (gid == g_focus_input);
            draw_textarea(cx, cy, c, focused);
        } else if (c->type == WM_CTRL_VSCROLL) {
            /* 8.15: 垂直滚动条 —— 轨道 + 上下箭头块 + 比例滑块 (宽 16) */
            fb_draw_rect(cx, cy, 16, c->h, 0xD8DCE4);
            fb_draw_rect(cx, cy, 16, 1, 0x8890A0);
            fb_draw_rect(cx, cy + c->h - 1, 16, 1, 0x8890A0);
            fb_draw_rect(cx, cy, 1, c->h, 0x8890A0);
            fb_draw_rect(cx + 15, cy, 1, c->h, 0x8890A0);
            int ah = 16;   /* 箭头块高 = 宽 */
            fb_draw_rect(cx + 1, cy + 1, 14, ah - 2, 0xC0C6D0);
            fb_draw_rect(cx + 1, cy + c->h - ah + 1, 14, ah - 2, 0xC0C6D0);
            for (int i = 0; i < 6; i++) {
                int hw = 5 - i;
                fb_draw_rect(cx + 8 - i, cy + 3 + i, i * 2 + 1, 1, 0x404040);
                fb_draw_rect(cx + 8 - hw, cy + c->h - 4 - hw, hw * 2 + 1, 1, 0x404040);
            }
            int track = c->h - ah * 2;
            if (track > 12 && c->vmax > 0) {
                int kh = track / 4;
                if (kh < 12) kh = 12;
                if (kh > track - 4) kh = track - 4;
                int ky = cy + ah + (track - kh) * c->value / c->vmax;
                fb_draw_rect(cx + 3, ky, 10, kh, 0x506070);
                fb_draw_rect(cx + 3, ky, 10, 1, 0x203040);
                fb_draw_rect(cx + 3, ky + kh - 1, 10, 1, 0x203040);
            }
        } else if (c->type == WM_CTRL_IMAGE) {
            /* 阶段 8.8: 图片 —— 像素池 blit (拉伸到控件区, A=0 透明跳过)
             * 像素格式 (编辑器 getImageData 小端 u32): A<<24|B<<16|G<<8|R */
            u32 *pxs = g_imgpool[c->img_slot];
            for (int iy = 0; iy < c->h && iy < 512; iy++) {
                int sy = iy * c->img_h / c->h;
                for (int ix = 0; ix < c->w && ix < 512; ix++) {
                    u32 v = pxs[sy * c->img_w + ix * c->img_w / c->w];
                    if ((v >> 24) == 0) continue;      /* 透明跳过 */
                    fb_put_pixel(cx + ix, cy + iy,
                                 ((v & 0xFF) << 16) | (v & 0xFF00) |
                                 ((v >> 16) & 0xFF));
                }
            }
        }
    }
}

void wm_render(void) {
    /* 阶段 8.8: 四层渲染 — 壁纸(最底) → 图标(比壁纸高一点) → 应用窗口(z序) → 任务栏(sys_poll画) */
    /* 1. 壁纸层 */
    for (int i = 0; i < g_win_count; i++)
        if (g_windows[i].visible && !g_windows[i].dead && g_windows[i].layer == 1)
            draw_window(&g_windows[i]);
    /* 2. 图标层 (壁纸之上, 应用之下) */
    for (int i = 0; i < g_win_count; i++)
        if (g_windows[i].visible && !g_windows[i].dead && g_windows[i].layer == 2)
            draw_window(&g_windows[i]);
    /* 3. 普通窗口层 (z 序从底到顶) */
    for (int i = g_zn - 1; i >= 0; i--) {
        int idx = g_z[i];
        if (idx >= 0 && idx < g_win_count && g_windows[idx].visible &&
            g_windows[idx].layer == 0)
            draw_window(&g_windows[idx]);
    }
}

/* 10-31h: 落点是否在安全属主的某个可见窗口内 */
static int secure_hit_owner_win(int mx, int my) {
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *win = &g_windows[i];
        if (!win->visible || win->dead || win->minimized) continue;
        if (win->owner_pid != g_secure_pid) continue;
        if (hit_win(win, mx, my)) return 1;
    }
    return 0;
}

/* ---- 事件处理 ---- */
void wm_handle_mouse(int mx, int my, int btn, int prev_btn) {
    int pressed  = (btn & 1) && !(prev_btn & 1);   /* 按下边沿 */
    int released = !(btn & 1) && (prev_btn & 1);  /* 松开边沿 */
    int rpressed = (btn & 2) && !(prev_btn & 2);  /* 阶段 8.1: 右键按下边沿 */

    /* 8.23d: 安全模式 —— 只允许属主进程的窗口响应; 任何其他输入(任务栏/
     * 壁纸/图标层/别人的窗口)全部吞掉; 鼠标划动仍被上层的取鼠标位置 记录。 */
    if (g_secure_mode) {
        /* 10-31h: 壁纸态手势唤醒 —— 与真锁屏交互统一: 属主窗口全部最小化
         * 后的壁纸态, 按住向上滑 >=120px 才还原 (原"一点就开"被用户嫌
         * "锁屏形同虚设"); 键盘唤醒保留 (SYS_key_poll 拦截)。
         * g_wake_drag_sy 按下点; 按下后首帧大跳(>100px, VMware grab 同步)
         * 重定起点; 松开/右键即放弃。 */
        static int g_wake_dragging = 0, g_wake_drag_sy = 0, g_wake_drag_armed = 0;
        static u64 g_wake_drag_tick = 0;   /* 10-31j: 按住计时起点 */
        if (pressed) {
            if (!secure_hit_owner_win(mx, my)) {
                if (!g_wake_dragging)
                    g_wake_drag_tick = proc_tick_total();
                g_wake_dragging = 1;
                g_wake_drag_sy = my;
                g_wake_drag_armed = 0;
                return;
            }
        }
        /* 右键: 属主窗口外吞 (原 8.23d 语义), 窗口内放行给后面右键逻辑 */
        if (rpressed) {
            g_wake_dragging = 0;
            if (!secure_hit_owner_win(mx, my)) return;
        }
        /* released 在属主窗口内才走 (否则吞); 属主窗口外松开 = 手势放弃 */
        if (released) {
            if (!secure_hit_owner_win(mx, my)) { g_wake_dragging = 0; return; }
        }
        /* 手势进行中: 按住移动持续来此 (无 pressed/released 边沿) */
        if (g_wake_dragging) {
            if (btn & 1) {
                if (!g_wake_drag_armed) {
                    /* 按下后首帧: 相对起点大跳 (grab 坐标同步) -> 重定起点 */
                    if (g_wake_drag_sy - my > 100 || my - g_wake_drag_sy > 100)
                        g_wake_drag_sy = my;
                    g_wake_drag_armed = 1;
                } else if (g_wake_drag_sy - my >= 120) {
                    g_wake_dragging = 0;
                    /* 10-31j: 位移达标但按住不足 20 tick(200ms) = 快速甩动,
                     * 本次手势作废 (必须松开重按), 与真锁屏脚本语义一致。 */
                    if (proc_tick_total() - g_wake_drag_tick >= 20) {
                        /* 10-31i: 还原成功后光标归中 (余动聚合不再顶到屏角) */
                        if (wm_secure_restore_minimized())
                            wm_mouse_warp(fb_width() / 2, fb_height() / 2);
                    }
                }
            } else {
                g_wake_dragging = 0;   /* 松开: 未达成即放弃 */
            }
        }
    }

    /* 右键: 锁存命中最顶层的窗口 + 坐标, 报 -2 (松开不处理) */
    if (rpressed) {
        sysmenu_close();   /* 阶段 8.11: 菜单开着时右键 = 关旧菜单再处理新右键 */
        startmenu_close(); /* 8.15: 开始菜单同样关闭 */
        g_ev_kind = 2;
        g_ev_x = mx; g_ev_y = my;
        g_ev_win = -1;
        /* 阶段 8.11: 任务栏区右键最优先 —— 强制路由给壁纸属主 (桌面 shell)。
         * 之前靠 z 序漏过才落到壁纸: 应用窗口拖下来盖住任务栏时任务栏右键失灵 */
        if (my >= fb_height() - WM_TASKBAR_H) {
            for (int i = 0; i < g_win_count; i++) {
                wm_window_t *win = &g_windows[i];
                if (!win->visible || win->dead || win->layer != 1) continue;
                g_ev_win = i;
                break;
            }
            return;
        }
        for (int i = 0; i < g_zn; i++) {          /* 阶段 8.2: 从顶往下 */
            int idx = g_z[i];
            wm_window_t *win = &g_windows[idx];
            if (!win->visible || win->dead) continue;
            if (hit_win(win, mx, my)) { g_ev_win = idx; break; }
        }
        /* 阶段 8.10: 修复四层重构后桌面右键失效 —— 壁纸/图标层不在 z 序,
         * z 序未命中时回退查图标层(layer 2) -> 壁纸层(layer 1)。
         * 壁纸全屏含任务栏区 -> 桌面 shell 收到, 任务栏区右键按坐标分流 */
        if (g_ev_win < 0) {
            for (int i = 0; i < g_win_count; i++) {
                wm_window_t *win = &g_windows[i];
                if (!win->visible || win->dead || win->layer != 2) continue;
                if (hit_win(win, mx, my)) { g_ev_win = i; break; }
            }
        }
        if (g_ev_win < 0) {
            for (int i = 0; i < g_win_count; i++) {
                wm_window_t *win = &g_windows[i];
                if (!win->visible || win->dead || win->layer != 1) continue;
                if (hit_win(win, mx, my)) { g_ev_win = i; break; }
            }
        }
        /* 阶段 8.11: 命中普通窗口的标题栏 -> 内核系统菜单 (全局窗口右键)。
         * 标题栏属内核地盘 (同三键), 客户区右键仍归应用自己。 */
        if (g_ev_win >= 0) {
            wm_window_t *win = &g_windows[g_ev_win];
            if (!win->plain && hit_titlebar(win, mx, my)) {
                g_ev_kind = 0;          /* 不发给应用 */
                sysmenu_open(g_ev_win, mx, my);
            }
        }
        return;
    }

    /* 9a (8.23): 图标拖动最优先 —— 按住中实时跟随 (与窗口拖动互斥:
     * 图标按下时清了 win->dragging, 不会同时进) */
    if (g_icon_drag) {
        if (btn & 1) {
            if (g_icon_drag_win) {
                /* 位置 = 原位 + (鼠标 - 起点), 客户区系 (减窗口偏移/标题栏) */
                int nx = g_icon_drag_cx + (mx - g_icon_drag_sx) - g_icon_drag_win->x;
                int ny = g_icon_drag_cy + (my - g_icon_drag_sy) -
                         g_icon_drag_win->y -
                         (g_icon_drag_win->plain ? 0 : WM_TITLE_H);
                if (nx < 0) nx = 0;
                if (ny < 0) ny = 0;
                if (nx > g_icon_drag_win->w - 48) nx = g_icon_drag_win->w - 48;
                if (ny > g_icon_drag_win->h - 80) ny = g_icon_drag_win->h - 80;
                g_icon_drag->x = nx;
                g_icon_drag->y = ny;
                wm_mark_dirty();
            }
            return;
        }
        /* 松开: 位移 <6px = 原轻点 → 还原原位 + **不清 clicked 不 return**,
         * 让后面的 released 段照常锁存点击 (qithon 事件链不断);
         * ≥6px = 真拖动 → 清 clicked 吞掉本次点击 (防误开应用)。 */
        {
            int dx = mx < g_icon_drag_sx ? g_icon_drag_sx - mx : mx - g_icon_drag_sx;
            int dy = my < g_icon_drag_sy ? g_icon_drag_sy - my : my - g_icon_drag_sy;
            if (dx + dy >= 6) {
                g_icon_drag->clicked = 0;   /* 拖过: 不触发点击 */
                printk("[wm] 图标拖放: -> (%d,%d)\n",
                       g_icon_drag->x, g_icon_drag->y);
                g_icon_drag = 0;
                g_icon_drag_win = 0;
                wm_mark_dirty();
                return;                     /* 有效拖动: 本次点击吞掉 */
            }
            /* 轻点: 跟随偏移归零 (clicked 保留给 released 段) */
            g_icon_drag->x = g_icon_drag_cx;
            g_icon_drag->y = g_icon_drag_cy;
        }
        g_icon_drag = 0;
        g_icon_drag_win = 0;
        /* fallthrough: 轻点 → 走下面的 released 锁存路径 */
    }

    /* 拖动中/缩放中的窗口优先处理 */
    if (g_active && (g_active->dragging || g_active->resizing)) {        if (btn & 1) {
            if (g_active->dragging) {
                /* 更新窗口位置 */
                g_active->x = mx - g_active->drag_off_x;
                g_active->y = my - g_active->drag_off_y;
                /* 阶段 8.10: 允许拖出屏幕 (窗口真实存在于屏外, Windows 习惯),
                 * 但保证标题栏一条留在屏内可拖回: 左右留 80px, 顶不出屏,
                 * 底可沉到任务栏后 (顶最多到任务栏上沿) */
                int W = g_active->w;
                if (g_active->x < -(W - 80)) g_active->x = -(W - 80);
                if (g_active->x > fb_width() - 80) g_active->x = fb_width() - 80;
                if (g_active->y < 0) g_active->y = 0;
                if (g_active->y > fb_height() - 40) g_active->y = fb_height() - 40;
            } else {
                /* 阶段 8.10: 右下角拖拽缩放 (跟随鼠标改 w/h, 钾最小尺寸) */
                int nw = mx - g_active->x;
                int nh = my - g_active->y;
                if (nw < WM_MIN_W) nw = WM_MIN_W;
                if (nh < WM_MIN_H) nh = WM_MIN_H;
                if (nw > fb_width()) nw = fb_width();
                if (nh > fb_height()) nh = fb_height();
                g_active->w = nw;
                g_active->h = nh;
            }
        } else {
            g_active->dragging = 0;
            g_active->resizing = 0;
        }
        return;
    }

    /* 按下: 选中窗口 + 可能开始拖动/点击按钮 */
    if (pressed) {
        g_press_empty = 0;
        /* 阶段 8.11: 系统菜单打开时最优先处理 ——
         * 点菜单项执行动作; 点外部关闭菜单并吞掉本次点击 (Windows 习惯) */
        if (g_sysm_win >= 0) {
            int sn = sysmenu_n(&g_windows[g_sysm_win]);
            if (mx >= g_sysm_x && mx < g_sysm_x + SYSMENU_W &&
                my >= g_sysm_y + 4 &&
                my < g_sysm_y + 4 + sn * SYSMENU_IH) {
                sysmenu_pick((my - g_sysm_y - 4) / SYSMENU_IH);
            } else {
                sysmenu_close();
            }
            return;
        }
        /* 9a (8.23): 开始菜单打开时最优先处理 (大面板: 应用网格 + 底部按钮) */
        if (g_start_open) {
            if (mx >= g_start_x && mx < g_start_x + g_start_w &&
                my >= g_start_y && my < g_start_y + g_start_h) {
                startmenu_pick(mx, my);
            } else {
                startmenu_close();
            }
            return;
        }
        /* 阶段 8.5: 先检任务栏 (永远置顶, 命中优先处理) */
        if (hit_taskbar(mx, my, 1)) return;
        /* 阶段 8.2: 按 z 序从顶往下找; 命中的窗口提升到顶 (点击切前台) */
        for (int i = 0; i < g_zn; i++) {
            int idx = g_z[i];
            wm_window_t *win = &g_windows[idx];
            if (!win->visible || !hit_win(win, mx, my)) continue;
            z_push(idx);   /* 置顶 (不动槽号, 控件编号不变) */
            g_active = win;
            /* 阶段 8.10: 右下角命中 (18x18) -> 开始缩放
             * 8.17: 不可拉伸窗口 (!resizable) 也不可缩放 */
            if (!win->plain && !win->maximized && win->resizable &&
                mx >= win->x + win->w - 18 && mx < win->x + win->w &&
                my >= win->y + win->h - 18 && my < win->y + win->h) {
                win->resizing = 1;
                return;
            }
            /* 8.15 修复: 三键判定独立于最大化 —— 原来三键被包在
             * !win->maximized 里, 窗口一全屏 就点不了 (还原/关闭全失灵,
             * 用户反馈"全屏之后不能再缩小也不能关闭")。只把拖动留在限制内。 */
            if (!win->plain && hit_titlebar(win, mx, my)) {
                if (hit_btn_close(win, mx, my)) {
                    /* 10-31k: 安全模式下禁止 ✕ 关属主窗口 —— 登录/UAC 被关 =
                     * 会话终结, idle_hook 重启登录 = 焦点丢失 + 疯狂重启循环
                     * (用户实测: 打字中窗口被关, 连环自杀重启 21 次)。
                     * 导航走应用自己的按钮 (返回锁屏等)。 */
                    if (g_secure_mode && win->owner_pid == g_secure_pid)
                        return;
                    wm_close_window(win); return;
                }
                /* 8.17: 不可拉伸窗口无最大化键 —— hit_btn_max 永不命中 (键位不在) */
                if (win->resizable && hit_btn_max(win, mx, my))   {
                    if (win->maximized) wm_restore(win); else wm_maximize(win);
                    return;
                }
                if (hit_btn_min(win, mx, my))   { wm_minimize(win); return; }
                /* 标题栏: 开始拖动 (无框窗口如桌面背景不可拖; 最大化时不可拖, 固定满屏) */
                if (!win->maximized) {
                    win->dragging = 1;
                    win->drag_off_x = mx - win->x;
                    win->drag_off_y = my - win->y;
                }
            }
            /* 客户区: 检查可点击控件 (按钮/菜单项/图标) */
            else {
                int cxi = mx - win->x;
                int cyi = my - client_y(win);
                int hit_btn = 0;
                for (int j = 0; j < win->ctrl_count; j++) {
                    wm_ctrl_t *c = &win->ctrls[j];
                    if (is_clickable(c) && hit_ctrl(c, cxi, cyi)) {
                        c->clicked = 1;
                        hit_btn = 1;
                    }
                    /* 9a: 命中图标 -> 开启拖动跟踪 (跟随/阈值判定见总入口段) */
                    if (c->type == WM_CTRL_ICON && hit_ctrl(c, cxi, cyi)) {
                        g_icon_drag = c;
                        g_icon_drag_win = win;
                        g_icon_drag_sx = mx; g_icon_drag_sy = my;
                        g_icon_drag_cx = c->x; g_icon_drag_cy = c->y;
                    }
                    /* 阶段 8.8: 点击输入框获焦点 (不算按钮命中)
                     * 12-14: TEXTAREA 同样获焦 (记事本大输入区) */
                    if ((c->type == WM_CTRL_INPUT ||
                         c->type == WM_CTRL_TEXTAREA) && hit_ctrl(c, cxi, cyi)) {
                        g_focus_input =
                            (int)((win - g_windows) * WM_MAX_CTRLS + j + 1);
                        hit_btn = 1;
                    }
                }
                /* 阶段 8.1: 点在窗口内但没中可点击控件 -> 空白点击候选 */
                if (!hit_btn) {
                    g_press_empty = 1;
                    g_ev_win = idx; g_ev_x = mx; g_ev_y = my;
                }
            }
            return;
        }
        /* 应用窗口没命中: 回退检查图标层 (layer 2, 在应用下面) */
        for (int i = 0; i < g_win_count; i++) {
            wm_window_t *win = &g_windows[i];
            if (!win->visible || win->dead || win->layer != 2) continue;
            if (!hit_win(win, mx, my)) continue;
            g_active = win;
            int cxi = mx - win->x;
            int cyi = my - client_y(win);
            int hit_btn = 0;
            for (int j = 0; j < win->ctrl_count; j++) {
                wm_ctrl_t *c = &win->ctrls[j];
                if (is_clickable(c) && hit_ctrl(c, cxi, cyi)) {
                    c->clicked = 1; hit_btn = 1;
                }
                if (c->type == WM_CTRL_ICON && hit_ctrl(c, cxi, cyi)) {
                    g_icon_drag = c;
                    g_icon_drag_win = win;
                    g_icon_drag_sx = mx; g_icon_drag_sy = my;
                    g_icon_drag_cx = c->x; g_icon_drag_cy = c->y;
                }
            }
            if (!hit_btn) { g_press_empty = 1; g_ev_win = i; g_ev_x = mx; g_ev_y = my; }
            return;
        }
        /* 回退检查壁纸层 (layer 1, 右键/空白) */
        for (int i = 0; i < g_win_count; i++) {
            wm_window_t *win = &g_windows[i];
            if (!win->visible || win->dead || win->layer != 1) continue;
            if (!hit_win(win, mx, my)) continue;
            g_press_empty = 1; g_ev_win = i; g_ev_x = mx; g_ev_y = my;
            return;
        }
        /* 点在所有窗口外: 取消活动 + 空白点击候选 */
        g_active = 0;
        g_press_empty = 1;
        g_ev_win = -1; g_ev_x = mx; g_ev_y = my;
        return;
    }

    /* 松开: 触发按钮回调 + 锁存点击事件 (供 syscall 轮询) */
    if (released && g_active) {
        wm_window_t *win = g_active;
        int cxi = mx - win->x;
        int cyi = my - client_y(win);
        for (int j = 0; j < win->ctrl_count; j++) {
            wm_ctrl_t *c = &win->ctrls[j];
            if (!is_clickable(c)) continue;
            if (c->clicked && hit_ctrl(c, cxi, cyi)) {
                if (c->type == WM_CTRL_VSCROLL) {
                    /* 8.15: 按点击位置调滚动值
                     * (上箭头 -1 / 下箭头 +1 / 滑块上方 -3 / 滑块下方 +3),
                     * 随后锁存点击事件 → qithon 绑定回调重读值重绘列表 */
                    int rel_y = cyi - c->y;
                    int ah = 16;
                    if (rel_y < ah) {
                        if (c->value > 0) c->value--;
                    } else if (rel_y >= c->h - ah) {
                        if (c->value < c->vmax) c->value++;
                    } else {
                        int track = c->h - ah * 2;
                        int kh = track / 4;
                        if (kh < 12) kh = 12;
                        if (kh > track - 4) kh = track - 4;
                        int ky = ah + (track - kh) * c->value / (c->vmax ? c->vmax : 1);
                        int step = 3;
                        if (rel_y < ky + kh / 2) c->value -= step;
                        else                     c->value += step;
                        if (c->value < 0) c->value = 0;
                        if (c->value > c->vmax) c->value = c->vmax;
                    }
                }
                /* 锁存点击 (无论有无内核回调; 用户进程经 SYS_win_poll 读取) */
                g_click_ctrl =
                    (int)((win - g_windows) * WM_MAX_CTRLS + j + 1);
                if (c->on_click) c->on_click(c);
            }
            c->clicked = 0;
        }
    }
    /* 阶段 8.1: 空白点击 —— 按下时没中任何按钮, 松开也没锁存控件 -> 报 -3
     * (win/x/y 用按下时刻锁存的值; 点窗口外/客户区空白都算) */
    if (released && g_press_empty) {
        g_press_empty = 0;
        g_ev_kind = 3;
    }
}

/* ---- 阶段 6: syscall GUI 支撑 ---- */

void wm_mark_dirty(void) { g_dirty = 1; }

wm_window_t *wm_win(int idx) {
    if (idx < 0 || idx >= g_win_count) return 0;
    return &g_windows[idx];
}

int wm_win_index(wm_window_t *w) {
    return (int)(w - g_windows);
}

/* 阶段 8: 关闭某属主进程的全部窗口 (进程退出收尸, 槽可复用)
 * 12-13h 根因修复: 原判定 `win->dead || !win->visible continue` 把
 * visible=0 的窗口跳过收尸 —— jui 链创建后未显示/中介/图层的窗口
 * (visible=0 但占槽) 永不释放 = WM_MAX_WINDOWS 8 槽被僵尸占满,
 * 第 9 个窗口创建失败 (用户实测: 连开记事本×4/设置/终端后
 * "窗口已达上限", 收尸日志 0 条 = 跳过实锤)。收尸必须只认 dead。 */
void wm_close_owner_windows(int pid) {
    int closed = 0;
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *win = &g_windows[i];
        if (win->dead) continue;
        if (win->owner_pid == pid) {
            wm_close_window(win);
            closed = 1;
        }
    }
    (void)closed;
}

/* 阶段 8.1: 关闭单个窗口 (死槽可复用) */
void wm_close_window(wm_window_t *w) {
    if (!w) return;
    /* 10-31 诊断: 三键/收尸路径可见 (用户实报"点三键没反应"曾无任何日志) */
    printk("[wm] 关闭窗口 win%d (pid %d)\n", (int)wm_win_index(w) + 1, w->owner_pid);
    if (g_active == w) g_active = 0;
    if (g_sysm_win == wm_win_index(w)) g_sysm_win = -1;  /* 8.11: 系统菜单跟着目标消亡 */
    w->visible = 0;
    w->dead = 1;
    w->ctrl_count = 0;
    z_drop(wm_win_index(w));   /* 阶段 8.2: 出 z 序 */
    wm_mark_dirty();
}

/* 阶段 8.2: 选中/取消选中某控件 (单击选中高亮; 0=全部取消) */
void wm_select_ctrl(int ctrl_id) {
    g_sel_ctrl = ctrl_id;
    wm_mark_dirty();
}

/* ---- 阶段 8.5: 窗口三键操作 ---- */

void wm_minimize(wm_window_t *w) {
    if (!w || w->plain) return;   /* 无框窗口(桌面/菜单)不最小化 */
    /* 10-31 诊断: 三键命中可见 */
    printk("[wm] 最小化窗口 win%d (pid %d)\n", (int)wm_win_index(w) + 1, w->owner_pid);
    w->minimized = 1;
    if (g_active == w) g_active = 0;
    wm_mark_dirty();
}

void wm_maximize(wm_window_t *w) {
    if (!w || w->plain || w->maximized || !w->resizable) return;   /* 8.17 守卫 */
    w->prev_x = w->x; w->prev_y = w->y; w->prev_w = w->w; w->prev_h = w->h;
    w->x = 0; w->y = 0;   /* 阶段 8.10: 顶部状态栏已移除, 从屏幕顶开始 */
    w->w = fb_width();
    w->h = fb_height() - WM_TASKBAR_H;
    w->maximized = 1;
    wm_mark_dirty();
}

void wm_restore(wm_window_t *w) {
    if (!w || !w->maximized) return;
    w->x = w->prev_x; w->y = w->prev_y; w->w = w->prev_w; w->h = w->prev_h;
    w->maximized = 0;
    wm_mark_dirty();
}

/* 阶段 8.1: 最近一次右键/空白点击事件信息 (打包给 SYS_ev_info) */
long wm_ev_info(void) {
    long win = (g_ev_win < 0) ? 0 : (long)(g_ev_win + 1);   /* 1 基, 0=无 */
    return win | ((long)g_ev_x << 8) | ((long)g_ev_y << 20);
}

/* 阶段 8: 整窗涂色 (客户区底色, 桌面背景) */
void wm_paint_window(wm_window_t *win, u32 rgb) {
    if (!win) return;
    win->bg_color = rgb;
    wm_mark_dirty();
}

void wm_draw_desktop(void) {
    /* 阶段 8.10: 顶部状态栏移除 (用户: 系统名称不需要, 挪到 设置-关于);
     * 时钟底部任务栏已有。保留空壳: 渲染管线引用不变。
     * 屏幕全高可用 (最大化 y=0, 壁纸/图标全屏)。 */
}

/* 阶段 8.5: 底部任务栏 —— 列举所有可见窗口的按钮 + 时钟 (永远置顶)。
 * 点击任务栏窗口按钮: 切该窗口到最顶 + 取消最小化 (还原) */
static int g_taskbar_hit = -1;   /* 任务栏按钮命中序号 (按下锁存, 松开判定) */
void wm_draw_taskbar(void) {
    int ty = fb_height() - WM_TASKBAR_H;
    fb_draw_rect(0, ty, fb_width(), WM_TASKBAR_H, 0x1A1A2E);
    /* 左侧开始按钮 (8.15: 可点击弹开始菜单, 开着时高亮反馈) */
    fb_draw_rect(4, ty + 6, 70, WM_TASKBAR_H - 12,
                 g_start_open ? 0x4A90E2 : 0x3377CC);
    font_draw_text_sz(16, ty + 10, "NDNUTO", 0xFFFFFF, g_start_open ? 0x4A90E2 : 0x3377CC, 16);
    /* 9a (8.23): 任务栏右侧时钟旁显示会话用户名 */
    {
        int uid = proc_desktop_uid();
        const char *un = user_name_by_uid(uid >= 0 ? uid : 0);
        if (!un) un = "?";
        int uw = font_text_width_sz(un, 16);
        font_draw_text_shadow(fb_width() - 10 - 86 - uw, ty + 10, un,
                              0xFFFFFF, 0x000000, 16);
    }
    /* 阶段 8.8: 窗口按钮 — 默认显示小图标方块, 鼠标悬停时展开显示名字
     * (Windows 风格: 平时只有图标, 悬停变长出名字) */
    int bx = 82;
    int icon_w = 36;       /* 默认窄: 只显示图标 */
    int hover_w = 120;      /* 悬停时宽: 图标+名字 */
    int mx = g_mouse_x, my = g_mouse_y;
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *w = &g_windows[i];
        if (w->dead || !w->visible || w->plain) continue;
        int hovered = (mx >= bx && mx < bx + hover_w && my >= ty);
        int bw = hovered ? hover_w : icon_w;
        u32 bg = (w == g_active && !w->minimized) ? 0x2874A6 :
                 hovered ? 0x35356E : 0x2A2A4E;
        fb_draw_rect(bx, ty + 4, bw, WM_TASKBAR_H - 8, bg);
        /* 图标方块 (左侧, 24×24, 纯色块 —— 阶段 8.10: 不再画标题首字) */
        fb_draw_rect(bx + 4, ty + 6, 24, WM_TASKBAR_H - 12, 0x4A6cf0);
        const char *t = w->title ? w->title : "?";
        /* 悬停时显示完整名字 */
        if (hovered) {
            char buf[32]; int n = 0;
            for (int k = 0; t[k] && n < 10 && n < 30; k++) {
                unsigned char c = (unsigned char)t[k];
                if (c >= 0x80) { buf[n++] = t[k]; if (++k < 30) buf[n++] = t[k];
                                 if (c >= 0xE0 && k < 30) buf[n++] = t[k]; }
                else buf[n++] = t[k];
            }
            buf[n] = 0;
            font_draw_text_sz(bx + 32, ty + 10, buf, 0xDDDDDD, bg, 16);
        }
        bx += bw + 4;
        if (bx + icon_w > fb_width() - 80) break;
    }
    /* 时钟 (右侧) —— 10-17: 从开机秒数(proc_tick)换成 RTC 真实时间
     * (用户: "系统时间每次都从零开始"; VMware RTC = 宿主机时间) */
    {
        rtc_time_t t;
        rtc_read(&t);
        int tz = 8;   /* 与 wallpaper.c 时钟一致的默认时区; 无 /etc/时区.cfg 时 */
        extern int wp_tz_hour(void);
        tz = wp_tz_hour();
        int h = t.hour + tz, m = t.min, s = t.sec;
        if (h < 0) h += 24;
        if (h >= 24) h -= 24;
        char buf[16]; int n = 0;
        buf[n++] = (char)('0' + (h / 10) % 10); buf[n++] = (char)('0' + h % 10); buf[n++] = ':';
        buf[n++] = (char)('0' + (m / 10) % 10); buf[n++] = (char)('0' + m % 10); buf[n++] = ':';
        buf[n++] = (char)('0' + (s / 10) % 10); buf[n++] = (char)('0' + s % 10); buf[n++] = 0;
        int tw = font_text_width_sz(buf, 16);
        /* 8.15: 时钟白字加阴影 (用户反馈不加阴影看不清) */
        font_draw_text_shadow(fb_width() - tw - 10, ty + 10, buf,
                              0xFFFFFF, 0x000000, 16);
    }
}

/* 阶段 8.5: 任务栏命中检测 (返回 1=命中, 并锁存/还原对应窗口) */
static int hit_taskbar(int mx, int my, int pressed) {
    int ty = fb_height() - WM_TASKBAR_H;
    if (my < ty || my >= ty + WM_TASKBAR_H) return 0;
    /* 8.15: 徽标区 (左侧 70×28, 与绘制同参数) 最优先 —— 原来只是画的装饰,
     * 无命中判定, 用户反馈"徽标摁不了的"; 点击 = 开/关开始菜单 */
    if (mx >= 4 && mx < 74 && my >= ty + 6 && my < ty + WM_TASKBAR_H - 6) {
        if (pressed) {
            if (g_start_open) startmenu_close();
            else startmenu_open();
        }
        return 1;
    }
    /* 窗口按钮列表 (与绘制同序; 悬停时宽 120, 默认 36) */
    int bx = 82, icon_w = 36, hover_w = 120;
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *w = &g_windows[i];
        if (w->dead || !w->visible || w->plain) continue;
        int hovered = (mx >= bx && mx < bx + hover_w);
        int bw = hovered ? hover_w : icon_w;
        if (mx >= bx && mx < bx + bw) {
            if (pressed) {
                if (w->minimized) { w->minimized = 0; }
                z_push(i);
                g_active = w;
                wm_mark_dirty();
            }
            return 1;
        }
        bx += bw + 4;
        if (bx + icon_w > fb_width() - 80) break;
    }
    return 0;
}

/* 阶段 8.12: 壁纸整屏覆盖时免清屏 —— 清屏 3MB memset 是纯冗余
 * (壁纸窗口马上把每个像素整屏覆盖); 仅无壁纸时才需要清出底色。 */
static int wallpaper_covers_screen(void) {
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *w = &g_windows[i];
        if (!w->visible || w->dead || w->minimized || w->layer != 1) continue;
        if (w->w == fb_width() && w->h == fb_height()) return 1;
    }
    return 0;
}

/* ============================================================
 * 12-12 X11 三件套: Save-Under 软件光标层 + 锁屏动画条带
 * (DAMAGE 脏矩形在 fb.c; 旧"整屏渲染+fb_flip+光标直写"模型弃用)
 * ============================================================ */
static u32 g_cur_bg2[32 * 32];           /* 光标 Save-Under 缓存 (miDC 式) */
static int g_cur_px = -1, g_cur_py = -1; /* 已画光标位置 (-1=隐藏/未画) */

static void cursor_layer_hide(void) {
    if (g_cur_px < 0) return;
    fb_set_target(0);                    /* 光标层恒直写真屏; 离屏里永远没有光标 */
    fb_restore_rect(g_cur_px, g_cur_py, 32, 32, g_cur_bg2);
    fb_present();                        /* virtio: 直写上屏 (GOP no-op) */
    g_cur_px = -1; g_cur_py = -1;
}

static void cursor_layer_show(int mx, int my) {
    cursor_layer_hide();                 /* 纯移动: 先恢复旧位 (Save-Under) */
    fb_set_target(0);
    fb_save_rect(mx, my, 32, 32, g_cur_bg2);
    /* 10-17 拖影修复延续: 箭头描边含 -1 offs, 绘制 +2 进 save 安全区 */
    if (wm_mouse_on_grip()) fb_draw_cursor_nwse(mx + 2, my + 2, 0xFFFFFF);
    else                    fb_draw_cursor_arrow(mx + 2, my + 2, 0xFFFFFF);
    fb_present();
    g_cur_px = mx; g_cur_py = my;
}

/* ---- 锁屏动画条带: 时钟带 + 呼吸提示带 (干净壁纸底图一次性保存) ---- */
#define LCLK_W  420
#define LCLK_H  116
#define LCLK_Y  172                        /* 时钟 y=h/2-200=184, 上探阴影余量 */
#define LCLK_X() (fb_width() / 2 - LCLK_W / 2)
#define LHINT_W 340
#define LHINT_H 30
#define LHINT_Y (fb_height() / 2 + 112)    /* 提示 y=h/2+120, 上探余量 */
#define LHINT_X() (fb_width() / 2 - LHINT_W / 2)
static u32 g_lclk_bg[LCLK_W * LCLK_H];     /* ~190KB 静态 (条带底图) */
static u32 g_lhint_bg[LHINT_W * LHINT_H];  /* ~41KB */
static int g_lock_strp_ok = 0;

static void lock_hint_draw(void) {
    u64 t = proc_tick_total() % 200;               /* 2s 呼吸三角波 */
    int ph = (int)(t < 100 ? t : 200 - t);
    int f = 120 + ph * 96 / 100;
    int r = 0xB8 * f / 100; if (r > 255) r = 255;
    int g = 0xCC * f / 100; if (g > 255) g = 255;
    int b = 0xE8 * f / 100; if (b > 255) b = 255;
    font_draw_text_shadow(fb_width() / 2 - 150, fb_height() / 2 + 120,
                          "▲ 按住鼠标向上滑 · 或按任意键 ▲",
                          ((u32)r << 16) | ((u32)g << 8) | (u32)b,
                          0x000000, 16);
}

/* 锁屏整帧 (进入/全脏): 壁纸 + 条带底图保存 + 全部元素 */
static void lock_full_render(void) {
    fb_set_target(fb_offscreen());
    wp_blit();
    fb_save_rect(LCLK_X(), LCLK_Y, LCLK_W, LCLK_H, g_lclk_bg);   /* 干净壁纸条 */
    fb_save_rect(LHINT_X(), LHINT_Y, LHINT_W, LHINT_H, g_lhint_bg);
    g_lock_strp_ok = 1;
    wp_draw_clock();
    lock_hint_draw();
    font_draw_text_shadow(fb_width() / 2 - 60, fb_height() / 2 - 90,
                          "NDNUTO", 0xF2F6FA, 0x000000, 32);
    fb_set_target(0);
    fb_damage_all();
}

/* 锁屏动画步 (25Hz): 只在两条带内 恢复底→重画→脏条带 (不碰整屏) */
static void lock_anim_step(void) {
    if (!g_lock_strp_ok) { lock_full_render(); return; }
    fb_set_target(fb_offscreen());
    fb_restore_rect(LCLK_X(), LCLK_Y, LCLK_W, LCLK_H, g_lclk_bg);
    fb_restore_rect(LHINT_X(), LHINT_Y, LHINT_W, LHINT_H, g_lhint_bg);
    wp_draw_clock();
    lock_hint_draw();
    fb_set_target(0);
    fb_damage_add(LCLK_X(), LCLK_Y, LCLK_W, LCLK_H);
    fb_damage_add(LHINT_X(), LHINT_Y, LHINT_W, LHINT_H);
}

/* ---- 12-MT: 锁屏渲染线程 (第一个内核线程) ----
 * 由 kthread 基础设施每 4 tick (25Hz) 调一次; 到期时若处于锁屏态
 * 就跑一步条带动画。此前这段驱动挤在 wm_sys_poll 的进程轮询路径里,
 * qithon 全速空转时每轮都做 tick 判定; 独立线程化后进程怎么转都不
 * 影响动画节拍 (渲染线程化第一步实证)。 */
void wm_lockscreen_thread(void *arg) {
    (void)arg;
    if (g_secure_mode && wm_secure_owner_windowless())
        lock_anim_step();
    /* 顺手提交: 光标与脏区 (锁屏下高优) */
    if (fb_damage_active() && g_cur_px >= 0 &&
        fb_damage_hits(g_cur_px, g_cur_py, 32, 32)) {
        cursor_layer_hide();
        fb_damage_blit();
        cursor_layer_show(g_mouse_x, g_mouse_y);
    } else if (fb_damage_active()) {
        fb_damage_blit();
    }
}

long wm_sys_poll(long pid) {
    /* 1. 泵输入 (IRQ 模式下为 no-op, 事件已由中断入队) */
    ps2_poll();
    /* 12-12c 掉帧观测: 本函数全耗时 (含渲染+blit), 每 100 次调用打一条
     * (破案后撤; tick 10ms/单位, 差值即耗时档位) */
    static u64 perf_acc = 0;
    static int perf_cnt = 0;
    u64 perf_t0 = proc_tick_total();

    /* 阶段 8.8: 焦点输入框先吃键盘 (字符/退格; 剩余键 push_back 给用户态) */
    wm_poll_key_input(pid);

    /* 2. 鼠标事件交给 WM (与 gui_main 相同的鼠标层顺序:
     *    擦旧箭头 -> 需要时整体重绘 -> 存新背景 -> 画新箭头) */
    static int prev_btn = 0;
    static int cmx = -1, cmy = -1;      /* 已画箭头位置 */
    static u32 cursor_bg[32 * 32];
    int mx = g_mouse_x, my = g_mouse_y;
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (mx >= fb_width())  mx = fb_width() - 1;
    if (my >= fb_height()) my = fb_height() - 1;
    int btn = g_mouse_buttons;
    int moved = (mx != cmx || my != cmy);
    if (btn != prev_btn) g_dirty = 1;          /* 按下高亮变化 */
    /* 阶段 8: 状态栏时钟每秒走一格 -> 自动标脏 */
    static u64 last_sec_tick = 0;
    u64 now_tick = proc_tick_total();
    if (now_tick - last_sec_tick >= 100) {
        last_sec_tick = now_tick;
        /* 10-31k: 安全模式不画任务栏, 时钟脏无意义 —— 原来每秒强刷一次全屏
         * = 登录界面光标被 flip 抹掉重画, 每秒闪一下 (用户实报"偶尔闪烁") */
        if (!g_secure_mode) g_dirty = 1;
    }
    /* 12-12 动画驱动 (条带制): 锁屏呼吸/时钟只重绘条带, 不再整屏脏风暴 */
    static u64 last_lock_anim = 0;
    int lock_anim_due = 0;
    if (g_secure_mode && wm_secure_owner_windowless() &&
        now_tick - last_lock_anim >= 4) {          /* 25Hz */
        last_lock_anim = now_tick;
        lock_anim_due = 1;
    }
    /* 10-31k: 系统菜单滑入动画期间 (~70ms) 持续重绘 */
    if (g_sysm_win >= 0 && proc_tick_total() - g_sysm_open_tick < 7) g_dirty = 1;
    /* 10-31k: 开始菜单上滑动画期间 (~90ms) 持续重绘 */
    if (g_start_open && proc_tick_total() - g_start_open_tick < 9) g_dirty = 1;
    wm_handle_mouse(mx, my, btn, prev_btn);
    prev_btn = btn;
    if (g_active && g_active->dragging) g_dirty = 1;   /* 拖动中窗口在动 */
    if (!g_secure_mode) startmenu_hover_check();  /* 9a: 悬停自动开 (安全模式下禁) */

    if (moved || g_dirty || g_kb_dirty_win >= 0 || lock_anim_due) {
        /* ============================================================
         * 12-12 X11 三件套合成器 (DAMAGE + Composite + Save-Under):
         * 场景一律画离屏并标脏矩形; fb_damage_blit 是唯一提交者, 只拷脏区;
         * 光标为独立 Save-Under 层, 仅当脏区与光标求交才隐→拷→回 —— 平时
         * 光标像素从不被整屏 flip 抹掉 = 永不闪烁; 无变化则零拷贝零重绘。
         * (旧"整屏渲染+fb_flip+每轮安全模式全渲染" = 闪烁/掉帧双根因, 弃) */
        int hw_cur = virtio_gpu_hw_cursor_active();
        if (fb_can_flip()) {
            /* 1. 场景 -> 离屏 (只标脏, 不再 fb_flip 整屏拷) */
            if (g_dirty) {
                g_dirty = 0;
                g_kb_dirty_win = -1;
                fb_set_target(fb_offscreen());
                if (g_secure_mode) {
                    /* 8.23d 安全模式: 仅属主窗口; 任务栏/浮层/其他窗口全不画
                     * 10-17 两态分流: 锁屏态=壁纸+时钟+提示 / 有窗口态=暗底 */
                    if (wm_secure_owner_windowless()) {
                        lock_full_render();          /* 内部自管 target + damage */
                    } else {
                        fb_clear(0x181828);          /* 登录/UAC 暗蓝黑底 */
                        for (int i = 0; i < g_win_count; i++) {
                            wm_window_t *w = &g_windows[i];
                            if (!w->visible || w->dead || w->minimized) continue;
                            if (w->owner_pid != g_secure_pid) continue;
                            draw_window(w);
                        }
                        fb_set_target(0);
                        fb_damage_all();
                    }
                } else {
                if (!wallpaper_covers_screen())   /* 8.12: 壁纸铺满时免清屏 */
                    fb_clear(0x2B2B2B);   /* 底色 (桌面窗口未铺满时兑底) */
                wm_render();          /* 窗口 (含桌面背景窗口, 最小化跳过) */
                wm_draw_desktop();    /* 空壳 (顶部状态栏已移除) */
                wm_draw_taskbar();    /* 底部任务栏 (永远置顶) */
                wm_draw_sysmenu();    /* 8.11: 内核系统菜单 (最顶层浮窗) */
                wm_draw_startmenu();   /* 8.15: 开始菜单 (sysmenu 之上) */
                fb_set_target(0);
                fb_damage_all();
                }
            } else if (lock_anim_due) {
                lock_anim_step();                 /* 条带: 时钟 + 呼吸提示 */
            } else if (g_kb_dirty_win >= 0) {
                /* 键盘输入: 只重绘该窗口 (安全模式同样适用 —— 登录输密码
                 * 场景; 旧实现整屏 flip = 打字时闪烁的根源之一) */
                int kbw = g_kb_dirty_win;
                g_kb_dirty_win = -1;
                wm_window_t *kw = &g_windows[kbw];
                fb_set_target(fb_offscreen());
                draw_window(kw);
                fb_set_target(0);
                fb_damage_add(kw->x, kw->y, kw->w, kw->h);
            }
            /* 2. 唯一提交: 光标命中脏区才隐藏, 拷完立即画回 (miDC 求交) */
            if (fb_damage_active()) {
                if (!hw_cur && g_cur_px >= 0 &&
                    fb_damage_hits(g_cur_px, g_cur_py, 32, 32))
                    cursor_layer_hide();
                fb_damage_blit();
            }
            if (hw_cur) {
                virtio_gpu_cursor_update(mx, my, wm_mouse_on_grip());
            } else if (g_cur_px != mx || g_cur_py != my) {
                cursor_layer_show(mx, my);
            } else if (g_cur_px < 0) {
                /* 12-12c: 键盘脏窗 blit 时光标被 hide 后静止不动 —— 原实现
                 * 只在 moved 时重画 = 打字瞬间光标消失 (光标恰在窗口内)。
                 * 位置没变但处于隐藏态: 重新画回。 */
                cursor_layer_show(mx, my);
            }
        } else {
            /* 非双缓冲回退: 原路径 (直写 fb) */
            if (!hw_cur && cmx >= 0 && !g_secure_mode)
                fb_restore_rect(cmx, cmy, 32, 32, cursor_bg);
            /* 10-16: 安全模式(锁屏)删掉"画纯黑块擦箭头" —— 照片壁纸上会留黑块拖尾;
             * 本路径每帧 wp_blit 整屏重绘, 旧箭头直接被覆盖, 无需单独擦。 */
            if (g_dirty || g_secure_mode) {
                g_dirty = 0;
                if (g_secure_mode) {
                    /* 8.23d 安全模式: 仅属主窗口 (回退路径, 无双缓冲)
                     * 10-17: 同主路径两态分流 (锁屏=壁纸+时钟 / 有窗口=暗底) */
                    if (wm_secure_owner_windowless()) {
                        wp_blit();
                        wp_draw_clock();
                    } else {
                        fb_clear(0x181828);
                    }
                    for (int i = 0; i < g_win_count; i++) {
                        wm_window_t *w = &g_windows[i];
                        if (!w->visible || w->dead || w->minimized) continue;
                        if (w->owner_pid != g_secure_pid) continue;
                        draw_window(w);
                    }
                } else {
                if (!wallpaper_covers_screen())
                    fb_clear(0x2B2B2B);
                wm_render();
                wm_draw_desktop();
                wm_draw_taskbar();
                wm_draw_sysmenu();    /* 8.11: 内核系统菜单 */
                wm_draw_startmenu();   /* 8.15: 开始菜单 */
                }
            }
            if (hw_cur) {
                virtio_gpu_cursor_update(mx, my, wm_mouse_on_grip());
            } else {
                fb_save_rect(mx, my, 32, 32, cursor_bg);
                if (wm_mouse_on_grip())         /* 10-17: 同上 +2 平移 */
                    fb_draw_cursor_nwse(mx + 2, my + 2, 0xFFFFFF);
                else
                    fb_draw_cursor_arrow(mx + 2, my + 2, 0xFFFFFF);
            }
        }
        cmx = mx; cmy = my;
    }

    /* 12-12c 掉帧观测: 出口结算 (tick 粒度粗, 用累计; 每 100 次打均值) */
    perf_acc += proc_tick_total() - perf_t0;
    if (++perf_cnt >= 100) {
        printk("[perf] sys_poll x100 耗 %u tick (100ms=10tick)\n",
               (u32)perf_acc);
        perf_acc = 0; perf_cnt = 0;
    }

    /* 3. 交出事件锁存: 点击控件 >0 / 右键 -2 / 空白点击 -3 / 0=无。
     * 阶段 8.2: 事件按属主路由 —— 事件窗口的属主 != 调用者时不消费不返回,
     * 留在锁存器等属主进程自己的 poll (多应用共存, 各拿各的输入)。
     * 命中窗口外 (无属主) 的空白/右键谁也拿不到 -> 丢弃防锁存器卡死。 */
    int v = g_click_ctrl;
    if (v) {
        int widx = (v - 1) / WM_MAX_CTRLS;
        if (widx < 0 || widx >= g_win_count ||
            g_windows[widx].owner_pid != pid) return 0;
        g_click_ctrl = 0;
        return v;   /* 信息留在 g_ev_win/x/y, native (SYS_ev_info) 随后读 */
    }
    if (g_ev_kind) {
        int w = g_ev_win;
        if (w < 0) { g_ev_kind = 0; return 0; }
        if (w >= g_win_count || g_windows[w].owner_pid != pid) return 0;
        int k = g_ev_kind;
        g_ev_kind = 0;
        return -k;
    }
    /* 阶段 8.5: 调用者已无可见窗口 (主窗口被 ✕ 关闭) -> 报 -4 让 qithon 退出。
     * 桌面背景窗口(plain)仍 visible 不受影响; 阶段 8.10: 最小化窗口算活着
     * (任务栏按钮在, 可还原) —— 之前把 minimized 也当"无窗口"误报 -4,
     * 导致应用一最小化就被 qithon 自动退出 (窗口/按钮全部消失)。 */
    int has_visible = 0;
    for (int i = 0; i < g_win_count; i++) {
        wm_window_t *w = &g_windows[i];
        if (w->dead || !w->visible) continue;   /* minimized 算活着 (bug 1) */
        if (w->owner_pid == pid) { has_visible = 1; break; }
    }
    if (!has_visible) return -4;
    return 0;
}
