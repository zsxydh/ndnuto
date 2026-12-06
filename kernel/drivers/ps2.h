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

#ifndef KERNEL_PS2_H
#define KERNEL_PS2_H

#include "../../include/handoff.h"

/* ---- 输入事件模型 ----
 * 驱动不再直接写文本缓冲, 而是产出结构化事件入环形队列,
 * 由 UI 层 (main.c) 消费, 支持光标/选区/快捷键等编辑模型。
 * 鼠标坐标/按键仍是全局量 (轮询模式下每轮整体消费)。 */

typedef enum {
    PS2_EV_NONE = 0,
    PS2_EV_CHAR,      /* 可打印字符: ch (ctrl/shift 状态有效) */
    PS2_EV_KEY,       /* 控制键: key = PS2_KEY_* */
} ps2_event_type;

/* PS2_EV_KEY 的 key 值 */
#define PS2_KEY_BACKSPACE 1
#define PS2_KEY_LEFT      2
#define PS2_KEY_RIGHT     3
#define PS2_KEY_HOME      4
#define PS2_KEY_END       5
#define PS2_KEY_DELETE    6
#define PS2_KEY_F5        7    /* 阶段 8.5: 刷新 */
#define PS2_KEY_UP        8    /* 阶段 8.5: 记事本光标/终端 */
#define PS2_KEY_DOWN      9
#define PS2_KEY_ENTER     10
#define PS2_KEY_ESC       11

typedef struct {
    u8   type;       /* ps2_event_type */
    u8   ctrl;       /* 事件发生时 Ctrl 按住 */
    u8   shift;      /* 事件发生时 Shift 按住 */
    u8   key;        /* PS2_EV_KEY: PS2_KEY_* */
    char ch;         /* PS2_EV_CHAR: 字符 */
} ps2_event_t;

/* 鼠标全局状态 (轮询, 主循环每轮读取比较) */
extern volatile int  g_mouse_x;
extern volatile int  g_mouse_y;
extern int g_mouse_buttons;         /* bit0=左键, bit1=右键 */

void ps2_init(void);                /* 屏蔽 PIC, 初始化 8042 + 鼠标 */
void ps2_poll(void);                /* 主循环调用: 读硬件字节 -> 事件入队 */
int ps2_pop_event(ps2_event_t *out); /* 出队一个键盘事件; 返回 1=有, 0=空 */
int ps2_push_back(const ps2_event_t *ev);  /* 8.8: 塞回队头 (输入框不吃的事件还给用户态) */

/* ---- 阶段 3: IRQ 模式 (由 isr.c 的 IRQ1/IRQ12 处理调用) ---- */
void ps2_irq_keyboard(void);        /* IRQ1: 读键盘字节 -> 事件入队 */
void ps2_irq_mouse(void);           /* IRQ12: 读鼠标包字节 -> 坐标更新 */
int  ps2_irq_enabled(void);         /* IRQ 模式已开启? */

#endif
