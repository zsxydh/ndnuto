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

#ifndef KERNEL_WM_H
#define KERNEL_WM_H

#include "../../include/handoff.h"

/* ---- 窗口管理器 (WM)  [阶段 4] ----
 * 雏形窗口管理器: 窗口 + 按钮/标签控件 + 鼠标事件分发。
 * 基于现有 fb.c 绘制原语; 单层渲染 (无双缓冲, 后续可加)。
 * 鼠标事件来自 ps2 驱动的全局坐标/按键状态。 */

/* ---- 控件类型 ---- */
typedef enum {
    WM_CTRL_NONE = 0,
    WM_CTRL_LABEL,     /* 标签: 只显示文字 */
    WM_CTRL_BUTTON,    /* 按钮: 可点击, 有边框 */
    WM_CTRL_MENU,      /* 阶段 8.2: 菜单项: 无边框/左对齐/按下高亮 (右键菜单用) */
    WM_CTRL_ICON,      /* 阶段 8.2: 桌面图标: 色块缩略图 + 下方文字, 可点击/可选中 */
    WM_CTRL_INPUT,     /* 阶段 8.8: 输入框 (.jui): 点击获焦点, 焦点自动吃键盘 */
    WM_CTRL_IMAGE,     /* 阶段 8.8: 图片 (.jui): RLE 解码后像素池 blit, A=0 透明 */
    WM_CTRL_VSCROLL,   /* 8.15: 垂直滚动条: 点击箭头/槽滚动, 值经 syscall 读写 */
} wm_ctrl_type;

/* ---- 控件 ---- */
typedef struct wm_ctrl {
    wm_ctrl_type  type;
    int  x, y, w, h;          /* 相对窗口客户区 */
    const char *text;         /* UTF-8 字节 (阶段 7 起) */
    int  px;                  /* 字号 (0=默认); 阶段 7 字体引擎用 */
    int  clicked;             /* 按钮被按下 (WM 每帧清, 事件处理检查) */
    u32  color;               /* 阶段 8.2: 图标色块颜色 */
    int  img_slot;            /* 阶段 8.8: 图片池槽号 (WM_CTRL_IMAGE) */
    int  img_w, img_h;        /* 阶段 8.8: 图片像素尺寸 */
    int  value, vmax;         /* 8.15: 滚动条当前值/最大值 (0..vmax) */
    int  radius;              /* 9a (8.23): 圆角半径 (0=直角; .jui radius=N / ctrl_radius) */
    void (*on_click)(struct wm_ctrl *self);   /* 按钮回调 */
} wm_ctrl_t;

/* ---- 窗口 ---- */
#define WM_MAX_WINDOWS 8
#define WM_MAX_CTRLS 16
#define WM_TITLE_H   32    /* 标题栏高度 (阶段 7: 24->32 配 20px 字体) */
#define WM_DEFAULT_PX 20   /* 默认字号 (px) */
#define WM_MIN_W     240   /* 阶段 8.10: 角落缩放最小尺寸 */
#define WM_MIN_H     160

/* 阶段 8.8: 全局字号缩放 (设置应用改; 所有新控件用此值) */
void wm_set_default_px(int px);
int  wm_get_default_px(void);

/* 阶段 8.8: 设窗口层级 (0=普通 1=壁纸置底 2=图标置顶) */
void wm_set_layer(int win_idx, int layer);

/* 9a (8.23): 控件几何/圆角 (SYS 73/75/76 -> qithon 取控件位置/移动控件/.jui radius) */
int  wm_ctrl_radius(int ctrl_id, int r);          /* 0=成功 -1=无此控件 */
long wm_ctrl_get_pos(int ctrl_id);                 /* x | y<<12; 越界 -1 */
int  wm_ctrl_set_pos(int ctrl_id, int x, int y);  /* 0=成功 */

/* 8.23d: 安全模式 (UAC/锁屏共用): on=全屏纯黑+任务栏隐藏+仅属主窗口可操作;
 * off=一切复原。属主=发起进程。wm_mouse_pos() -> x|y<<12 (锁屏划动检测) */
int  wm_secure_mode(int on, int owner_pid);
int  wm_secure_active(void);
int  wm_secure_owner_windowless(void);   /* 10-17: 无窗口锁屏态(yield渲染钩子专用) */
int  wm_feed_key_input(long pid, const void *ev); /* 12-13g: sys侧直喂焦点输入框(1=已吃) */
int  wm_secure_restore_minimized(void);  /* 10-31f: 锁屏态唤醒(还原属主最小化窗口, 点击/键盘共用) */
void wm_lockscreen_thread(void *arg);   /* 12-MT: 锁屏渲染线程 (kthread 用户) */
long wm_mouse_pos(void);
void wm_mouse_warp(int x, int y);      /* 10-31i: 光标归中 (锁屏手势解锁后) */

typedef struct {
    int  x, y, w, h;          /* 窗口外框 (含标题栏) */
    const char *title;        /* 标题栏文字 (UTF-8) */
    int  visible;
    int  dead;                /* 阶段 8: 槽已随属主进程退出废弃, 可复用 */
    int  plain;               /* 阶段 8: 无框窗口 (空标题): 无标题栏/边框, 整窗即客户区 */
    int  layer;               /* 阶段 8.8: 0=普通 1=壁纸(永久置底) 2=图标层(永远在应用之上) */
    int  owner_pid;           /* 阶段 8: 属主进程 pid (0=内核); 退出时收尸其窗口 */
    u32  bg_color;            /* 阶段 8: 客户区底色 (win_paint 可改, 桌面背景用) */
    int  dragging;            /* 正在拖动标题栏 */
    int  drag_off_x, drag_off_y;  /* 拖动偏移 */
    int  resizing;            /* 阶段 8.10: 正在拖右下角缩放 */
    int  minimized;           /* 阶段 8.5: 最小化 (不渲染, 任务栏可还原) */
    int  maximized;           /* 阶段 8.5: 最大化 (整屏减任务栏) */
    int  resizable;           /* 8.17: 可拉伸 (1=默认; 0=禁最大化键/右键菜单项/
                               *           右下角缩放/边缘双向箭头) */
    int  prev_x, prev_y, prev_w, prev_h;  /* 最大化前的几何 (还原用) */
    int  ctrl_count;
    wm_ctrl_t ctrls[WM_MAX_CTRLS];
    /* 标题栏保存区 (拖动时保存/恢复背景) */
    u32  *bg_buf;             /* 整窗口背景保存区 (w*h) */
} wm_window_t;

/* ---- 事件 ---- */
typedef struct {
    int mouse_x, mouse_y;
    int mouse_btn;            /* bit0=左键 */
    int prev_btn;             /* 上一帧左键状态 */
} wm_event_t;

/* ---- API ---- */
void wm_init(void);

/* 预定下一个窗口槽序号 (优先复用废弃槽; 满返回 -1)。
 * SYS_win_create 先用它与 wm_create_window 保持同一槽位 → 文本池索引一致 */
int wm_alloc_slot(void);

/* 创建窗口 (居中); 返回窗口指针; 标题为空串 -> 无框窗口 (plain) */
wm_window_t *wm_create_window(const char *title, int w, int h);

/* 往窗口添加控件 (坐标相对客户区左上角); px=字号(0=默认) */
wm_ctrl_t *wm_add_label(wm_window_t *win, int x, int y, const char *text, int px);
wm_ctrl_t *wm_add_button(wm_window_t *win, int x, int y, int w, int h,
                         const char *text, void (*on_click)(wm_ctrl_t *), int px);
/* 阶段 8.2: 菜单项 (无边框/左对齐/按下高亮) 与 桌面图标 (色块+下方文字) */
wm_ctrl_t *wm_add_menuitem(wm_window_t *win, int x, int y, int w,
                           const char *text, int px);
wm_ctrl_t *wm_add_icon(wm_window_t *win, int x, int y, u32 color,
                       const char *text, int px);

/* ---- 阶段 8.8: .jui 控件 ---- */
/* 输入框: 白底黑框; 点击获焦点, 焦点后 wm_sys_poll 自动吃键盘 (字符追加/退格删尾) */
wm_ctrl_t *wm_add_input(wm_window_t *win, int x, int y, int w, int h,
                        const char *text, int px);
/* 图片: 像素拷入内核图片池 (循环复用, ≤128×128); rgba 为 A<<24|B<<16|G<<8|R */
wm_ctrl_t *wm_add_image(wm_window_t *win, int x, int y, int w, int h,
                        const u32 *rgba, int iw, int ih, int px);

/* ---- 8.15: 垂直滚动条 ----
 * x 内核自动贴窗口右缘 (win->w-24); h=轨道高度; vmax=最大值。
 * 点击上/下箭头 ±1, 槽上半/下半 ±3; 点击锁存进 poll 事件流 (同按钮),
 * qithon 绑定回调后重读值重绘列表。拖滑块 v2 再加。 */
wm_ctrl_t *wm_add_vscroll(wm_window_t *win, int y, int h, int vmax);
int  wm_vscroll_get(int ctrl_id);          /* 读当前值 (非滚动条返回 -1) */
void wm_vscroll_set(int ctrl_id, int vmax); /* 设最大值 (当前值同步钒位) */
void wm_vscroll_pos(int ctrl_id, int value); /* 设当前值 (列表重建后恢复位置) */
void wm_set_resizable(int win_idx, int on);   /* 8.17: 设窗口可拉伸 (1/0) */

/* 设/取焦点输入框 (全局 1 基控件号; 0=取消) */
void wm_set_focus_input(int ctrl_id);
int  wm_get_focus_input(void);

/* 焦点输入框吃键盘: wm_sys_poll 每帧调用; 吃掉的更新文本, 不吃的 push_back
 * 返回 1=有更新需重绘 */
int wm_poll_key_input(long pid);

/* 读控件文本 (SYS_win_gettext; 控件号全局 1 基, 越界返回 0) */
const char *wm_ctrl_text(int ctrl_id);

/* 绘制所有可见窗口 */
void wm_render(void);

/* 阶段 6: 调整窗口尺寸 (重新居中, 标记重绘) */
void wm_resize(wm_window_t *win, int w, int h);

/* ---- 阶段 6: syscall GUI 支撑 ---- */
/* 标记需要重绘 (窗口移动/控件状态/文本变化) */
void wm_mark_dirty(void);

/* 按序号取窗口 (0 基); 越界返回 0 */
wm_window_t *wm_win(int idx);

/* 取窗口序号 (0 基) */
int wm_win_index(wm_window_t *w);

/* 画桌面底色 + 顶部状态栏 (ASCII 标题 + 时钟; 重绘时最后画 = 永远置顶) */
void wm_draw_desktop(void);

/* 阶段 8: 关闭某属主进程的全部窗口 (进程退出收尸) */
void wm_close_owner_windows(int pid);

/* 阶段 8.1: 关闭单个窗口 (SYS_win_close, 右键菜单消亡; 死槽可复用) */
void wm_close_window(wm_window_t *w);

/* 阶段 8.1: 最近一次右键/空白点击事件信息 (SYS_ev_info 用):
 * 返回 win(8b, 1基窗口号, 0=无) | x(12b)<<8 | y(12b)<<20 */
long wm_ev_info(void);

/* 阶段 8.2: 选中/取消选中某控件 (单击选中高亮; 0=全部取消) */
void wm_select_ctrl(int ctrl_id);

/* 阶段 8.5: 窗口三键操作 (由 wm_handle_mouse 标题栏命中调用) */
void wm_minimize(wm_window_t *w);
void wm_maximize(wm_window_t *w);   /* 再调一次还原 */
void wm_restore(wm_window_t *w);   /* 从最大化还原 */

/* 阶段 8: 整窗涂色 (桌面背景) */
void wm_paint_window(wm_window_t *win, u32 rgb);

/* 供 SYS_win_poll: 泵输入事件 -> WM 处理 -> 脏了就重绘桌面+窗口+鼠标,
 * 返回: >0 = 被点击控件 1 基编号 (win_idx*WM_MAX_CTRLS + ctrl_idx + 1);
 *       -2 = 右键按下 (信息经 wm_ev_info 查询);
 *       -3 = 左键空白点击 (无控件命中, 信息同上); 0 = 无事件。
 * 阶段 8.2: 事件按属主路由 —— pid 是调用者; 事件窗口属主不是 pid 时
 * 不消费不返回 (留在锁存器等属主 poll), 多应用共存各拿各的输入。 */
long wm_sys_poll(long pid);

/* 处理鼠标事件 (更新控件状态/拖动/点击) */
void wm_handle_mouse(int mx, int my, int btn, int prev_btn);

/* 阶段 8.11: 键盘焦点属主 —— z 序最顶可见窗口的属主 pid (无窗口返回 -1)。
 * SYS_key_poll 据此路由键盘: 终端/记事本等多应用并存时谁顶置谁拿键 */
long wm_key_focus_pid(void);

/* 阶段 8.14: 鼠标是否悬停在控件内 (SYS_ctrl_hover; 检测按钮语法用)。
 * ctrl_id 是 qithon 全局控件号 (win*16+ctrl+1); 返回 1=在, 0=否 */
int wm_ctrl_hover(int ctrl_id);

#endif
