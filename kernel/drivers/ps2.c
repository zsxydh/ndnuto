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
 * GRND Kernel - PS/2 键盘 / 鼠标驱动 (轮询模式)
 *
 * 设计: 屏蔽 PIC (0x21/0xA1 写 0xFF), 不依赖中断; 在主循环中
 * 不断查询 8042 状态端口 (0x64) 与数据端口 (0x60)。UEFI 退出后
 * UEFI 输入失效, 内核必须自己用 8042 读取键鼠。键盘走 Scan Code
 * Set 1 (控制器翻译开启时输出), 鼠标为标准 3 字节包。
 *
 * 键盘事件模型: 可打印字符/控制键以结构化事件入环形队列
 * (ps2_event_t), 供 UI 层实现光标/选区/快捷键等编辑功能;
 * 鼠标坐标与按键为全局量, 由主循环每轮比较消费。
 * ============================================================ */
#include "ps2.h"
#include "../lib/print.h"

/* ---------------- 端口与 IO ---------------- */
#define PS2_DATA 0x60
#define PS2_STAT 0x64
#define PS2_CMD  0x64

static inline u8 inb(u16 p) {
    u8 v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}
static inline void outb(u16 p, u8 v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(p));
}
static inline void io_delay(void) {
    __asm__ volatile ("nop; nop; nop; nop; nop; nop; nop; nop");
}

/* 等待输入缓冲空 (可写命令/数据) */
static int wait_write(void) {
    for (int i = 0; i < 100000; i++) {
        if (!(inb(PS2_STAT) & 0x02)) return 1;
        io_delay();
    }
    return 0;
}
/* 等待输出缓冲满 (有数据可读) */
static int wait_read(void) {
    for (int i = 0; i < 100000; i++) {
        if (inb(PS2_STAT) & 0x01) return 1;
        io_delay();
    }
    return 0;
}
static void ps2_cmd(u8 c) { if (wait_write()) outb(PS2_CMD, c); }
static void ps2_data(u8 d) { if (wait_write()) outb(PS2_DATA, d); }
static u8 ps2_recv(void) { if (wait_read()) return inb(PS2_DATA); return 0; }

/* ---------------- 全局状态 ---------------- */
volatile int g_mouse_x = 0;
volatile int g_mouse_y = 0;
int g_mouse_buttons = 0;

/* 键盘修饰键状态 */
static int kbd_shift = 0;
static int kbd_ctrl  = 0;
static int kbd_break = 0;     /* 下一个是断码 (Set2 兼容) */
static int kbd_ext   = 0;     /* 下一个是 0xE0 扩展 */
/* 鼠标包组装 */
static u8  mbuf[3];
static int mcount = 0;
/* 阶段 3: IRQ 模式标志 (初始化解屏蔽 IRQ1/IRQ12 后置 1, poll 让位) */
static int g_irq_mode = 0;

/* ---------------- 事件队列 (单生产者单消费者, 无 IRQ 安全) ---- */
#define PS2_EVQ_SIZE 64
static ps2_event_t evq[PS2_EVQ_SIZE];
static int evq_head = 0;      /* 消费者读位置 */
static int evq_tail = 0;      /* 生产者写位置 */

int ps2_pop_event(ps2_event_t *out) {
    if (evq_head == evq_tail) return 0;
    *out = evq[evq_head];
    evq_head = (evq_head + 1) % PS2_EVQ_SIZE;
    return 1;
}

/* 阶段 8.8: 塞回队头 (焦点输入框不吃的事件还给用户态 取按键) */
int ps2_push_back(const ps2_event_t *ev) {
    int h = (evq_head - 1 + PS2_EVQ_SIZE) % PS2_EVQ_SIZE;
    if (h == evq_tail) return 0;              /* 队列满 */
    evq[h] = *ev;
    evq_head = h;
    return 1;
}

static void evq_push(u8 type, char ch, u8 key) {
    int n = (evq_tail + 1) % PS2_EVQ_SIZE;
    if (n == evq_head) {
        /* 12-13c: 队列满丢最旧 (而非丢新) —— 用户实测"长按后键盘永久沉寂"
         * 的根因: 长按自动重复灌满 64 格, 消费端回填 break 事件塞不进,
         * 旧实现丢新事件 → 后续按键全灭。丢最旧保最新: 至少最新交互活着,
         * 队列永远不满死。(中断已关 + head 只有消费者动, 无竞态。) */
        evq_head = (evq_head + 1) % PS2_EVQ_SIZE;
        n = (evq_tail + 1) % PS2_EVQ_SIZE;
        if (n == evq_head) return;          /* size==1 极端防御 */
    }
    evq[evq_tail].type  = type;
    evq[evq_tail].ch    = ch;
    evq[evq_tail].key   = key;
    evq[evq_tail].ctrl  = (u8)kbd_ctrl;
    evq[evq_tail].shift = (u8)kbd_shift;
    evq_tail = n;
}

/* ---------------- 扫描码 -> 字符 (US 布局, Set1) ---------------- */
static const char kbd_base[0x3C] = {
    [0x02]='1',[0x03]='2',[0x04]='3',[0x05]='4',[0x06]='5',[0x07]='6',
    [0x08]='7',[0x09]='8',[0x0A]='9',[0x0B]='0',[0x0C]='-',[0x0D]='=',
    [0x0E]=0,
    [0x10]='q',[0x11]='w',[0x12]='e',[0x13]='r',[0x14]='t',[0x15]='y',
    [0x16]='u',[0x17]='i',[0x18]='o',[0x19]='p',[0x1A]='[',[0x1B]=']',
    [0x1E]='a',[0x1F]='s',[0x20]='d',[0x21]='f',[0x22]='g',[0x23]='h',
    [0x24]='j',[0x25]='k',[0x26]='l',[0x27]=';',[0x28]='\'',[0x29]='`',
    [0x2B]='\\',
    [0x2C]='z',[0x2D]='x',[0x2E]='c',[0x2F]='v',[0x30]='b',[0x31]='n',
    [0x32]='m',[0x33]=',',[0x34]='.',[0x35]='/',[0x39]=' ',
};
static const char kbd_shifted[0x3C] = {
    [0x02]='!',[0x03]='@',[0x04]='#',[0x05]='$',[0x06]='%',[0x07]='^',
    [0x08]='&',[0x09]='*',[0x0A]='(',[0x0B]=')',[0x0C]='_',[0x0D]='+',
    [0x0E]=0,
    [0x10]='Q',[0x11]='W',[0x12]='E',[0x13]='R',[0x14]='T',[0x15]='Y',
    [0x16]='U',[0x17]='I',[0x18]='O',[0x19]='P',[0x1A]='{',[0x1B]='}',
    [0x1E]='A',[0x1F]='S',[0x20]='D',[0x21]='F',[0x22]='G',[0x23]='H',
    [0x24]='J',[0x25]='K',[0x26]='L',[0x27]=':',[0x28]='"',[0x29]='~',
    [0x2B]='|',
    [0x2C]='Z',[0x2D]='X',[0x2E]='C',[0x2F]='V',[0x30]='B',[0x31]='N',
    [0x32]='M',[0x33]='<',[0x34]='>',[0x35]='?',[0x39]=' ',
};

static int keycode_to_char(u8 sc) {
    if (sc >= 0x3C) return -1;          /* 越界防御: 未知码不查表 */
    char c = kbd_shift ? kbd_shifted[sc] : kbd_base[sc];
    if (c == 0) return -1;
    return (int)(u8)c;
}

/* ---------------- 键盘字节处理 ----------------
 * VMware 8042 翻译开启时输出 Scan Code Set 1:
 *   make = 0xNN, break = 0xNN | 0x80 (无前缀);
 *   扩展键前缀 0xE0, 断码 = 0xE0 0x80|0xNN。
 * (Set2 的 0xF0 断码前缀保留兼容, 本机不会出现) */
static void kbd_byte(u8 d) {
    if (d == 0xE0) { kbd_ext = 1; return; }   /* 扩展键前缀 */
    if (d == 0xE1) { kbd_ext = 1; return; }   /* 暂停键前缀 (多字节, 忽略) */
    if (d == 0xF0) { kbd_break = 1; return; } /* Set2 断码前缀 (兼容) */
    if (d == 0x00 || d == 0xFF) return;        /* 错误/空 */

    /* Set1 断码: bit7=1, 剥掉后走 make 索引 */
    int is_break = kbd_break; kbd_break = 0;
    if (d & 0x80) { is_break = 1; d &= 0x7F; }

    int is_ext   = kbd_ext;   kbd_ext   = 0;

    /* Ctrl 状态: 左 0x1D / 右 E0 1D, make/break 都要处理 */
    if (d == 0x1D) { kbd_ctrl = !is_break; return; }

    /* Shift 状态: 左 0x2A / 右 0x36 (非扩展) */
    if (!is_ext && (d == 0x2A || d == 0x36)) {
        kbd_shift = !is_break;
        return;
    }

    /* 仅处理"按下"事件; 松开不产生输入 */
    if (is_break) return;

    if (is_ext) {
        /* 扩展键: 方向/Home/End/Delete (Set1 E0 序列第二字节) */
        switch (d) {
            case 0x4B: evq_push(PS2_EV_KEY, 0, PS2_KEY_LEFT);   return;
            case 0x4D: evq_push(PS2_EV_KEY, 0, PS2_KEY_RIGHT);  return;
            case 0x47: evq_push(PS2_EV_KEY, 0, PS2_KEY_HOME);   return;
            case 0x4F: evq_push(PS2_EV_KEY, 0, PS2_KEY_END);    return;
            case 0x52: evq_push(PS2_EV_KEY, 0, PS2_KEY_DELETE); return;
            case 0x48: evq_push(PS2_EV_KEY, 0, PS2_KEY_UP);     return;
            case 0x50: evq_push(PS2_EV_KEY, 0, PS2_KEY_DOWN);   return;
            case 0x1C: evq_push(PS2_EV_KEY, 0, PS2_KEY_ENTER);  return;  /* E0 1C 小键盘回车 */
        }
        return;
    }

    /* Backspace (0x0E): 控制键事件, UI 统一处理选区删除 */
    if (d == 0x0E) { evq_push(PS2_EV_KEY, 0, PS2_KEY_BACKSPACE); return; }
    /* 阶段 8.12 修正: Enter/Esc 必须用 Set1 码 (0x1C / 0x01) —— 8042 翻译
     * 模式下 VMware 实际输出 Set1 (见文件头注释), 原表里的 0x5A/0x76 是
     * Set2 码从未命中 —— 回车/ESC 一直是死键 (终端回车按不了的根因)。
     * Set2 码保留兼容万一某机不翻译; F5 的 0x3F 本就是 Set1 码, 正常。 */
    if (d == 0x1C || d == 0x5A) { evq_push(PS2_EV_KEY, 0, PS2_KEY_ENTER); return; }
    if (d == 0x01 || d == 0x76) { evq_push(PS2_EV_KEY, 0, PS2_KEY_ESC);   return; }
    if (d == 0x3F) { evq_push(PS2_EV_KEY, 0, PS2_KEY_F5);     return; }

    /* 可打印字符 -> CHAR 事件 (带 ctrl/shift 状态, UI 判 Ctrl+A 等) */
    int ch = keycode_to_char(d);
    if (ch >= 0x20 && ch < 0x7F)
        evq_push(PS2_EV_CHAR, (char)ch, 0);
}

/* ---------------- 鼠标字节处理 (3 字节包) ----------------
 * 包首同步: 标准包 byte0 恒定位 bit3=1; 若流错位, 丢弃
 * 到出现合法包首为止, 防止坐标永久错乱 (掉帧/乱跳的根源) */
static void mouse_byte(u8 d) {
    if (mcount == 0) {
        if (d == 0xFA) return;          /* 初始化 ACK 混入, 吞掉 */
        if (!(d & 0x08)) return;        /* 错位字节: 丢弃重同步 */
    }
    mbuf[mcount++] = d;
    if (mcount < 3) return;
    mcount = 0;

    /* 溢出标志位置位时包不可信, 整包丢弃 */
    if (mbuf[0] & 0xC0) return;

    int dx = (signed char)mbuf[1];
    int dy = (signed char)mbuf[2];
    g_mouse_buttons = mbuf[0] & 0x03;

    g_mouse_x += dx;
    g_mouse_y -= dy;
    if (g_mouse_x < 0) g_mouse_x = 0;
    if (g_mouse_y < 0) g_mouse_y = 0;
    /* 上界在 poll 后由 fb 尺寸裁剪 (此处不知尺寸) */
}

/* ---------------- 初始化 ---------------- */
void ps2_init(void) {
    printk("[ps2] remap PIC + init 8042 (IRQ1 keyboard, IRQ12 mouse)...\n");

    /* 0) PIC 重映射: BIOS 默认向量基 0x08/0x70 (实模式), 会被 CPU 当
     *    异常/复用向量打; 重映射到 0x20-0x2F 与 IDT 32-47 对齐。 */
    outb(0x20, 0x11);   /* ICW1: 级联, 边缘触发, 需 ICW4 */
    outb(0x21, 0x20);   /* ICW2: 主片基向量 0x20 */
    outb(0x21, 0x04);   /* ICW3: 主片 IRQ2 接从片 */
    outb(0x21, 0x01);   /* ICW4: 8086 模式 */
    io_delay();
    outb(0xA0, 0x11);
    outb(0xA1, 0x28);   /* 从片基向量 0x28 */
    outb(0xA1, 0x02);   /* ICW3: 从片接主片 IRQ2 */
    outb(0xA1, 0x01);
    /* 先全屏蔽, 键鼠初始化完成后再解屏蔽 IRQ1/IRQ2/IRQ12 */
    outb(0x21, 0xFF);
    outb(0xA1, 0xFF);

    /* 1) 关闭键鼠设备, 清空输出缓冲 */
    ps2_cmd(0xAD);   /* disable keyboard */
    ps2_cmd(0xA7);   /* disable mouse */
    while (inb(PS2_STAT) & 0x01) inb(PS2_DATA);

    /* 3) 读配置字节, 写回 (确保翻译开启/维持原状) */
    ps2_cmd(0x20);
    u8 cfg = ps2_recv();
    ps2_cmd(0x60);
    ps2_data(cfg);

    /* 4) 重新启用键盘 */
    ps2_cmd(0xAE);

    /* 5) 重新启用鼠标并开启数据上报 */
    ps2_cmd(0xA8);
    ps2_cmd(0xD4); ps2_data(0xF6);   /* 鼠标: 默认设置 */
    (void)ps2_recv();                 /* 吞掉 ACK */
    ps2_cmd(0xD4); ps2_data(0xF4);   /* 鼠标: 开启数据上报 */
    (void)ps2_recv();                 /* 吞掉 ACK */

    /* 6) 配置 PIT (8253 通道 0, 模式 3 方波, ~100Hz) + 解屏蔽 IRQ0/1/2/12 */
    {
        u32 pit_div = 1193182 / 100;    /* 100 Hz */
        outb(0x43, 0x36);               /* 通道 0, 先低后高, 模式 3, 二进制 */
        outb(0x40, (u8)(pit_div & 0xFF));
        outb(0x40, (u8)((pit_div >> 8) & 0xFF));
    }
    {
        u8 imr = inb(0x21);
        outb(0x21, (u8)(imr & ~0x07));          /* bit0=IRQ0(PIT), bit1=IRQ1(kb), bit2=IRQ2(级联) */
        imr = inb(0xA1);
        outb(0xA1, (u8)(imr & ~0x10));         /* 从片 bit4=IRQ12(mouse) */
        g_irq_mode = 1;
        __asm__ volatile ("sti");               /* 开中断 (rflags.IF) */
    }

    printk("[ps2] init done (IRQ mode: IRQ1 kb + IRQ12 mouse enabled)\n");
}

/* ---------------- 阶段 3: IRQ 回调 (isr.c 调用, 中断上下文) ---------------- */
void ps2_irq_keyboard(void) {
    if (!(inb(PS2_STAT) & 0x01)) return;      /* 无数据 (spurious) */
    kbd_byte(inb(PS2_DATA));                    /* 字节 -> 事件入队 */
}

void ps2_irq_mouse(void) {
    if (!(inb(PS2_STAT) & 0x01)) return;
    mouse_byte(inb(PS2_DATA));                  /* 字节 -> 3字节包组装 */
}

int ps2_irq_enabled(void) {
    return g_irq_mode;
}

/* ---------------- 主循环轮询 ----------------
 * IRQ 模式下读硬件由 IRQ1/IRQ12 处理, poll 退化为 no-op
 * (保留接口: GUI 主循环仍每帧调用; 万一 IRQ 被屏蔽可启用轮询兼容路径) */
void ps2_poll(void) {
    if (g_irq_mode) return;                     /* IRQ 已接管 */
    /* 只要有数据就取干净 (非阻塞) -- 轮询兼容模式 */
    while (inb(PS2_STAT) & 0x01) {
        u8 st = inb(PS2_STAT);
        u8 d  = inb(PS2_DATA);
        if (st & 0x20) mouse_byte(d);   /* AUX=1 => 鼠标 */
        else            kbd_byte(d);    /* 否则键盘 */
    }
}
