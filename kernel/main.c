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
 * GRND Kernel Entry (ring0)
 * Bootloader 通过 RDI 传递 handoff_t* 指针
 * ============================================================ */
#include "../include/handoff.h"
#include "lib/print.h"
#include "lib/string.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/idt.h"
#include "arch/x86_64/isr.h"
#include "arch/x86_64/paging.h"
#include "fb/fb.h"
#include "fb/font.h"   /* 阶段 7: TTF 字体引擎 */
#include "fb/wallpaper.h"  /* 10-16: 开机锁屏 JPEG 壁纸 + 时钟 */
#include "fb/beam_data.h"   /* beam.cur 提取的 I-beam 光标数据 (文本光标) */
#include "drivers/ps2.h"
#include "mm/kheap.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "proc/proc.h"       /* 进程/调度/系统调用 (M2) */
#include "proc/kthread.h"    /* 12-MT: 协作式内核线程 */
#include "wm/wm.h"           /* 窗口管理器 (M4) */
#include "fs/ramfs.h"        /* 内存文件系统 (阶段5地基) */

static handoff_t *g_handoff = 0;
static handoff_t  g_handoff_copy;   /* handoff 安全副本 (BSS):
                                     * 原地址 0x6F000 在 pmm 眼里是"空闲",
                                     * 页表帧分配会覆盖它, 必须拷贝 */

/* ============================================================
 * 输入框编辑器模型: buffer + 插入光标 + 选区 (anchor..cursor)
 *  - Ctrl+A         全选 / 再按取消
 *  - 方向键/Home/End 移动光标; 加 Shift 扩选
 *  - Backspace      删选区 或 光标前字符; Delete 删选区 或 光标处
 *  - 鼠标左键       单击定位光标; 按住拖动选字
 *  - 鼠标悬停输入框 -> beam 文本光标, 框外 -> 箭头
 * ============================================================ */
static char ed_buf[1024];
static int  ed_len    = 0;      /* 已输入长度 */
static int  ed_cursor = 0;      /* 插入点 [0, ed_len] */
static int  ed_anchor = -1;     /* 选区锚点(-1 无选区); 选区 = min/max(anchor, cursor) */
static int  view_start = 0;     /* 视口起始字符序号 (超长左滚) */
static int  max_view = 38;      /* 可见字符数 (输入框宽决定) */
static int  box_x = 20, box_y = 80, box_w = 640, box_h = 48;   /* 输入框矩形 */

static int ed_sel_from(void) { return ed_anchor < 0 ? -1 : (ed_anchor < ed_cursor ? ed_anchor : ed_cursor); }
static int ed_sel_to(void)   { return ed_anchor < 0 ? -1 : (ed_anchor < ed_cursor ? ed_cursor : ed_anchor); }

/* 内核剪贴板 (Ctrl+C/X 写入, Ctrl+V 插入) */
static char ed_clip[1024];
static int  ed_clip_len = 0;

/* 把当前选区内容复制进剪贴板; 无选区返回 0 */
static int ed_sel_copy(void) {
    int a = ed_sel_from(), b = ed_sel_to();
    if (a < 0) return 0;
    int n = b - a;
    if (n >= (int)sizeof(ed_clip)) n = (int)sizeof(ed_clip) - 1;
    for (int i = 0; i < n; i++) ed_clip[i] = ed_buf[a + i];
    ed_clip[n] = 0;
    ed_clip_len = n;
    return 1;
}

/* 删除当前选区 */
static void ed_sel_delete(void) {
    int a = ed_sel_from(), b = ed_sel_to();
    if (a < 0) return;
    int n = b - a;
    for (int i = a; i + n < ed_len; i++) ed_buf[i] = ed_buf[i + n];
    ed_len -= n;
    ed_buf[ed_len] = 0;
    ed_cursor = a;
    ed_anchor = -1;
}

/* 插入字符 (有选区时先删选区, 标准替换行为) */
static void ed_insert(char ch) {
    if (ed_anchor >= 0) ed_sel_delete();
    if (ed_len + 1 >= (int)sizeof(ed_buf)) return;
    for (int i = ed_len; i > ed_cursor; i--) ed_buf[i] = ed_buf[i - 1];
    ed_buf[ed_cursor++] = ch;
    ed_buf[++ed_len] = 0;
}

/* 键盘事件 -> 编辑操作 (Ctrl+A 全选, 方向键/Shift 扩选, Backspace/Delete) */
static void handle_key_event(const ps2_event_t *ev) {
    if (ev->type == PS2_EV_CHAR) {
        if (ev->ctrl) {
            if (ev->ch == 'a' || ev->ch == 'A') {   /* Ctrl+A 全选/取消 */
                if (ed_anchor < 0 && ed_len > 0) { ed_anchor = 0; ed_cursor = ed_len; }
                else ed_anchor = -1;
            }
            else if (ev->ch == 'c' || ev->ch == 'C') {  /* Ctrl+C 复制选区 */
                (void)ed_sel_copy();
            }
            else if (ev->ch == 'x' || ev->ch == 'X') {  /* Ctrl+X 剪切 = 复制+删选区 */
                if (ed_sel_copy()) ed_sel_delete();
            }
            else if (ev->ch == 'v' || ev->ch == 'V') {  /* Ctrl+V 粘贴 (有选区时替换) */
                for (int i = 0; i < ed_clip_len; i++) ed_insert(ed_clip[i]);
            }
            return;
        }
        ed_insert(ev->ch);
        return;
    }
    if (ev->type != PS2_EV_KEY) return;
    switch (ev->key) {
    case PS2_KEY_BACKSPACE:
        if (ed_anchor >= 0) { ed_sel_delete(); }
        else if (ed_cursor > 0) {
            for (int i = ed_cursor - 1; i < ed_len; i++) ed_buf[i] = ed_buf[i + 1];
            ed_len--; ed_buf[ed_len] = 0; ed_cursor--;
        }
        break;
    case PS2_KEY_DELETE:
        if (ed_anchor >= 0) { ed_sel_delete(); }
        else if (ed_cursor < ed_len) {
            for (int i = ed_cursor; i < ed_len; i++) ed_buf[i] = ed_buf[i + 1];
            ed_len--; ed_buf[ed_len] = 0;
        }
        break;
    case PS2_KEY_LEFT:
        if (ev->shift) {
            if (ed_anchor < 0) ed_anchor = ed_cursor;
            if (ed_cursor > 0) ed_cursor--;
        } else {
            ed_anchor = -1;
            if (ed_cursor > 0) ed_cursor--;
        }
        break;
    case PS2_KEY_RIGHT:
        if (ev->shift) {
            if (ed_anchor < 0) ed_anchor = ed_cursor;
            if (ed_cursor < ed_len) ed_cursor++;
        } else {
            ed_anchor = -1;
            if (ed_cursor < ed_len) ed_cursor++;
        }
        break;
    case PS2_KEY_HOME:
        if (ev->shift) { if (ed_anchor < 0) ed_anchor = ed_cursor; }
        else ed_anchor = -1;
        ed_cursor = 0;
        break;
    case PS2_KEY_END:
        if (ev->shift) { if (ed_anchor < 0) ed_anchor = ed_cursor; }
        else ed_anchor = -1;
        ed_cursor = ed_len;
        break;
    }
}

/* 命中测试: 鼠标坐标 -> 字符序号 (含视口换算); 不在文字行返回 -1 */
static int hit_char_index(int mx, int my) {
    int tx = box_x + 10, ty = box_y + 14;
    if (my < ty || my >= ty + 16) return -1;
    int idx = view_start + (mx - tx) / 16;
    if (idx < view_start) idx = view_start;
    if (idx > ed_len) idx = ed_len;
    return idx;
}

/* L2 文字层渲染: 输入框内部背景 + 逐字符(选区反色高亮) + caret */
static void render_text_layer(void) {
    /* 视口滚动: 保证光标可见 */
    if (ed_cursor < view_start) view_start = ed_cursor;
    if (ed_cursor > view_start + max_view) view_start = ed_cursor - max_view;
    if (view_start < 0) view_start = 0;
    if (ed_len > max_view && view_start > ed_len - max_view) view_start = ed_len - max_view;

    fb_draw_rect(box_x + 2, box_y + 2, box_w - 4, box_h - 4, 0x111418);
    int a = ed_sel_from(), b = ed_sel_to();
    int p = view_start, cx = box_x + 10;
    while (p < ed_len) {
        int op = p;
        const u8 *g = fb_glyph_at(ed_buf, &p);
        if (p == op) break;                     /* 防御: 未前进 */
        int selected = (a >= 0 && op >= a && op < b);
        fb_draw_glyph(cx, box_y + 14, g, 0xFFFFFF,
                      selected ? 0x0066CC : 0x111418);
        cx += 16;
        if (cx >= box_x + box_w - 12) break;     /* 画到框右界止 */
    }
    /* caret (恒贴可见光标位置, 不会出框) */
    int caretx = box_x + 10 + (ed_cursor - view_start) * 16;
    fb_draw_rect(caretx, box_y + 10, 2, box_h - 20, 0xFFFFFF);
}

static void gui_main(void);   /* 前向声明: 兑底 GUI 主循环 (阶段 4 窗口演示) */

/* 10-17 诊断金丝雀 (破案后删): 与 boot_app 等 .rodata 常量同区,
 * kmain 各阶段校验字节和, 变化即锁定越界写入区间 */
const char kCanaryA[] = "CANARY-A-0123456789-XYZ";
const char kCanaryB[] = "CANARY-B-9876543210-WWW";

/* 阶段 8/9a: 全部用户进程退出后的续点 ——
 * 9a (8.23) 起一律回登录界面 (桌面退出=注销回登录; 桌面崩溃自愈也不绕过登录) */
static void idle_hook_stage6(void) {
    /* 8.23d: 注销直回登录界面 (不开锁屏壁纸 —— 用户要求注销即登录) */
    if (proc_restart_with_arg("/apps/qithon.bin", "/apps/登录.qbc") == 0)
        return;   /* 已切入新进程: 立即返回, 汇编恢复其现场 */
    gui_main();   /* 兑底: 阶段 4 窗口演示循环 (不返回) */
}

/* 内核主栈 (高半区 BSS): bootloader 的临时栈在低物理区 0x80000,
 * 用户进程页表没有低区身份映射 —— 不换栈的话切 CR3 后任何
 * push 都会 #PF -> triple fault -> 无声重启。见 proc_launch 注释。 */
static u8 g_kernel_main_stack[16 * 1024] __attribute__((aligned(16)));

/* 阶段 3 验收: IRQ 输入首事件标志 (一次性打印, 证明 IRQ1/IRQ12 闭环) */
static int g_kb_irq_seen = 0;
static int g_ms_irq_seen = 0;

/* ---- 阶段 4: WM 按钮回调 (文件级, 不用 GCC 嵌套函数) ---- */
static int g_click_count = 0;
static void on_btn1_click(wm_ctrl_t *self) {
    (void)self;
    g_click_count++;
    printk("[wm] button '点我' clicked: count=%d\n", g_click_count);
}
static void on_btn2_click(wm_ctrl_t *self) {
    (void)self;
    printk("[wm] button '退出' clicked, halting GUI\n");
    for (;;) __asm__ volatile ("hlt");
}

/* 由 Bootloader 临时页表跳转进来, 虚拟地址 0xFFFFFFFF801xxxxx
 * 进入后立即把页表切换成内核自己的 (M1 阶段可先不换, 用临时页表即可) */
void kmain(handoff_t *handoff) {
    /* 拷贝 handoff 到 BSS 安全区 (pmm 页帧分配会覆盖原地址 0x6F000) */
    if (handoff) {
        g_handoff_copy = *handoff;
        g_handoff = &g_handoff_copy;
    }

    /* 0. 立即切换到内核自有高半区栈 (bootloader 临时栈 0x80000 不可靠:
     *    低物理区, 用户页表下无映射; 换栈指令本身不访存, 安全) */
    {
        u64 ksp = (u64)(u8 *)g_kernel_main_stack + sizeof(g_kernel_main_stack) - 16;
        __asm__ volatile ("mov %0, %%rsp" : : "r"(ksp) : "memory");
    }

    /* 1. 初始化串口 (printk 用) */
    serial_init();
    printk("\n====================================\n");
    printk("  NDNUTO Kernel v0.1 - M1 Stage\n");
    printk("====================================\n");
    printk("OK: entry at %p\n", (void*)kmain);
    printk("OK: handoff at %p, magic=0x%x\n", handoff, handoff ? (u32)handoff->magic : 0);

    if (!handoff || handoff->magic != GRND_HANDOFF_MAGIC) {
        printk("FATAL: invalid handoff magic. HALT.\n");
        for (;;) __asm__ volatile ("hlt");
    }

    /* 0. 切换内核自己的页表 (脱离 Bootloader 临时页表, 自立门户 long mode) */
    paging_init(handoff);

    printk("OK: GOP fb=%p size=0x%x %ux%u pitch=%u fmt=%u\n",
           (void*)handoff->fb_phys, (u32)handoff->fb_size,
           handoff->fb_width, handoff->fb_height,
           handoff->fb_pitch, handoff->fb_pixel_format);
    printk("OK: kernel phys [%p - %p] virt start=%p entry=%p\n",
           (void*)handoff->kernel_phys_start,
           (void*)handoff->kernel_phys_end,
           (void*)handoff->kernel_virt_start,
           (void*)handoff->kernel_entry);
    printk("OK: mem_map=%p size=0x%x desc_sz=%u ver=%u\n",
           (void*)handoff->mem_map_addr, (u32)handoff->mem_map_size,
           (u32)handoff->mem_map_desc_size, (u32)handoff->mem_map_desc_ver);

    /* 2. 安装 GDT + TSS */
    gdt_init();
    printk("OK: GDT + TSS loaded\n");

    /* 3. 安装 IDT + 异常处理 stub */
    idt_init();
    isr_init();
    printk("OK: IDT + ISRs loaded (0-31 exceptions wired)\n");

    /* 4. 内核堆初始化 (先用 Bootloader 给的空闲内存, M3 阶段替换成 pmm 管理) */
    kheap_init();
    printk("OK: kheap initialized\n");

    /* ---- 测试: 故意触发 #DE (除零) 看异常处理 ---- */
    /* 先注释, 让正常流程跑完
    volatile int x = 1; volatile int y = 0;
    volatile int z = x / y;
    (void)z;
    */

    /* ---- 测试: kmalloc ---- */
    void *p1 = kmalloc(128);
    void *p2 = kmalloc(1024);
    printk("OK: kmalloc(128)=%p, kmalloc(1024)=%p\n", p1, p2);
    kfree(p1);
    void *p3 = kmalloc(128);
    printk("OK: after kfree, kmalloc(128)=%p (should reuse block)\n", p3);

    /* ---- 阶段 2: 物理内存分配器 (PMM) ---- */
    pmm_init(handoff);
    {
        u64 f1 = pmm_alloc_frame();
        u64 f2 = pmm_alloc_frame();
        u64 f3 = pmm_alloc_frame();
        printk("OK: pmm alloc 3 frames: %x %x %x\n", (u32)f1, (u32)f2, (u32)f3);
        pmm_free_frame(f2);
        u64 f4 = pmm_alloc_frame();
        printk("OK: pmm free+alloc: f4=%x (should reuse f2=%x)\n", (u32)f4, (u32)f2);
        pmm_free_frame(f1);
        pmm_free_frame(f3);
        pmm_free_frame(f4);
        printk("OK: pmm test done, free frames now %u\n", (u32)pmm_count_free());
    }
    kfree(p2);
    kfree(p3);

    /* ---- Phase 1: 挂载 initramfs, 验证 "能从 Ramfs 读文件" ---- */
    if (handoff->initramfs_size) {
        printk("OK: initramfs @ %p size=%u bytes\n",
               (void*)(u64)handoff->initramfs_phys, (u32)handoff->initramfs_size);
        ramfs_mount((const u8*)(u64)handoff->initramfs_phys, handoff->initramfs_size);
        printk("OK: ramfs mounted, %u file(s):\n", g_ramfs_count);
        for (u32 i = 0; i < g_ramfs_count; i++) {
            printk("   /%s  (%u bytes)\n", g_ramfs[i].name, (u32)g_ramfs[i].size);
        }
        const ramfs_entry_t *f = ramfs_lookup("/apps/hello.txt");
        if (!f && g_ramfs_count) f = &g_ramfs[0];
        if (f) {
            u32 n = (f->size < 32) ? (u32)f->size : 32;
            printk("OK: read '/%s' first %u bytes (hex):\n   ", f->name, n);
            for (u32 k = 0; k < n; k++) {
                printk("%02x ", (u64)(u8)f->data[k]);
                if ((k & 15) == 15) printk("\n   ");
            }
            printk("\n");
        }
    } else {
        printk("WARN: no initramfs handed off from bootloader\n");
    }

    printk("\n=== NDNUTO Kernel M1 bootstrap OK ===\n");

    /* ---- 阶段 2 (M2): 用户进程 + 系统调用 + 协作调度 ---- */
    proc_syscall_init();               /* SYSCALL MSR + 保存内核 CR3 */
    proc_set_idle_hook(idle_hook_stage6);  /* 阶段 8: 退出后重启桌面 */

    /* ---- 阶段 6: 图形/输入早初始化 (ring3 之前, 供 qithon GUI syscall) ----
     * qithon 文件管理器经 SYS_win_* 画窗口, 内核须先就绪 fb/ps2/WM */
    ps2_init();
    fb_init(g_handoff);
    font_init();          /* 阶段 7: 解析 /boot/font.ttf; 失败则文本回落 hzk16 */

    /* 10-17 金丝雀二分: 定位谁踩坏了 rodata 常量串 (boot_app 被踩成
     * 'AIL: 删除失败' 实锤)。在每个候选阶段前后校验两个只读常量的
     * 字节和; 变化即锁定区间。破案后整段删除。 */
    {
        extern const char kCanaryA[]; extern const char kCanaryB[];
        u32 s0 = 0, s1 = 0;
        for (int i = 0; kCanaryA[i]; i++) s0 += (u8)kCanaryA[i];
        for (int i = 0; kCanaryB[i]; i++) s1 += (u8)kCanaryB[i];
        printk("[canary] font_init 后: A=%08x B=%08x\n", s0, s1);
    }

    /* ---- 10-16: 开机锁屏壁纸 (ramfs 已在 317 行挂载, 仍在内核 CR3,
     *      e->data 可直接解引用) ----
     * 只在这里解码一次并转成 RGB; 失败静默降级 (wp_blit 退回纯黑),
     * 不影响后续任何启动步骤。 */
    wp_init("/boot/lockscreen.jpg");
    {
        extern const char kCanaryA[]; extern const char kCanaryB[];
        u32 s0 = 0, s1 = 0;
        for (int i = 0; kCanaryA[i]; i++) s0 += (u8)kCanaryA[i];
        for (int i = 0; kCanaryB[i]; i++) s1 += (u8)kCanaryB[i];
        printk("[canary] wp_init 后: A=%08x B=%08x\n", s0, s1);
    }

    /* ---- 阶段 8.7/8.19 GPU 探测 (8.20 第四批提前到 GUI 初始化之前:
     *      virtio-gpu 成功时接管 fb -> 高半区渲染窗口, wm_init/首绘
     *      直接画进 virtio 2D 资源; VMware 无 virtio 设备, 打印"未发现"
     *      跳过, fb 保持 GOP 模式零影响) ---- */
    extern int svga_probe(void);
    svga_probe();
    /* GPU 8.18 最终结论: BAR1(0xF0000000) 是显示区, CPU 直写即显示 (用户目视验收通过)
     * 但此 VMware 版本 SVGA II 不处理 FIFO 命令 (三组实验 STOP 全不动, CAPS=0x1000 只有 GMR)
     * 传统 2D FIFO 加速 (S4/S5) 在此环境不可行; 详情见 ROADMAP 8.18 */
    {
        extern int virtio_gpu_probe(void);
        virtio_gpu_probe();
    }
    {
        extern const char kCanaryA[]; extern const char kCanaryB[];
        u32 s0 = 0, s1 = 0;
        for (int i = 0; kCanaryA[i]; i++) s0 += (u8)kCanaryA[i];
        for (int i = 0; kCanaryB[i]; i++) s1 += (u8)kCanaryB[i];
        printk("[canary] GPU 探测后: A=%08x B=%08x\n", s0, s1);
    }

    if (fb_width() > 0) {
        g_mouse_x = fb_width()  / 2;
        g_mouse_y = fb_height() / 2;
        wm_init();
        wm_draw_desktop();
        /* 10-16: 进 ring3 前先把锁屏壁纸画一帧
         * 开机锁屏.jky 的等待循环只有 稍等() (SYS_yield), 不调用 win_poll,
         * 而安全模式渲染管线的唯一入口就是 SYS_win_poll —— 不在这里画一帧
         * 开机第一屏就停在桌面底色上, 看不到壁纸。 */
        wp_blit();
        wp_draw_clock();
        fb_present();   /* 8.20: virtio 接管时启动桌面立即上屏 (GOP 下 no-op) */
        printk("OK: GUI early-init done (%dx%d), file manager next\n",
               fb_width(), fb_height());
    } else {
        printk("WARN: no framebuffer, GUI syscalls will be no-ops\n");
    }
    {
        extern const char kCanaryA[]; extern const char kCanaryB[];
        u32 s0 = 0, s1 = 0;
        for (int i = 0; kCanaryA[i]; i++) s0 += (u8)kCanaryA[i];
        for (int i = 0; kCanaryB[i]; i++) s1 += (u8)kCanaryB[i];
        printk("[canary] GUI 首绘后: A=%08x B=%08x\n", s0, s1);
    }

    /* ---- 阶段 8.6: PCI 枚举 + IDE 磁盘探测 + FAT16 可写文件系统 ----
     * PCI 枚举使能 IDE 控制器 I/O 空间 (UEFI 未初始化); ide1:1 = MS-DOS.vmdk */
    extern int pci_scan(void);
    extern int ide_init(void);
    extern int fat16_init(void);
    extern int fat16_format(void);
    extern int fat16_selftest(void);
    pci_scan();
    if (ide_init() == 0) {
        printk("[main] 阶段 8.6: IDE 磁盘就绪\n");
        /* 空盘自动格式化 FAT16, 已格式化则直接挂载 */
        if (fat16_init() != 0) {
            printk("[main] FAT16 未格式化, 开始格式化...\n");
            if (fat16_format() == 0)
                printk("[main] FAT16 格式化完成\n");
            else
                printk("[main] FAT16 格式化失败\n");
        }
        fat16_selftest();   /* 创建→读回→列表→删除→重建 全链路串口验证 */
    } else {
        printk("[main] 阶段 8.6: 无 IDE 磁盘 (可写 FS 不可用)\n");
    }

    /* ---- 阶段 9a (8.23): 用户表初始化 (种子 /etc/用户.jky; 无则保底管理员) ---- */
    user_init("/etc/用户.jky");

    /* ---- 12-MT: 启动内核线程 (渲染线程化第一步) ----
     * 锁屏渲染线程: 25Hz 条带动画 + DAMAGE 提交, 独立于进程轮询节拍 */
    kthread_start("lockrender", wm_lockscreen_thread, 0, 4);

    /* ---- 阶段 9a (8.23): 开机进登录界面 (登录.jky 验证后 exec 桌面) ----
     * 老启动桌面直接 spawn 改为登录链: 登录成功 -> setuid -> 运行文件("/apps/桌面.jky") */
    /* ---- 10-16: 开机锁屏 (10-31 起全版本打包, 原"开发版跳过"设计废弃) ----
     * 用户 10-31 明确要求锁屏为标准启动流程; 这里创建失败仍回退登录
     * (防 initramfs 文件损坏的兜底)。 */
    const char *boot_app = "/apps/开机锁屏.qbc";
    {
        /* 10-17: 破案用金丝雀 + 每次创建前 dump boot_app 当前实容 */
        extern const char kCanaryA[]; extern const char kCanaryB[];
        u32 s0 = 0, s1 = 0;
        for (int i = 0; kCanaryA[i]; i++) s0 += (u8)kCanaryA[i];
        for (int i = 0; kCanaryB[i]; i++) s1 += (u8)kCanaryB[i];
        printk("[canary] proc_create 前: A=%08x B=%08x boot_app='%s'\n",
               s0, s1, boot_app);
    }
    int pid_q = proc_create_from_file_arg("/apps/qithon.bin", boot_app);
    if (pid_q <= 0) {
        printk("[main] 开机锁屏不可用 (文件缺失/损坏), 回退登录界面\n");
        boot_app = "/apps/登录.qbc";
        pid_q = proc_create_from_file_arg("/apps/qithon.bin", boot_app);
    }
    if (pid_q > 0) {
        printk("\n=== M8: qithon 启动 %s (pid %d), entering ring3 ===\n",
               boot_app, pid_q);
        proc_run_all();       /* 进入 ring3, 正常情况下不再返回 */
    }
    printk("WARN: qithon runtime not found / create failed, skip to GUI\n");

    /* 兑底: 直接进 GUI */
    gui_main();
}

/* ============================================================
 * GUI 主循环 (M2: 用户进程全部退出后经 idle hook 进入; 或直接兜底)
 * ============================================================ */
static void gui_main(void) {

    /* ---- 阶段 4: 窗口管理器演示 ---- */

    /* 中文文案 (UTF-8 字面量, 阶段 7 起) */
    static const char MSG_WIN_TITLE[] = "用户窗口";
    static const char MSG_LABEL1[]    = "哈喽！";
    static const char MSG_BTN1[]      = "点我";
    static const char MSG_BTN2[]      = "退出";
    static const char MSG_TITLEBAR[]  = "GRND 通用窗口";

    ps2_init();
    fb_init(g_handoff);
    if (fb_width() <= 0) {
        printk("WARN: no framebuffer, skip GUI loop\n");
        for (;;) __asm__ volatile ("hlt");
    }
    g_mouse_x = fb_width()  / 2;
    g_mouse_y = fb_height() / 2;

    printk("OK: entering GUI loop (window manager demo).\n");

    /* 创建窗口 + 控件 */
    wm_init();
    wm_window_t *win = wm_create_window(MSG_WIN_TITLE, 400, 200);
    wm_add_label(win, 20, 20, MSG_LABEL1, 20);
    wm_add_button(win,  20, 120, 120, 36, MSG_BTN1, on_btn1_click, 20);
    wm_add_button(win, 260, 120, 120, 36, MSG_BTN2, on_btn2_click, 20);

    /* 鼠标光标层 (三层渲染的 L3: 保存/恢复背景) */
#define CURSOR_BG_W 32
#define CURSOR_BG_H 32
    static u32 cursor_bg[CURSOR_BG_W * CURSOR_BG_H];
    int prev_mx = g_mouse_x, prev_my = g_mouse_y;
    int prev_btn = 0;
    int need_full_redraw = 1;     /* 首帧全屏重绘 */
    int win_moved = 0;            /* 窗口位置变化需重绘 */

    fb_save_rect(prev_mx, prev_my, CURSOR_BG_W, CURSOR_BG_H, cursor_bg);
    fb_draw_cursor_arrow(prev_mx, prev_my, 0xFFFFFF);

    for (;;) {
        ps2_poll();

        /* 鼠标坐标裁剪 */
        if (g_mouse_x < 0) g_mouse_x = 0;
        if (g_mouse_y < 0) g_mouse_y = 0;
        if (g_mouse_x >= fb_width())  g_mouse_x = fb_width()  - 1;
        if (g_mouse_y >= fb_height()) g_mouse_y = fb_height() - 1;

        /* ---- 1. WM 事件分发 ---- */
        int btn = g_mouse_buttons;
        int old_x = win->x, old_y = win->y;
        wm_handle_mouse(g_mouse_x, g_mouse_y, btn, prev_btn);
        prev_btn = btn;
        if (win->x != old_x || win->y != old_y) win_moved = 1;

        /* 检查是否有按钮状态变化 (按下/松开 -> 需重绘) */
        int btn_dirty = 0;
        for (int i = 0; i < win->ctrl_count; i++)
            if (win->ctrls[i].clicked) btn_dirty = 1;
        /* 松开瞬间也要重绘 (把高亮按钮恢复) */
        if ((btn & 1) == 0 && (prev_btn & 1)) btn_dirty = 1;

        /* ---- 2. 渲染 ---- */
        int mouse_dirty = (g_mouse_x != prev_mx) || (g_mouse_y != prev_my);
        int need_redraw = need_full_redraw || win_moved || btn_dirty;

        if (need_redraw || mouse_dirty) {
            /* a. 擦旧鼠标 */
            fb_restore_rect(prev_mx, prev_my, CURSOR_BG_W, CURSOR_BG_H, cursor_bg);
            /* b. 重绘 (窗口/控件变化) */
            if (need_redraw) {
                fb_clear(0x2B2B2B);      /* 桌面背景 */
                /* 顶部状态栏 */
                fb_draw_rect(0, 0, fb_width(), 24, 0x1A1A2E);
                font_draw_text_sz(10, 4, MSG_TITLEBAR, 0xAAAAAA, FB_TRANSPARENT, 16);
                wm_render();
                need_full_redraw = 0;
                win_moved = 0;
            }
            /* c. 画新鼠标 */
            fb_save_rect(g_mouse_x, g_mouse_y, CURSOR_BG_W, CURSOR_BG_H, cursor_bg);
            fb_draw_cursor_arrow(g_mouse_x, g_mouse_y, 0xFFFFFF);
            prev_mx = g_mouse_x; prev_my = g_mouse_y;
        }
        __asm__ volatile ("pause");
    }
}
