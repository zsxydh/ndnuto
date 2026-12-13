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
 * GRND Kernel - 进程 / 协作式调度 / 系统调用分发  [阶段 2]
 *
 * 模型 (M2 最小可行):
 *   - 用户进程: 独立 PML4 (vmm), 代码页 0x400000, 栈顶 0x70000000
 *   - SYSCALL/SYSRET 快速系统调用 (MSR LSTAR/STAR/SFMASK)
 *   - 协作式调度: 用户进程 yield/exit 时切换; 无 IRQ/PIT 依赖
 *   - 上下文现场保存在每进程自己的内核栈上 (汇编见 syscall_entry.S)
 *   - 最后一个进程 exit 后调用 idle hook (gui_main) 回到内核流程
 *
 * 隔离验证: 每进程代码页尾 0x400FF8 写入不同魔数 ("PRG"+name+"0000"),
 * 用户程序直接读该虚拟地址并输出 —— 同一虚拟地址在不同进程读到
 * 不同内容, 即地址空间隔离的实证。
 * ============================================================ */
#include "proc.h"
#include "kthread.h"        /* 12-MT: 协作式内核线程 */
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../fs/ramfs.h"
#include "../wm/wm.h"        /* 阶段 6: SYS_win_* 分发 */
#include "../fb/fb.h"       /* 阶段 6: 用户页表帧缓冲窗口映射 */
#include "../fb/font.h"     /* 阶段 8.11: kernel_suicide 红屏横幅文字 */
#include "../drivers/ps2.h"  /* 阶段 8.5: SYS_key_poll */
#include "../fs/fat16.h" /* 阶段 8.6: SYS_disk_* 磁盘 FAT16 */
#include "../lib/print.h"
#include "../lib/string.h"

#define MAX_PROC        8
#define PROC_KSTACK_U64 (16 * 1024 / 8)     /* 每进程内核栈 16KB */
/* 用户地址空间布局 (USER_CODE_BASE/END, USER_STACK_BASE/TOP) 见 proc.h:
 * 阶段 5 起代码区 128 页 (512KB), 支持大运行时 (qithon 解释器) */

/* ---- 汇编入口引用 (syscall_entry.S) ---- */
extern void syscall_entry(void);
extern void proc_launch(u64 pml4_phys, u64 ksp_saved);   /* cr3+恢复现场+iretq (无访存) */

/* SYSCALL 汇编入口用全局 (单 CPU 协作式) */
u64 g_cur_ksp_entry   = 0;   /* 当前进程 syscall 入口内核栈顶 */
u64 g_cur_ksp_saved   = 0;   /* 当前进程保存现场后的栈指针 */
u64 g_user_rsp_scratch = 0;  /* 用户 rsp 暂存 (转存用, 不跨进程) */

/* ---- 进程表 ---- */
typedef struct {
    int  used;
    int  pid;
    int  uid;                        /* 9a (8.23): 进程属主 (0=管理员); spawn/exec 继承 */
    int  exited;
    char name[24];                  /* 阶段 8.10: 8->24B (UTF-8 中文进程名, 如 "任务管理器") */
    u64  pml4_phys;                 /* 进程页表物理地址 */
    u64  kstack[PROC_KSTACK_U64];   /* 内核栈 (16KB) */
    u64  ksp_entry;                  /* 内核栈顶 = syscall 入口栈顶 */
    u64  ksp_saved;                  /* 保存/预置现场的栈位置 (调度恢复点) */
    u64  code_frame;                 /* 用户代码物理帧 */
    u64  ustack_frame;               /* 用户栈物理帧 */
    ramfs_fd_t fds[RAMFS_MAX_FD];   /* 文件描述符表 */
} proc_t;

static proc_t g_procs[MAX_PROC];
static proc_t *g_cur = 0;
static int    g_next_pid = 1;
static u64    g_kernel_cr3 = 0;
static proc_idle_hook_t g_idle_hook = 0;

/* PIT 抢占标志: IRQ0 设 1, dispatch 入口检查并自动 yield */
int g_need_resched = 0;
static u64 g_tick_count = 0;
static u64 g_tick_total = 0;    /* 阶段 6: 单调累计 tick, SYS_time 用 (不消零) */
#define PIT_TICKS_PER_SLICE 2    /* 阶段 8.10: 每 2 tick (~20ms) 切一次 (原 10=100ms,
                                  * 轮询型多进程下键盘响应延迟大, 缩短时间片) */

/* ---- 阶段 6: GUI syscall 支撑 ----
 * WM 控件文本指向内核静态池 (用户栈/代码区地址在进程退出后失效):
 * 每窗口 16 控件 × 128B 文本 + 每窗口 160B 标题。 */
static char g_wintext[WM_MAX_WINDOWS][WM_MAX_CTRLS][128];
static char g_wintitle[WM_MAX_WINDOWS][160];
static char g_dir_prefix[256];  /* SYS_dir_select 保存的前缀 (SYS_dir_fetch 用) */
static int  g_exit_desktop = 0; /* 最近一次 exit code==1: 请求回桌面 */

/* ---- 阶段 8.6: 磁盘文件操作内核缓冲 (syscall 期间不被抢占, 无重入) ---- */
static u8  g_disk_io[65536];                  /* 用户态 ↔ 内核 数据中转 */
static fat16_dirent_t g_disk_ents[64];        /* 列表缓存 (SYS_disk_list 填) */
static int g_disk_n = 0;

/* ---- 阶段 8.9: 进程列举缓存 (任务管理器; SYS_ps 填, SYS_ps_item 读) ---- */
static char g_ps_name[MAX_PROC][24];
static int  g_ps_pid[MAX_PROC];
static int  g_ps_n = 0;

/* 从用户内存拷贝字符串到内核缓冲 (限代码区/栈区, 有界拷贝, 返回长度) */
static int copy_user_str(char *dst, int dcap, const char *uptr) {
    if (!uptr) return -1;
    int i = 0;
    while (i < dcap - 1 && uptr[i]) {
        u64 p = (u64)(uptr + i);
        int ok = (p >= USER_CODE_BASE && p < USER_CODE_END) ||
                  (p >= USER_STACK_BASE && p < USER_STACK_TOP);
        if (!ok) break;
        dst[i] = uptr[i];
        i++;
    }
    dst[i] = 0;
    return i;
}

/* 用户缓冲区可写检查 (SYS_read/SYS_dir_fetch 共用) */
static int user_buf_ok(const void *buf, u64 len) {
    u64 a = (u64)buf, b = a + len;
    int in_code = a >= USER_CODE_BASE && b <= USER_CODE_END;
    int in_stack = a >= USER_STACK_BASE && b <= USER_STACK_TOP;
    return in_code || in_stack;
}

/* PIT IRQ0 回调 (由 isr.c IRQ0 分发调用) */
void pit_irq0_tick(void);

/* ---- MSR ---- */
static void wrmsr(u32 msr, u32 lo, u32 hi) {
    __asm__ volatile ("wrmsr" : : "a"(lo), "d"(hi), "c"(msr));
}
static void rdmsr(u32 msr, u32 *lo, u32 *hi) {
    __asm__ volatile ("rdmsr" : "=a"(*lo), "=d"(*hi) : "c"(msr));
}

static inline u64 read_cr3(void) {
    u64 v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v;
}
static inline void wr_cr3(u64 v) {
    __asm__ volatile ("mov %0, %%cr3" : : "r"(v) : "memory");
}

void proc_set_idle_hook(proc_idle_hook_t hook) { g_idle_hook = hook; }

/* ---- 调度 ---- */

/* 按 pid 找进程槽 (pick_next 前台加权用, 前置声明) */
static proc_t *find_by_pid(int pid);

/* 从 after 的下一个槽起环形找一个未退出进程; 无则 0。
 * 阶段 8.12: 前台加权 —— z 序最顶窗口的属主拿 4 个时间片里的 3 个:
 * 多应用并存时, 前台应用的拖动/打字/点击渲染不再被后台平分响应性
 * (之前 5 个进程轮转, 一次拖动渲染之间要等后台把片转一圈, 观感就是"卡")。
 * 前台不存在 (无 z 窗口) / 前台就是自己时, 维持原环形轮转, 不饿死后台。 */
static int g_pick_turn = 0;
static proc_t *pick_next(proc_t *after) {
    if ((++g_pick_turn & 3) != 0) {          /* 4 片周期: 前 3 片优先前台 */
        int focus = (int)wm_key_focus_pid();
        if (focus >= 0) {
            proc_t *f = find_by_pid(focus);
            if (f && f->used && !f->exited && f != after) return f;
        }
    }
    int start = 0;
    if (after) start = (int)(after - g_procs) + 1;
    for (int i = 0; i < MAX_PROC; i++) {
        int idx = (start + i) % MAX_PROC;
        proc_t *p = &g_procs[idx];
        if (p->used && !p->exited) return p;
    }
    return 0;
}

/* 切换到目标进程 (更新全局栈指针 + CR3); 汇编 restore 段随后生效 */
static void switch_to(proc_t *next) {
    g_cur = next;
    g_cur_ksp_entry = next->ksp_entry;
    g_cur_ksp_saved = next->ksp_saved;   /* 目标进程保存的现场位置 */
    wr_cr3(next->pml4_phys);
}

/* ---- 阶段 5: 从 ramfs 文件创建进程 / exec 辅助 ---- */

/* 按 pid 找进程槽 */
static proc_t *find_by_pid(int pid) {
    for (int i = 0; i < MAX_PROC; i++)
        if (g_procs[i].used && g_procs[i].pid == pid) return &g_procs[i];
    return 0;
}

/* 从路径取进程名: basename 去扩展名, 截断到 7 字符 */
static void name_from_path(const char *path, char out[8]) {
    const char *base = path;
    for (const char *q = path; *q; q++) if (*q == '/') base = q + 1;
    int i = 0;
    while (base[i] && base[i] != '.' && i < 7) { out[i] = base[i]; i++; }
    out[i] = 0;
}

int proc_create_from_file(const char *path) {
    return proc_create_from_file_arg(path, 0);
}

/* 阶段 8.15: 内核态安全 spawn —— 给 WM 开始菜单等内核侧入口用。
 * 调用点运行在用户 CR3 下 (wm_sys_poll 由 qithon 的 syscall 进入):
 * 暂切内核 CR3 创建 (用户页表无低物理区身份映射, 同 SYS_spawn),
 * 再切回调用者现场; 进程名取 qbc 脚本名 (任务管理器/ps 显示友好)。
 * qbc 如 "文件管理器.qbc" 自动补 "/apps/" 前缀; 全路径亦可。 */
long proc_spawn_app(const char *qbc) {
    if (!qbc || !qbc[0]) return -1;
    /* 拼完整路径: 全路径照抄; 相对名补 "/apps/" 前缀 */
    static char fpath[128];
    int n = 0;
    if (qbc[0] == '/') {
        while (qbc[n] && n < 120) { fpath[n] = qbc[n]; n++; }
    } else {
        const char *pre = "/apps/";
        while (pre[n]) { fpath[n] = pre[n]; n++; }
        int q = 0;
        while (qbc[q] && n < 120) { fpath[n] = qbc[q]; n++; q++; }
    }
    fpath[n] = 0;
    u64 saved_cr3 = g_cur ? g_cur->pml4_phys : 0;
    if (saved_cr3) wr_cr3(g_kernel_cr3);
    long newpid = proc_create_from_file_arg("/apps/qithon.bin", fpath);
    if (saved_cr3) wr_cr3(saved_cr3);
    if (newpid < 0) return -1;
    /* 进程名 = 脚本 basename 去 .qbc (同 SYS_spawn) */
    proc_t *t = find_by_pid((int)newpid);
    if (t) {
        const char *base = fpath;
        for (const char *p = fpath; *p; p++)
            if (*p == '/') base = p + 1;
        int bi = 0;
        while (base[bi] && base[bi] != '.') {
            if (bi < 23) t->name[bi] = base[bi];
            bi++;
        }
        if (bi > 23) bi = 23;
        t->name[bi] = 0;
    }
    return newpid;
}

/* 阶段 6: 同上 + 把 arg 写入新进程参数页 (≤255B; 地址见 proc.h 的
 * USER_ARG_PAGE —— 8.14 起在代码区下一页 0x4C0000, 不再是 0x47F000)
 * 用途: boot 时传脚本路径给 qithon; exec 时传目标脚本路径 */
int proc_create_from_file_arg(const char *path, const char *arg) {
    const ramfs_entry_t *e = ramfs_lookup(path);
    if (!e) { printk("[proc] ERR: '%s' 不在 initramfs 中\n", path); return -1; }
    char nm[8];
    name_from_path(path, nm);
    return proc_create(nm, e->data, e->size, arg);
}

/* 阶段 6: 全部进程退出后的重启入口 —— 创建带参进程并直接切入。
 * 成功返回 0 (调用方必须立即 return, 汇编恢复新进程现场); 失败 -1 */
long proc_restart_with_arg(const char *path, const char *arg) {
    long pid = proc_create_from_file_arg(path, arg);
    if (pid < 0) return -1;
    proc_t *t = find_by_pid((int)pid);
    if (!t) return -1;
    printk("[proc] idle: restart '%s' as pid %d\n", path, (int)pid);
    /* 阶段 8: 旧 (已退出) 槽在此释放 —— 桌面自愈重启不漏槽。
     * 本次 dispatch 的外壳随后还会往旧栈写返回值 (字节仍有效, 无重用竞态:
     * switch_to 之后到外壳写入之间没有 proc_create)。 */
    if (g_cur && g_cur != t) g_cur->used = 0;
    switch_to(t);
    return 0;
}

int proc_exit_to_desktop(void) { return g_exit_desktop; }

/* 阶段 8: 单调 tick 总数 (wm.c 画时钟用) */
u64 proc_tick_total(void) { return g_tick_total; }

/* ---- 阶段 8.11: 杀内核 (用户钦点: "杀内核就杀内核, 我正好想看一下") ----
 * 任务管理器 kill(pid=0) 到达这里。体验"杀内核到底会怎么样":
 *   1) 切内核 CR3 (字体数据只在内核身份映射下可访问), 关中断冻住一切
 *      (没人再重绘/响应输入 —— 红屏不会被下一帧覆盖);
 *   2) 红屏横幅直写真实帧缓冲 + 串口留遗言;
 *   3) 故意内核态空指针写 -> #PF -> isr_handler 打印完整异常现场 -> 死机。
 * 结果: 屏幕定格红屏横幅, 串口有 panic + #PF 转储, 只能断电重启。 */
static void kernel_suicide(void) {
    /* 切内核 CR3 (字体数据只在内核身份映射下可访问); 不保存旧值 ——
     * 这是不归路, 不会切回用户 CR3 */
    wr_cr3(g_kernel_cr3);
    __asm__ volatile("cli");
    fb_set_target(0);            /* 直写真实帧缓冲, 绕过双缓冲 */
    int W = fb_width(), H = fb_height();
    fb_draw_rect(0, H / 2 - 96, W, 192, 0x8B0000);
    fb_draw_rect(0, H / 2 - 98, W, 2, 0xFFFFFF);
    fb_draw_rect(0, H / 2 + 92, W, 2, 0xFFFFFF);
    font_draw_text_sz(20, H / 2 - 64, "!!! NDNUTO 内核已被任务管理器结束 !!!",
                      0xFFFFFF, 0x8B0000, 26);
    font_draw_text_sz(20, H / 2 - 16, "内核死亡: kernel panic (故意触发内核态 #PF)",
                      0xFFD0D0, 0x8B0000, 20);
    font_draw_text_sz(20, H / 2 + 18, "整机已死住 —— 请断电重启虚拟机",
                      0xFFD0D0, 0x8B0000, 20);
    font_draw_text_sz(20, H / 2 + 52, "异常现场见串口日志 (COM1)",
                      0xFFD0D0, 0x8B0000, 16);
    fb_present();      /* 8.20: virtio 接管时红屏横幅也要真上屏 (GOP 下 no-op) */
    printk("\n[panic] NDNUTO 内核被任务管理器结束 (pid %d 发起)\n",
           g_cur ? g_cur->pid : -1);
    printk("[panic] 杀内核: 关中断 + 红屏横幅 + 故意内核态空指针写\n");
    printk("[panic] 下一行 #PF 转储即崩溃现场, 机器死住\n");
    /* 故意空指针写: ring0 #PF (volatile 保证 -O1 不被优化掉) */
    *(volatile u64 *)0 = 0x524550414E494BULL;
    for (;;) __asm__ volatile("hlt");   /* #PF 后 isr 死循环, 兜底不到这 */
}

/* ---- 系统调用分发 (由 syscall_entry.S 调用, C 调用约定) ----
 * 返回值经 rax 送回用户态 (restore 路径 iretq)。
 * 阶段 8: 本体 (impl) 只在发起者上下文里跑; 抢占延迟到调用完成之后
 * (外壳 syscall_dispatch 里做) —— 原入口抢占会把 case 体切到目标进程的
 * CR3 下解引用发起者的用户指针, 单进程时代无症状, 多进程必炸。 */

/* ============ 阶段 9a (8.23): 用户表 + 权限 (设计 docs/USERS-PERM.md) ============ */
#define MAX_USERS  8
#define MAX_ALLOW  8
#define NAME_LEN   24
typedef struct {
    int  uid;
    char name[NAME_LEN];
    char pass[32];
    char allowed[MAX_ALLOW][64];    /* 可运行 .jky/.qbc 路径; "*"=全部 */
    int  allowed_n;
} user_t;
static user_t g_users[MAX_USERS];
static int    g_user_count = 0;

static int u_streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}
static void u_scpy(char *d, const char *s, int cap) {
    int i = 0;
    while (i < cap - 1 && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static user_t *user_find(const char *name) {
    for (int i = 0; i < g_user_count; i++)
        if (u_streq(g_users[i].name, name) == 0) return &g_users[i];
    return 0;
}

/* 解析 "uid:名:口令:清单1,清单2" 一行 -> g_users[] */
static void user_add_parsed(int uid, const char *name, const char *pass,
                             const char *apps_csv) {
    if (g_user_count >= MAX_USERS) return;
    if (user_find(name)) return;                 /* 重名忽略 */
    user_t *u = &g_users[g_user_count++];
    u->uid = uid;
    u_scpy(u->name, name, NAME_LEN);
    u_scpy(u->pass, pass, 32);
    u->allowed_n = 0;
    /* 清单逗号分隔拆进 allowed[]; 空 = 无权限; "*" = 全部 */
    const char *p = apps_csv;
    while (*p && u->allowed_n < MAX_ALLOW) {
        char item[64]; int n = 0;
        while (*p && *p != ',' && n < 62) item[n++] = *p++;
        item[n] = 0;
        if (*p == ',') p++;
        if (n) u_scpy(u->allowed[u->allowed_n++], item, 64);
        else break;
    }
    if (uid == 0 && u->allowed_n == 0)
        u_scpy(u->allowed[0], "*", 64), u->allowed_n = 1;   /* 管理员缺省全权 */
}

/* boot 种子解析 (在内核上下文, ramfs 已挂载; impl 外可自由调) */
void user_init(const char *path) {
    g_user_count = 0;
    const ramfs_entry_t *e = ramfs_lookup(path);
    if (!e) {
        printk("[user] WARN: '%s' 不存在, 保底内置管理员\n", path);
        user_add_parsed(0, "管理员", "", "*");
        return;
    }
    const char *p = (const char *)e->data, *end = p + e->size;
    while (p < end) {
        /* 取一行 (行内不允许换行转义, 简单截断) */
        const char *le = p;
        while (le < end && *le != '\n') le++;
        const char *line = p;
        int llen = (int)(le - line);
        p = (le < end) ? le + 1 : end;
        if (!llen || line[0] == '#') continue;
        /* uid:名:口令:清单 */
        char f[4][128]; int fi = 0, fpos = 0;
        for (int i = 0; i < llen && fi < 4; i++) {
            if (line[i] == ':') { f[fi][fpos] = 0; fi++; fpos = 0; }
            else if (fpos < 126) f[fi][fpos++] = line[i];
        }
        if (fi < 4) f[fi][fpos] = 0;   /* fi==4: 4字段已被第4个冒号收尾, 再写即 f[4] 越界 (10-31 修) */
        if (fi < 3) continue;                     /* 字段不全 */
        int uid = 0, neg = 0; const char *q = f[0];
        if (*q == '-') { neg = 1; q++; }
        while (*q >= '0' && *q <= '9') uid = uid * 10 + (*q++ - '0');
        if (neg) uid = -uid;
        user_add_parsed(uid, f[1], f[2], f[3]);
    }
    /* 保底: 无 uid 0 时补管理员 (无口令全权) */
    int has0 = 0;
    for (int i = 0; i < g_user_count; i++) if (g_users[i].uid == 0) has0 = 1;
    if (!has0) user_add_parsed(0, "管理员", "", "*");
    printk("[user] 用户表就绪: %d 个用户", g_user_count);
    for (int i = 0; i < g_user_count; i++) printk(" [%s]", g_users[i].name);
    printk("\n");
}

/* 9a: spawn/exec 权限检查。
 * 实际路径形态: SYS_spawn/SYS_exec 的 bin = /apps/qithon.bin (运行时),
 * 目标应用在 arg (如 "记事本.qbc") —— 检查点在 arg 而非 bin:
 *  - uid0 全故行
 *  - 壳链放行: 登录/桌面/锁屏 (登录流程与桌面 UI 本身不受清单限,
 *    桌面内点图标才逐应用检查 —— 图标级控制闭环)
 *  - 其余查可运行清单, 比较剥 .jky/.qbc 扩展 (同名两格式等价) */
static int base_eq(const char *a, const char *b) {
    int i = 0;
    while (a[i] && a[i] != '.' && b[i] && b[i] != '.' && a[i] == b[i]) i++;
    return (a[i] == 0 || a[i] == '.') && (b[i] == 0 || b[i] == '.');
}
static int perm_check_spawn(int uid, const char *bin, const char *arg) {
    if (uid == 0) return 1;
    const char *t = (arg && arg[0]) ? arg : bin;
    if (u_streq(t, "/apps/qithon.bin") == 0) return 1;   /* 运行时本身 */
    /* 8.23d 壳链放行表: 登录/桌面/锁屏/UAC 系免可运行清单检查 ——
     * 否则普通用户点受控应用时: 主应用被拒后连 UAC/锁屏都拉不起来,
     * 表现为"点了没反应/卡住" (用户实报)。 */
    {
        static const char *shells[] = {
            "/apps/登录.jky", "/apps/桌面.jky", "/apps/锁屏.jky",
            "/apps/开机锁屏.jky", "/apps/UAC.jky",
            0
        };
        for (int s = 0; shells[s]; s++)
            if (base_eq(t, shells[s])) return 1;
    }
    for (int i = 0; i < g_user_count; i++) {
        if (g_users[i].uid != uid) continue;
        for (int j = 0; j < g_users[i].allowed_n; j++)
            if (g_users[i].allowed[j][0] == '*' ||
                base_eq(g_users[i].allowed[j], t)) return 1;
    }
    return 0;
}

static long syscall_dispatch_impl(long nr, long a1, long a2, long a3) {
    /* 现场位置写回进程结构体 (汇编只存了全局; 切换时 switch_to 从这里读) */
    if (g_cur) g_cur->ksp_saved = g_cur_ksp_saved;

    switch (nr) {
    case SYS_write:
        if (a1 == 1) {                      /* fd=1: 串口 */
            const char *buf = (const char *)a2;
            /* 阶段 5: 代码区 [0x400000, USER_CODE_END) + 栈区 [USER_STACK_BASE, TOP) */
            int in_code = ((u64)buf >= USER_CODE_BASE && (u64)buf < USER_CODE_END);
            int in_stack = ((u64)buf >= USER_STACK_BASE && (u64)buf < USER_STACK_TOP);
            if (!in_code && !in_stack) {
                printk("[sched] BAD write: pid=%d buf=%p len=%d\n",
                       g_cur ? g_cur->pid : -1, buf, (int)a3);
                return -1;
            }
            for (long i = 0; i < a3; i++) kputchar(buf[i]);
            return a3;
        }
        return -1;

    case SYS_open: {
        const char *path = (const char *)a1;
        if ((u64)path < USER_CODE_BASE || (u64)path >= USER_CODE_END) return -1;
        return (long)ramfs_open(g_cur->fds, path);
    }

    case SYS_read: {
        void *buf = (void *)a2;
        int in_code = ((u64)buf >= USER_CODE_BASE && (u64)buf < USER_CODE_END);
        int in_stack = ((u64)buf >= USER_STACK_BASE && (u64)buf < USER_STACK_TOP);
        if (!in_code && !in_stack) return -1;
        return ramfs_read(g_cur->fds, (int)a1, buf, (long)a3);
    }

    case SYS_close:
        return (long)ramfs_close(g_cur->fds, (int)a1);

    case SYS_exec: {
        /* 阶段 6: exec(path, arg) — 从 ramfs 加载程序替换当前进程;
         * arg (可空) 写入新进程参数页, 如 qithon 的脚本路径 */
        const char *upath = (const char *)a1;
        if ((u64)upath < USER_CODE_BASE || (u64)upath >= USER_CODE_END) return -1;
        /* 路径/参数串必须在用户 CR3 下先拷出 (内核 CR3 无用户代码页映射) */
        static char kpath[256];
        static char karg[USER_ARG_MAX + 1];
        int pi = 0;
        while (pi < 255 && (u64)(upath + pi) < USER_CODE_END && upath[pi]) {
            kpath[pi] = upath[pi]; pi++;
        }
        kpath[pi] = 0;
        if (pi == 0) return -1;
        /* 9a (8.23): 普通用户 exec 受可运行清单限制 (运行文件 同链;
         *    检查 arg 目标应用, qithon.bin 运行时本身放行) */
        {
            const char *uarg2 = (const char *)a2;
            static char karg2[USER_ARG_MAX + 1];
            int ai2 = 0;
            if (uarg2 && (u64)uarg2 >= USER_CODE_BASE && (u64)uarg2 < USER_CODE_END) {
                while (ai2 < USER_ARG_MAX && (u64)(uarg2 + ai2) < USER_CODE_END && uarg2[ai2]) {
                    karg2[ai2] = uarg2[ai2]; ai2++;
                }
            }
            karg2[ai2] = 0;
            if (!perm_check_spawn(g_cur->uid, kpath, ai2 ? karg2 : 0)) {
                printk("[perm] deny exec uid=%d target=%s\n", g_cur->uid,
                       ai2 ? karg2 : kpath);
                return -1;                /* 9a 续: -1=权限拒绝 (桌面/应用可辨并弹 UAC) */
            }
        }
        const char *uarg = (const char *)a2;
        int ai = 0;
        if (uarg && (u64)uarg >= USER_CODE_BASE && (u64)uarg < USER_CODE_END) {
            while (ai < USER_ARG_MAX && (u64)(uarg + ai) < USER_CODE_END && uarg[ai]) {
                karg[ai] = uarg[ai]; ai++;
            }
        }
        karg[ai] = 0;
        /* 切内核页表做创建 (用户页表没有低物理区身份映射) */
        wr_cr3(g_kernel_cr3);
        long newpid = proc_create_from_file_arg(kpath, ai ? karg : 0);
        if (newpid < 0) { wr_cr3(g_cur->pml4_phys); return -1; }
        proc_t *tgt = find_by_pid((int)newpid);
        if (!tgt) { wr_cr3(g_cur->pml4_phys); return -1; }
        /* 阶段 8: 新映像继承旧 pid —— 桌面按 pid 等待子进程, exec 链上不断链;
         * 旧槽立即释放 (其窗口已收尸, 魔数页/内核栈随槽复用重置) */
        int oldpid = g_cur->pid;
        tgt->pid = oldpid;
        g_cur->exited = 1;
        g_cur->used = 0;
        wm_close_owner_windows(oldpid);   /* 旧映像窗口收尸 */
        /* 8.23m: 进程名 = arg basename (与 SYS_spawn 同型) —— 此前 exec 从不改名
         * (恒 'qithon'), 任务栏 proc_desktop_uid() 按名'桌面'找不到 -> fallback
         * 管理员 (实机实锤: 登录访客右下角显示管理员)。 */
        if (ai) {
            const char *base = karg;
            for (const char *q = karg; *q; q++) if (*q == '/') base = q + 1;
            int bi = 0;
            while (base[bi] && base[bi] != '.') {
                if (bi < 23) tgt->name[bi] = base[bi];
                bi++;
            }
            if (bi > 23) bi = 23;
            tgt->name[bi] = 0;
        }
        printk("[proc] exec: pid %d ('%s') -> '%s' arg='%s' [新名=%s 新uid=%d]\n",
               oldpid, g_cur->name, kpath, ai ? karg : "",
               tgt->name, tgt->uid);
        switch_to(tgt);
        return 0;   /* 汇编按 g_cur_ksp_saved 恢复新进程首跳现场 */
    }

    case SYS_dir_select: {
        /* 阶段 6: dir_select(prefix) -> 条目数; 前缀存内核供 dir_fetch 用 */
        if (copy_user_str(g_dir_prefix, (int)sizeof(g_dir_prefix),
                          (const char *)a1) < 0) return -1;
        return ramfs_dir_count(g_dir_prefix);
    }

    case SYS_dir_fetch: {
        /* dir_fetch(idx, buf, len) -> 写入字节数; 越界 -1 (条目名 UTF-8 字节) */
        if (!user_buf_ok((const void *)a2, (u64)a3 > 256 ? 256 : (u64)a3))
            return -1;
        return ramfs_dir_entry(g_dir_prefix, (int)a1, (char *)a2, (int)a3);
    }

    case SYS_time:
        /* 单调 tick (~10ms/单位): 供 VM 双击判定等计时用 */
        return (long)g_tick_total;

    case SYS_yield: {
        /* 10-16: 安全模式 (锁屏) 下的渲染触发点——锁屏.jky 等待循环只有
         * 稍等() (本 syscall), 不调用 win_poll; wm_sys_poll 是全内核唯一
         * 渲染入口, 不补这一下锁屏壁纸时钟就停在开机那一刻。
         * 10-17 两处修正 (键盘 2~3 秒一卡 + 登录窗口错画在壁纸上):
         *   1) wm_secure_owner_windowless(): 只有"无窗口锁屏"才走此钩子。
         *      登录/UAC 等有自己窗口的应用走正常 win_poll 渲染, 此前
         *      条件过宽导致双渲染管线互踩 (yield 钩子整屏 blit 壁纸把
         *      属主窗口的正常窗口响应/键盘轮询全挤塌)。
         *   2) 节流 (10-17): 30 tick ~3Hz 只够时钟秒针。10-31 用户实报
         *      "开机锁屏鼠标超级卡" —— 光标 3 帧/秒完全不可用; 提到
         *      2 tick (50Hz): 锁屏进程独占 CPU (无窗口锁屏态是唯一进程),
         *      3MB blit 20ms 一次不挤别人。
         * 12-MT: kthread_sched 在此运行 (渲染线程化第一步) */
        kthread_sched(g_tick_total);
        if (wm_secure_owner_windowless()) {
            static u64 sec_last_tick = 0;
            u64 now = g_tick_total;
            if (sec_last_tick == 0 || (s64)(now - sec_last_tick) >= 2) {
                sec_last_tick = now;
                u64 saved_cr3 = read_cr3();
                wr_cr3(g_kernel_cr3);
                wm_sys_poll(g_cur ? g_cur->pid : 0);
                wr_cr3(saved_cr3);
            }
        }
        /* 阶段 8: 静默切换 —— 桌面等待循环高频让出, 不再逐次刷串口 */
        proc_t *next = pick_next(g_cur);
        if (next && next != g_cur) switch_to(next);
        return 0;
    }

    case SYS_getpid:
        return g_cur ? g_cur->pid : -1;

    case SYS_exit: {
        g_cur->exited = 1;
        wm_close_owner_windows(g_cur->pid);   /* 阶段 8: 收尸其窗口 */
        if (a1 == 1) g_exit_desktop = 1;   /* 阶段 6: code=1 请求回桌面 */
        printk("[sched] %s (pid %d) exited\n", g_cur->name, g_cur->pid);
        proc_t *next = pick_next(g_cur);
        if (next) {
            switch_to(next);
            return 0;
        }
        /* 全部退出: 恢复内核 CR3, 走 idle hook。
         * 阶段 6: idle hook 可能重启带参进程后返回 (proc_restart_with_arg
         * 已切换 g_cur_ksp_saved) —— 此时直接 return, 汇编恢复新进程现场 */
        printk("[sched] all user processes exited, back to kernel\n");
        wr_cr3(g_kernel_cr3);
        if (g_idle_hook) {
            g_idle_hook();
            if (g_cur && !g_cur->exited) return 0;
        }
        /* idle hook 未重启进程: 停机 (gui_main 自身是死循环, 不会到这里) */
        for (;;) __asm__ volatile ("hlt");
        return 0;
    }

    /* ---- 阶段 6: GUI 窗口 syscall ----
     * 窗口号/控件号一律 1 基 (0 = 失败/无);
     * 控件全局编号 = 窗口序号*WM_MAX_CTRLS + 控件序号 + 1 (同 wm_sys_poll);
     * 文本一律 UTF-8 字节 (阶段 7 起, qithon 直传, 不再转 GB2312), 存内核静态池供 WM 渲染 */
    case SYS_win_create: {
        /* 槽位由 WM 统一预定 (优先复用废弃槽), 文本池用同一序号 */
        int widx = wm_alloc_slot();
        if (widx < 0) return 0;
        /* 标题先拷入该窗口的标题池 (空串=无框窗口; 拷贝失败也按空标题) */
        char *tp = g_wintitle[widx];
        if (copy_user_str(tp, (int)sizeof(g_wintitle[0]), (const char *)a1) < 0)
            tp[0] = 0;
        wm_window_t *w = wm_create_window(tp, (int)a2, (int)a3);
        if (!w) return 0;
        w->owner_pid = g_cur ? g_cur->pid : 0;   /* 阶段 8: 记属主 */
        return wm_win_index(w) + 1;
    }

    case SYS_win_title: {
        /* win_set_title(win, text): 窗口号 1 基 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return -1;
        int widx = (int)a1 - 1;
        if (copy_user_str(g_wintitle[widx], (int)sizeof(g_wintitle[0]),
                          (const char *)a2) < 0) return -1;
        w->title = g_wintitle[widx];
        wm_mark_dirty();
        return 0;
    }

    case SYS_win_size: {
        /* win_set_size(win, w, h): 重摆+标脏 (VM 随后重建布局) */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return -1;
        wm_resize(w, (int)a2, (int)a3);
        return 0;
    }

    case SYS_win_label: {
        /* win_label(win, x|(y<<12)|(size<<24), text) -> 控件号 1 基 (0=控件满)
         * 阶段 7: a2 高 8 位 pack 字号 (size=px, 0=默认); 低 24 位 x|y<<12 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return 0;
        int widx = (int)a1 - 1;
        int cidx = w->ctrl_count;
        if (cidx >= WM_MAX_CTRLS) return 0;
        if (copy_user_str(g_wintext[widx][cidx], (int)sizeof(g_wintext[0][0]),
                          (const char *)a3) < 0) return 0;
        int x = (int)(a2 & 0xFFF);
        int y = (int)((a2 >> 12) & 0xFFF);
        int px = (int)((a2 >> 24) & 0xFF);
        wm_add_label(w, x, y, g_wintext[widx][cidx], px);
        wm_mark_dirty();
        return widx * WM_MAX_CTRLS + cidx + 1;
    }

    case SYS_win_button: {
        /* win_button(win, x|(y<<12)|(w<<24)|(h<<36), text) -> 控件号 1 基
         * 12-13i 根因修复 (截图实锤: 登录/演示应用按钮横贯全屏+无文字):
         *   原拆宽 (a2>>24)&0xFFFFF 取 20 位 —— qithon 打包 h 在 <<36,
         *   h≥16 时其低 12 位挤进 w 解码空间: w=110,h=32 → 110|32<<12
         *   =131182px = 按钮拉到天边, 文字居中在屏外 = "没文字"。
         *   修: 与 input/image 一致按 12 位掩码 (x:12 y:12 w:12 h:12)。 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return 0;
        int widx = (int)a1 - 1;
        int cidx = w->ctrl_count;
        if (cidx >= WM_MAX_CTRLS) return 0;
        if (copy_user_str(g_wintext[widx][cidx], (int)sizeof(g_wintext[0][0]),
                          (const char *)a3) < 0) return 0;
        int x = (int)(a2 & 0xFFF);
        int y = (int)((a2 >> 12) & 0xFFF);
        int bw = (int)((a2 >> 24) & 0xFFF);
        if (bw < 30) bw = 30;
        wm_add_button(w, x, y, bw, 32, g_wintext[widx][cidx], 0, 0);
        wm_mark_dirty();
        return widx * WM_MAX_CTRLS + cidx + 1;
    }

    case SYS_win_settext: {
        /* win_set_text(ctrl, text): 控件号 1 基全局, 更新文本 (标签/按钮) */
        int cid = (int)a1 - 1;
        if (cid < 0) return -1;
        int widx = cid / WM_MAX_CTRLS;
        int cidx = cid % WM_MAX_CTRLS;
        wm_window_t *w = wm_win(widx);
        if (!w || cidx >= w->ctrl_count) return -1;
        if (copy_user_str(g_wintext[widx][cidx], (int)sizeof(g_wintext[0][0]),
                          (const char *)a2) < 0) return -1;
        w->ctrls[cidx].text = g_wintext[widx][cidx];
        wm_mark_dirty();
        return 0;
    }

    case SYS_win_poll: {
        /* 阶段 7: 渲染(字体/fb)切内核 CR3 —— poll 不碰用户内存, 仅读内核 BSS
         * 文本池 + 写 fb + 读字体缓存; 内核 CR3 身份映射覆盖 fb 与 initramfs 字体数据,
         * 字体用原始物理指针直访, 免 ramfs 窗口转换。返回前切回用户 CR3。
         * 阶段 8.2: 传调用者 pid —— 事件按属主路由, 多应用共存各拿各的输入。 */
        u64 saved_cr3 = read_cr3();
        wr_cr3(g_kernel_cr3);
        long r = wm_sys_poll(g_cur ? g_cur->pid : 0);
        wr_cr3(saved_cr3);
        return r;
    }

    case SYS_win_clear: {
        /* win_clear(win): 清空该窗口全部控件 (VM 侧布局/绑定自行复位) */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return -1;
        w->ctrl_count = 0;
        wm_mark_dirty();
        return 0;
    }

    case SYS_win_reset:
        /* 阶段 8: 只关属主自己的旧窗口 —— spawn 模型下他人的窗口
         * (如桌面背景) 不能被新进程顺手清掉 */
        wm_close_owner_windows(g_cur ? g_cur->pid : 0);
        wm_mark_dirty();
        return 0;

    case SYS_spawn: {
        /* 阶段 8: spawn(path, arg) -> 新 pid; 不替换不切换, 调度器随后投入。
         * 路径/参数先在用户 CR3 下拷出, 切内核 CR3 创建 (同 SYS_exec) */
        const char *upath = (const char *)a1;
        if ((u64)upath < USER_CODE_BASE || (u64)upath >= USER_CODE_END) return 0;
        static char kpath[256];
        static char karg[USER_ARG_MAX + 1];
        int pi = 0;
        while (pi < 255 && (u64)(upath + pi) < USER_CODE_END && upath[pi]) {
            kpath[pi] = upath[pi]; pi++;
        }
        kpath[pi] = 0;
        if (pi == 0) return 0;
        /* 9a (8.23): 普通用户 spawn 受可运行清单限制 (桌面点未授权图标被拒);
         *    先拷 arg 再检查 —— 目标应用在 arg, bin 是 qithon 运行时 */
        const char *uarg = (const char *)a2;
        {
            int ai2 = 0;
            static char karg2[USER_ARG_MAX + 1];
            if (uarg && (u64)uarg >= USER_CODE_BASE && (u64)uarg < USER_CODE_END) {
                while (ai2 < USER_ARG_MAX && (u64)(uarg + ai2) < USER_CODE_END && uarg[ai2]) {
                    karg2[ai2] = uarg[ai2]; ai2++;
                }
            }
            karg2[ai2] = 0;
            if (!perm_check_spawn(g_cur->uid, kpath, ai2 ? karg2 : 0)) {
                printk("[perm] deny spawn uid=%d target=%s\n", g_cur->uid,
                       ai2 ? karg2 : kpath);
                return -1;                /* 9a 续: -1=权限拒绝 (0=进程表满; 桌面弹 UAC) */
            }
        }
        int ai = 0;
        if (uarg && (u64)uarg >= USER_CODE_BASE && (u64)uarg < USER_CODE_END) {
            while (ai < USER_ARG_MAX && (u64)(uarg + ai) < USER_CODE_END && uarg[ai]) {
                karg[ai] = uarg[ai]; ai++;
            }
        }
        karg[ai] = 0;
        u64 saved_cr3 = g_cur->pml4_phys;
        wr_cr3(g_kernel_cr3);
        long newpid = proc_create_from_file_arg(kpath, ai ? karg : 0);
        wr_cr3(saved_cr3);
        if (newpid < 0) return 0;
        /* 阶段 8.10: 进程名改用脚本名 (任务管理器显示 "任务管理器" 而非全叫 qithon;
         * 取 arg basename 去目录去 .qbc 后缀, 截 23B) */
        if (ai) {
            proc_t *t = find_by_pid((int)newpid);
            if (t) {
                const char *base = karg;
                for (const char *p = karg; *p; p++)
                    if (*p == '/') base = p + 1;
                int bi = 0;
                while (base[bi] && base[bi] != '.') {
                    if (bi < 23) t->name[bi] = base[bi];
                    bi++;
                }
                if (bi > 23) bi = 23;
                t->name[bi] = 0;
            }
        }
        printk("[proc] spawn: pid %d ('%s') -> '%s' arg='%s' (pid %d)\n",
               g_cur->pid, g_cur->name, kpath, ai ? karg : "", (int)newpid);
        return newpid;
    }

    case SYS_check_child: {
        /* 阶段 8: check_child(pid) -> 0=运行中, 1=已退出, -1=无此进程 */
        proc_t *t = find_by_pid((int)a1);
        if (!t) return -1;
        return t->exited ? 1 : 0;
    }

    case SYS_win_paint: {
        /* 阶段 8: win_paint(win, color) 整窗涂色 (桌面背景) */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return -1;
        wm_paint_window(w, (u32)a2);
        return 0;
    }

    case SYS_ev_info:
        /* 阶段 8.1: 最近一次右键(-2)/空白点击(-3)的信息 (wm 锁存) */
        return (long)wm_ev_info();

    case SYS_win_close: {
        /* 阶段 8.1: 关闭自己的窗口 (右键菜单消亡); 他人窗口拒关 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return -1;
        if (w->owner_pid != (g_cur ? g_cur->pid : 0)) return -1;
        wm_close_window(w);
        return 0;
    }

    case SYS_win_at: {
        /* 阶段 8.1: 移动自己的窗口到 (x,y) (菜单弹出定位, 钳位屏幕内) */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return -1;
        if (w->owner_pid != (g_cur ? g_cur->pid : 0)) return -1;
        int x = (int)a2, y = (int)a3;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x + w->w > fb_width())  x = fb_width()  - w->w;
        if (y + w->h > fb_height()) y = fb_height() - w->h;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        w->x = x; w->y = y;
        wm_mark_dirty();
        return 0;
    }

    case SYS_screen:
        /* 阶段 8.1: 屏幕尺寸 (应用自适应布局): 宽 | 高<<16 */
        return (long)(fb_width() | (fb_height() << 16));

    case SYS_win_menuitem: {
        /* 阶段 8.2: 菜单项 (无边框/左对齐/按下高亮); 打包同 win_button, 高 30 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return 0;
        int widx = (int)a1 - 1;
        int cidx = w->ctrl_count;
        if (cidx >= WM_MAX_CTRLS) return 0;
        if (copy_user_str(g_wintext[widx][cidx], (int)sizeof(g_wintext[0][0]),
                          (const char *)a3) < 0) return 0;
        int x = (int)(a2 & 0xFFF);
        int y = (int)((a2 >> 12) & 0xFFF);
        int mw = (int)((a2 >> 24) & 0xFFFFF);
        if (mw < 40) mw = 40;
        wm_add_menuitem(w, x, y, mw, g_wintext[widx][cidx], 0);
        wm_mark_dirty();
        return widx * WM_MAX_CTRLS + cidx + 1;
    }

    case SYS_win_icon: {
        /* 阶段 8.2: 桌面图标 (色块缩略图+下方文字)。
         * a2 打包: x(12b) | y(12b) | 颜色(24b)<<24 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return 0;
        int widx = (int)a1 - 1;
        int cidx = w->ctrl_count;
        if (cidx >= WM_MAX_CTRLS) return 0;
        if (copy_user_str(g_wintext[widx][cidx], (int)sizeof(g_wintext[0][0]),
                          (const char *)a3) < 0) return 0;
        int x = (int)(a2 & 0xFFF);
        int y = (int)((a2 >> 12) & 0xFFF);
        u32 color = (u32)((a2 >> 24) & 0xFFFFFF);
        wm_add_icon(w, x, y, color, g_wintext[widx][cidx], 0);
        wm_mark_dirty();
        return widx * WM_MAX_CTRLS + cidx + 1;
    }

    case SYS_win_select:
        /* 阶段 8.2: 选中某控件高亮 (单击选中; 0=取消全部) */
        wm_select_ctrl((int)a1);
        return 0;

    case SYS_key_poll: {
        /* 阶段 8.5: 弹一个键盘事件给用户进程。
         * 返回: 0=无事件; 否则 type(8b) | key(8b)<<8 | ch(8b)<<16 |
         *            ctrl(1b)<<24 | shift(1b)<<25
         * 阶段 8.11: 按"顶层窗口属主"路由; 无窗口时谁 poll 谁拿。 */
        {
            long fp = wm_key_focus_pid();
            if (fp >= 0 && g_cur && fp != (long)g_cur->pid) return 0;
        }
        /* 12-13 观测: 本接口消费/CHAR 计数 (与 wm_poll_key_input 的 kd
         * 计数对比: 双方谁把 CHAR 拿走了; 破案后撤) */
        static long skey_pop = 0, skey_char = 0;
        skey_pop++;
        ps2_event_t ev;
        int got = ps2_pop_event(&ev);
        if (got && ev.type == PS2_EV_CHAR) skey_char++;
        if (skey_pop % 500 == 1)
            printk("[sk] pop=%d char=%d got=%d\n",
                   (int)skey_pop, (int)skey_char, got);
        if (!got) return 0;
        /* 12-13g: CHAR/退格且焦点输入框有效 -> 直接喂给输入框,
         * 不再返回用户态 (NWSHOW 无按键绑定时也只是丢弃;
         * 对账实锤 100 个 CHAR 全部被 q_key_poll 拿走丢弃) */
        if (wm_feed_key_input(g_cur ? (long)g_cur->pid : 0, &ev)) return 0;
        /* 10-31f: 壁纸态唤醒 —— 安全模式 + 属主无可见窗口 + 有最小化
         * 窗口: 键盘事件 = 还原。真锁屏态无最小化窗口,
         * 事件塞回队头照常给锁屏进程 (按键解锁语义不变)。 */
        if (wm_secure_active() && wm_secure_owner_windowless()) {
            if (wm_secure_restore_minimized()) return 0;
            ps2_push_back(&ev);
        }
        long r = (long)ev.type | ((long)ev.key << 8) |
                 ((long)(u8)ev.ch << 16) | ((long)ev.ctrl << 24) |
                 ((long)ev.shift << 25);
        return r;
    }

    case SYS_disk_ok:
        /* 阶段 8.6: FAT16 是否已挂载 */
        return fat16_ok();

    case SYS_disk_write: {
        /* 阶段 8.6: disk_write(name, buf, len) -> 0=成功 */
        char kname[16];
        if (copy_user_str(kname, (int)sizeof(kname),
                          (const char *)a1) < 0) return -1;
        long len = a3;
        if (len < 0 || len > (long)sizeof(g_disk_io)) return -1;
        if (len > 0 && !user_buf_ok((const void *)a2, (u64)len)) return -1;
        if (len > 0) kmemcpy(g_disk_io, (const void *)a2, (u64)len);
        return fat16_create(kname, g_disk_io, (u32)len);
    }

    case SYS_disk_read: {
        /* disk_read(name, buf, cap) -> 实际长度; -1=不存在, -2=放不下 */
        char kname[16];
        if (copy_user_str(kname, (int)sizeof(kname),
                          (const char *)a1) < 0) return -1;
        long cap = a3;
        if (cap < 0 || cap > (long)sizeof(g_disk_io)) return -1;
        if (cap > 0 && !user_buf_ok((const void *)a2, (u64)cap)) return -1;
        u32 rl = 0;
        int r = fat16_read_file(kname, g_disk_io, (u32)cap, &rl);
        if (r != 0) return r;
        if (rl > 0) kmemcpy((void *)a2, g_disk_io, rl);
        return (long)rl;
    }

    case SYS_disk_list:
        /* disk_list() -> 刷新缓存 + 返回根目录文件数 */
        g_disk_n = fat16_list(g_disk_ents, 64);
        return g_disk_n;

    case SYS_disk_item: {
        /* disk_item(idx, buf, cap) -> 文件大小; 名字写入 buf */
        long idx = a1;
        if (idx < 0 || idx >= g_disk_n) return -1;
        if (!user_buf_ok((const void *)a2, (u64)a3)) return -1;
        char *dst = (char *)a2;
        int i = 0;
        const char *src = g_disk_ents[idx].name;
        while (src[i] && i < (int)a3 - 1) { dst[i] = src[i]; i++; }
        dst[i] = 0;
        return (long)g_disk_ents[idx].size;
    }

    case SYS_disk_del: {
        /* 9a (8.23 续): disk_del(name83) -> 0/-1; 磁盘不可用/无此文件容错返 -1
         * (UAC 清中转请求用; 空盘不阻塞 UAC 流程) */
        static char knam[64];
        if (copy_user_str(knam, sizeof(knam), (const char *)a1) < 0) return -1;
        if (!fat16_ok()) return -1;
        return fat16_delete(knam);
    }


    case SYS_win_input: {
        /* 阶段 8.8: win_input(win, xywh) -> 控件号; 文本初始为空
         * a2 = x | y<<12 | w<<24 | h<<36; 点击获焦点, 焦点自动吃键盘 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return 0;
        int widx = (int)a1 - 1;
        int cidx = w->ctrl_count;
        if (cidx >= WM_MAX_CTRLS) return 0;
        g_wintext[widx][cidx][0] = 0;
        int x = (int)(a2 & 0xFFF);
        int y = (int)((a2 >> 12) & 0xFFF);
        int iw = (int)((a2 >> 24) & 0xFFF);
        int ih = (int)((a2 >> 36) & 0xFFF);
        if (iw < 20) iw = 20;
        if (ih < 16) ih = 32;
        wm_add_input(w, x, y, iw, ih, g_wintext[widx][cidx], 0);
        wm_mark_dirty();
        return widx * WM_MAX_CTRLS + cidx + 1;
    }

    case SYS_win_image: {
        /* 阶段 8.8: win_image(win, xywh+像素数, 像素ptr) -> 控件号
         * a2 = x | y<<12 | w<<24 | h<<36 | 像素数<<48 (≤16384=128×128, 16bit)
         * 像素 = RGBA u32 (A<<24|B<<16|G<<8|R); 字节数 = 像素数×4 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return 0;
        int widx = (int)a1 - 1;
        int cidx = w->ctrl_count;
        if (cidx >= WM_MAX_CTRLS) return 0;
        long npix = (a2 >> 48) & 0xFFFF;
        long blen = npix * 4;
        if (npix <= 0 || blen > 64 * 1024) return 0;
        if (!user_buf_ok((const void *)a3, (u64)blen)) return 0;
        static u32 imgbuf[64 * 1024 / 4];   /* 内核像素中转 (syscall 期间无重入) */
        kmemcpy(imgbuf, (const void *)a3, (u64)blen);
        int iw = (int)((a2 >> 24) & 0xFFF);
        int ih = (int)((a2 >> 36) & 0xFFF);
        if (iw < 1 || ih < 1 || (long)iw * ih * 4 != blen) return 0;
        int x = (int)(a2 & 0xFFF);
        int y = (int)((a2 >> 12) & 0xFFF);
        if (!wm_add_image(w, x, y, iw, ih, imgbuf, iw, ih, 0)) return 0;
        wm_mark_dirty();
        return widx * WM_MAX_CTRLS + cidx + 1;
    }

    case SYS_win_gettext: {
        /* 阶段 8.8: win_gettext(控件号, buf, cap) -> 文本长度 */
        const char *t = wm_ctrl_text((int)a1);
        if (!t) return -1;
        if (!user_buf_ok((const void *)a2, (u64)a3)) return -1;
        char *dst = (char *)a2;
        int i = 0;
        while (t[i] && i < (int)a3 - 1) { dst[i] = t[i]; i++; }
        dst[i] = 0;
        return i;
    }

    case SYS_ctrl_hover: {
        /* 阶段 8.14: ctrl_hover(控件号) -> 1=鼠标在控件内
         * (qithon 检测按钮 x 鼠标是否悬停在上边 语法; 切内核 CR3 查 WM 数据) */
        u64 saved_cr3 = read_cr3();
        wr_cr3(g_kernel_cr3);
        int r = wm_ctrl_hover((int)a1);
        wr_cr3(saved_cr3);
        return r;
    }

    case SYS_win_vscroll: {
        /* 阶段 8.15: vscroll(win, y|h<<12) -> 控件号; x 自动贴窗口右缘 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return 0;
        int y = (int)(a2 & 0xFFF);
        int h = (int)((a2 >> 12) & 0xFFF);
        if (h < 32) h = 32;
        if (!wm_add_vscroll(w, y, h, 0)) return 0;
        wm_mark_dirty();
        return (a1 - 1) * WM_MAX_CTRLS + (w->ctrl_count - 1) + 1;
    }

    case SYS_vscroll_get: {
        /* 阶段 8.15: vscroll_get(控件号) -> 当前滚动值 */
        u64 saved_cr3 = read_cr3();
        wr_cr3(g_kernel_cr3);
        int r = wm_vscroll_get((int)a1);
        wr_cr3(saved_cr3);
        return r;
    }

    case SYS_vscroll_set: {
        /* 阶段 8.15: vscroll_set(控件号, 最大值) —— 条目数变化时更新 */
        u64 saved_cr3 = read_cr3();
        wr_cr3(g_kernel_cr3);
        wm_vscroll_set((int)a1, (int)a2);
        wr_cr3(saved_cr3);
        return 0;
    }

    case SYS_vscroll_pos: {
        /* 阶段 8.15: vscroll_pos(控件号, 当前值) —— 列表重建后恢复滚动位置 */
        u64 saved_cr3 = read_cr3();
        wr_cr3(g_kernel_cr3);
        wm_vscroll_pos((int)a1, (int)a2);
        wr_cr3(saved_cr3);
        return 0;
    }

    case SYS_win_resizable: {
        /* 8.17: win_resizable(win, on) —— on=0 禁拉伸 (无最大化键/右键菜单项/
         * 右下角缩放/边缘双向箭头), on=1 开 (默认) */
        u64 saved_cr3 = read_cr3();
        wr_cr3(g_kernel_cr3);
        wm_set_resizable((int)a1 - 1, (int)a2);
        wr_cr3(saved_cr3);
        return 0;
    }

    case SYS_set_fontsize:
        /* 阶段 8.8: set_fontsize(px) -> 0=成功; 12-48 */
        wm_set_default_px((int)a1);
        return 0;

    case SYS_get_fontsize:
        /* 阶段 8.8: get_fontsize() -> 当前字号 */
        return (long)wm_get_default_px();

    case SYS_win_layer: {
        /* 阶段 8.8: win_layer(win, layer) 设窗口层级 0=普通 1=壁纸 2=图标 */
        wm_set_layer((int)a1 - 1, (int)a2);
        return 0;
    }

    case SYS_ps: {
        /* 阶段 8.9: ps() -> 刷新缓存, 返回存活进程数
         * 阶段 8.11: 首行加"内核"伪进程 (pid 0) —— 任务管理器可选中并
         * 结束内核 (用户钦点体验杀内核; kill(0) = kernel_suicide 崩溃死机) */
        g_ps_n = 0;
        {
            const char *kn = "NDNUTO内核";
            int k = 0;
            while (kn[k] && k < 23) { g_ps_name[0][k] = kn[k]; k++; }
            g_ps_name[0][k] = 0;
        }
        g_ps_pid[0] = 0;
        g_ps_n = 1;
        for (int i = 0; i < MAX_PROC; i++) {
            proc_t *p = &g_procs[i];
            if (p->used && !p->exited && g_ps_n < MAX_PROC) {
                g_ps_pid[g_ps_n] = p->pid;
                int k = 0;
                while (k < 23 && p->name[k]) {
                    g_ps_name[g_ps_n][k] = p->name[k]; k++;
                }
                g_ps_name[g_ps_n][k] = 0;
                g_ps_n++;
            }
        }
        return g_ps_n;
    }

    case SYS_ps_item: {
        /* 阶段 8.9: ps_item(idx, buf, cap) -> pid; 名字拷入 buf (可空) */
        int idx = (int)a1;
        if (idx < 0 || idx >= g_ps_n) return -1;
        char *dst = (char *)a2;
        if (dst && a3 > 0) {
            if (!user_buf_ok(dst, (u64)a3)) return -1;
            int i = 0;
            while (i < (int)a3 - 1 && g_ps_name[idx][i]) {
                dst[i] = g_ps_name[idx][i]; i++;
            }
            dst[i] = 0;
        }
        return g_ps_pid[idx];
    }

    case SYS_kill: {
        /* 阶段 8.9: kill(pid) -> 0=成功; -1=失败 (自杀/不存在/已退出)
         * 协作式: 目标只标 exited, 调度器不再选中; 窗口立即收尸;
         * 槽资源随复用由 proc_create 重建 (与自然退出同路径)。
         * 阶段 8.11: kill(0) = 结束内核 —— 用户明确要求体验"杀内核
         * 到底会怎么样": kernel_suicide 不返回 (红屏 + 故意 #PF 死机)。 */
        if (a1 == 0) { kernel_suicide(); return 0; }
        if (a1 < 0) return -1;
        proc_t *t = find_by_pid((int)a1);
        if (!t || t->exited || t == g_cur) return -1;
        t->exited = 1;
        wm_close_owner_windows(t->pid);
        printk("[sched] %s (pid %d) killed by %s (pid %d)\n",
               t->name, t->pid, g_cur ? g_cur->name : "?",
               g_cur ? g_cur->pid : -1);
        return 0;
    }

    /* ============ 阶段 9a (8.23): 用户与权限 (docs/USERS-PERM.md) ============ */
    case SYS_login: {
        /* login(name, pass) -> uid 或 -1 */
        static char kname[64], kpass[64];
        if (copy_user_str(kname,  sizeof(kname),  (const char *)a1) < 0) return -1;
        if (copy_user_str(kpass,  sizeof(kpass),  (const char *)a2) < 0) return -1;
        user_t *u = user_find(kname);
        if (!u || u_streq(u->pass, kpass) != 0) return -1;
        return u->uid;
    }

    case SYS_setuid: {
        /* setuid(name): uid0 可设任意; 其余只能设自己 (防提权) */
        static char kname[64];
        if (copy_user_str(kname, sizeof(kname), (const char *)a1) < 0) return -1;
        user_t *u = user_find(kname);
        if (!u) return -1;
        if (g_cur->uid != 0 && g_cur->uid != u->uid) return -1;
        g_cur->uid = u->uid;
        printk("[user] setuid: pid %d -> '%s' (uid %d)\n",
               g_cur->pid, u->name, u->uid);
        return 0;
    }

    case SYS_user_add: {
        /* user_add(name, pass, allowed_csv): 仅 uid0 */
        if (g_cur->uid != 0) { printk("[perm] deny user_add uid=%d\n", g_cur->uid); return -1; }
        static char kname[64], kpass[64], kapps[256];
        if (copy_user_str(kname, sizeof(kname), (const char *)a1) < 0) return -1;
        if (copy_user_str(kpass, sizeof(kpass), (const char *)a2) < 0) return -1;
        if (copy_user_str(kapps, sizeof(kapps), (const char *)a3) < 0) kapps[0] = 0;
        if (user_find(kname)) return -1;                  /* 重名 */
        int max_uid = 0;
        for (int i = 0; i < g_user_count; i++)
            if (g_users[i].uid > max_uid) max_uid = g_users[i].uid;
        int n0 = g_user_count;
        user_add_parsed(max_uid + 1, kname, kpass, kapps);
        if (g_user_count == n0) return -1;               /* 表满 */
        printk("[user] add '%s' (uid %d, 清单 %s)\n", kname, max_uid + 1,
               kapps[0] ? kapps : "(空)");
        return 0;
    }

    case SYS_user_del: {
        /* user_del(name): 仅 uid0; 不可删管理员 */
        if (g_cur->uid != 0) { printk("[perm] deny user_del uid=%d\n", g_cur->uid); return -1; }
        static char kname[64];
        if (copy_user_str(kname, sizeof(kname), (const char *)a1) < 0) return -1;
        user_t *u = user_find(kname);
        if (!u || u->uid == 0) return -1;
        int idx = (int)(u - g_users);
        for (int i = idx; i < g_user_count - 1; i++) g_users[i] = g_users[i + 1];
        g_user_count--;
        printk("[user] del '%s'\n", kname);
        return 0;
    }

    case SYS_user_count:
        return g_user_count;

    case SYS_user_item: {
        /* user_item(idx, buf, len) -> 写入用户名字节数; 越界 -1 */
        if (a1 < 0 || a1 >= g_user_count) return -1;
        if (!user_buf_ok((const void *)a2, (u64)a3 > NAME_LEN ? NAME_LEN : (u64)a3))
            return -1;
        const char *nm = g_users[a1].name;
        int n = 0;
        while (nm[n] && n < (int)a3 && n < NAME_LEN) { ((char *)a2)[n] = nm[n]; n++; }
        if (n < (int)a3) ((char *)a2)[n] = 0;
        return n;
    }

    case SYS_whoami: {
        /* whoami(buf, len) -> 当前用户名字节数 (无表时 uid0 -> "管理员") */
        if (!user_buf_ok((const void *)a1, (u64)a2 > NAME_LEN ? NAME_LEN : (u64)a2))
            return -1;
        const char *nm = "管理员";
        for (int i = 0; i < g_user_count; i++)
            if (g_users[i].uid == (g_cur ? g_cur->uid : 0)) nm = g_users[i].name;
        int n = 0;
        while (nm[n] && n < (int)a2 && n < NAME_LEN) { ((char *)a1)[n] = nm[n]; n++; }
        if (n < (int)a2) ((char *)a1)[n] = 0;
        return n;
    }

    case SYS_allow_count: {
        /* allow_count() -> 当前用户可运行应用条数; uid0 视为 1 条 "*" */
        if (g_cur->uid == 0) return 1;
        for (int i = 0; i < g_user_count; i++)
            if (g_users[i].uid == g_cur->uid) return g_users[i].allowed_n;
        return 0;
    }

    case SYS_allow_item: {
        /* allow_item(idx, buf, len) -> 写入应用路径字节数 */
        int uid = g_cur ? g_cur->uid : 0;
        user_t *u = 0;
        for (int i = 0; i < g_user_count; i++)
            if (g_users[i].uid == uid) { u = &g_users[i]; break; }
        if (uid == 0) {
            if (a1 != 0) return -1;
            if (!user_buf_ok((const void *)a2, (u64)a3 > 64 ? 64 : (u64)a3)) return -1;
            const char *s = "*";
            int n = 0;
            while (s[n] && n < (int)a3 && n < 64) { ((char *)a2)[n] = s[n]; n++; }
            if (n < (int)a3) ((char *)a2)[n] = 0;
            return n;
        }
        if (!u || a1 < 0 || a1 >= u->allowed_n) return -1;
        if (!user_buf_ok((const void *)a2, (u64)a3 > 64 ? 64 : (u64)a3)) return -1;
        const char *s = u->allowed[a1];
        int n = 0;
        while (s[n] && n < (int)a3 && n < 64) { ((char *)a2)[n] = s[n]; n++; }
        if (n < (int)a3) ((char *)a2)[n] = 0;
        return n;
    }

    case SYS_shutdown: {
        /* shutdown(): 仅 uid0; cli+hlt 关机 (v1: VM 直接停止响应) */
        if (g_cur->uid != 0) { printk("[perm] deny shutdown uid=%d\n", g_cur->uid); return -1; }
        printk("[user] shutdown by pid %d ('%s')\n", g_cur->pid, g_cur->name);
        __asm__ volatile("cli");
        for (;;) __asm__ volatile("hlt");
        return 0;
    }

    /* ---- 9a (8.23 续): UAC 提权 / 权限管理 / 控件几何 ---- */
    case SYS_priv_spawn: {
        /* priv_spawn(app, admin_pass, arg): 验证管理员口令 -> 以 uid0 spawn。
         * 普通用户点未授权图标 -> 桌面写 UAC_REQ.TXT -> UAC.jky 收口令调这里。 */
        static char kapp[256], kpass[64];
        if (copy_user_str(kapp, sizeof(kapp), (const char *)a1) < 0) return -1;
        if (copy_user_str(kpass, sizeof(kpass), (const char *)a2) < 0) return -1;
        user_t *admin = 0;
        for (int i = 0; i < g_user_count; i++)
            if (g_users[i].uid == 0) { admin = &g_users[i]; break; }
        if (!admin || u_streq(admin->pass, kpass) != 0) {
            printk("[perm] UAC 口令错误 (pid %d, 目标 %s)\n", g_cur->pid, kapp);
            return -1;
        }
        static char karg[USER_ARG_MAX + 1];
        const char *uarg = (const char *)a3;
        int ai = 0;
        if (uarg && (u64)uarg >= USER_CODE_BASE && (u64)uarg < USER_CODE_END) {
            while (ai < USER_ARG_MAX && (u64)(uarg + ai) < USER_CODE_END && uarg[ai]) {
                karg[ai] = uarg[ai]; ai++;
            }
        }
        karg[ai] = 0;
        u64 saved_cr3 = g_cur->pml4_phys;
        wr_cr3(g_kernel_cr3);
        int saved_uid = g_cur->uid;
        g_cur->uid = 0;                  /* 提权: 新进程继承 uid0 */
        long newpid = proc_create_from_file_arg(kapp, ai ? karg : 0);
        g_cur->uid = saved_uid;          /* 发起者自身不提权 */
        wr_cr3(saved_cr3);
        if (newpid < 0) return -1;
        proc_t *t = find_by_pid((int)newpid);
        if (t) {
            t->uid = 0;                  /* 双保险 (继承链已给, 显式钉死) */
            const char *base = ai ? karg : kapp;
            for (const char *p = base; *p; p++) if (*p == '/') base = p + 1;
            int bi = 0;
            while (base[bi] && base[bi] != '.') {
                if (bi < 23) t->name[bi] = base[bi];
                bi++;
            }
            if (bi > 23) bi = 23;
            t->name[bi] = 0;
        }
        printk("[perm] UAC 提权启动: pid %d ('%s') uid=0\n", (int)newpid, kapp);
        return newpid;
    }

    case SYS_perm_set: {
        /* perm_set(user, app, allow): 仅 uid0; 用户清单增/删应用 (属性窗) */
        if (g_cur->uid != 0) { printk("[perm] deny perm_set uid=%d\n", g_cur->uid); return -1; }
        static char kuser[64], kapp[256];
        if (copy_user_str(kuser, sizeof(kuser), (const char *)a1) < 0) return -1;
        if (copy_user_str(kapp, sizeof(kapp), (const char *)a2) < 0) return -1;
        user_t *u = user_find(kuser);
        if (!u || u->uid == 0) return -1;           /* 管理员全权, 不需清单 */
        int allow = (int)a3;
        int w = 0;                                   /* 删同基名旧条目 (jky/qbc 归一) */
        for (int i = 0; i < u->allowed_n; i++)
            if (!base_eq(u->allowed[i], kapp)) {
                u_scpy(u->allowed[w], u->allowed[i], 64);
                w++;
            }
        u->allowed_n = w;
        if (allow) {
            if (u->allowed_n >= MAX_ALLOW) return -1;
            u_scpy(u->allowed[u->allowed_n], kapp, 64);
            u->allowed_n++;
        }
        printk("[user] perm_set: '%s' %s '%s'\n", kuser,
               allow ? "允许" : "拒绝", kapp);
        return 0;
    }

    case SYS_perm_query: {
        /* perm_query(user, app) -> 1=允许 0=拒绝 (uid0 恒允许) */
        static char kuser[64], kapp[256];
        if (copy_user_str(kuser, sizeof(kuser), (const char *)a1) < 0) return 0;
        if (copy_user_str(kapp, sizeof(kapp), (const char *)a2) < 0) return 0;
        user_t *u = user_find(kuser);
        if (!u) return 0;
        if (u->uid == 0) return 1;
        for (int j = 0; j < u->allowed_n; j++)
            if (u->allowed[j][0] == '*' || base_eq(u->allowed[j], kapp)) return 1;
        return 0;
    }

    case SYS_ctrl_radius:
        return wm_ctrl_radius((int)a1, (int)a2);

    case SYS_ctrl_get_pos:
        return wm_ctrl_get_pos((int)a1);

    case SYS_ctrl_set_pos:
        return wm_ctrl_set_pos((int)a1, (int)a2, (int)a3);

    case SYS_secure_mode:
        /* 8.23d: secure_mode(1/0) —— 属主 = 调用进程 (UAC/锁屏专属) */
        return wm_secure_mode((int)a1 ? 1 : 0, g_cur ? g_cur->pid : 0);

    case SYS_mouse_pos:
        /* 8.23d: 鼠标位置 x|y<<12 (锁屏壁纸划动检测) */
        return wm_mouse_pos();

    case SYS_mouse_warp:
        /* 10-31i: 设鼠标位置(x,y) —— 锁屏手势解锁后光标归中 (exec 渲染
         * 断档期间手部余动聚合不再把光标顶到屏角, 用户观感"惯性") */
        wm_mouse_warp((int)a1, (int)a2);
        return 0;

    case SYS_win_textarea: {
        /* 12-14: 创建多行文本区 (记事本输入模块)
         * a2 打包: x(12b) | y(12b)<<12 | w(20b)<<24 | h(12b)<<44 */
        wm_window_t *w = wm_win((int)a1 - 1);
        if (!w) return 0;
        int x = (int)(a2 & 0xFFF);
        int y = (int)((a2 >> 12) & 0xFFF);
        int tw = (int)((a2 >> 24) & 0xFFFFF);
        int th = (int)((a2 >> 44) & 0xFFF);
        wm_ctrl_t *c = wm_add_textarea(w, x, y, tw, th, 0);
        if (!c) return 0;
        wm_mark_dirty();
        return wm_win_index(w) * WM_MAX_CTRLS + w->ctrl_count;
    }

    case SYS_sleep_ms: {
        /* 8.23f: 毫秒睡眠 —— hlt 等 IRQ0, 每 tick 查抢占 (10ms 粒度)。
         * 之前 稍等(ms) 实为纯 yield, 参数被无视 → 所有等待循环全速忙轮询,
         * guest 打满 vCPU (实测壁纸阶段烧宿主 107%) —— "VM 超级卡/键盘很久
         * 才被检测"的根因。 */
        long ms = a1;
        if (ms <= 0) {
            proc_t *next = pick_next(g_cur);
            if (next && next != g_cur) switch_to(next);
            return 0;
        }
        if (ms > 5000) ms = 5000;
        u64 start = g_tick_total;
        u64 need = (u64)(ms / 10);
        if (need == 0) need = 1;
        while ((s64)(g_tick_total - start) < (s64)need) {
            if (g_need_resched) {
                g_need_resched = 0;
                proc_t *next = pick_next(g_cur);
                if (next && next != g_cur) switch_to(next);
            }
            kthread_sched(g_tick_total);   /* 12-MT: hlt 间隙也喂线程 */
            __asm__ volatile("hlt");
        }
        return 0;
    }
    }
    printk("[sched] unknown syscall nr=%d from pid %d\n", (int)nr,
           g_cur ? g_cur->pid : -1);
    return -1;
}

/* 9a (8.23 续): 按 uid 查用户名 (wm 任务栏/开始菜单显示会话用户) */
const char *user_name_by_uid(int uid) {
    for (int i = 0; i < g_user_count; i++)
        if (g_users[i].uid == uid) return g_users[i].name;
    return 0;
}

/* 9a (8.23 续): 桌面进程的 uid (会话用户; 无桌面进程 -1)。
 * wm 注销/关机权限检查用 (开始菜单底部按钮)。 */
int proc_desktop_uid(void) {
    for (int i = 0; i < MAX_PROC; i++) {
        proc_t *p = &g_procs[i];
        if (p->used && !p->exited && u_streq(p->name, "桌面") == 0)
            return p->uid;
    }
    return -1;
}

/* 9a (8.23 续): 按进程名结束进程 (开始菜单"注销"杀桌面 -> idle 回登录)。
 * 返回 0=杀到; -1=无此进程。 */
int proc_kill_by_name(const char *name) {
    for (int i = 0; i < MAX_PROC; i++) {
        proc_t *p = &g_procs[i];
        if (p->used && !p->exited && u_streq(p->name, name) == 0) {
            p->exited = 1;
            wm_close_owner_windows(p->pid);
            printk("[proc] kill_by_name: '%s' (pid %d) -> 注销回登录\n",
                   name, p->pid);
            return 0;
        }
    }
    return -1;
}

/* 9a (8.23d): 内核 CR3 访问器 —— WM 在 syscall (用户 CR3) 上下文里
 * 要读 initramfs 物理区 (大开始菜单读 .jkl), 不切必 #PF 卡死。 */
u64 proc_kernel_cr3(void) { return g_kernel_cr3; }

/* 阶段 8: syscall 外壳 —— 返回值写回发起者帧 + 延迟抢占
 * 1) impl 全程运行在发起者的 g_cur/CR3/fd 表/用户指针上下文里;
 * 2) 返回值写进发起者帧的 rax 槽 (帧布局见 syscall_entry.S, ksp_saved+96)
 *    —— 抢占/切换后它恢复时拿到自己的返回值, rax 不再跨进程透传;
 * 3) PIT 抢占在调用完成之后才切 (yield/exit/exec 已自行切换的不再补切)。 */
long syscall_dispatch(long nr, long a1, long a2, long a3) {
    proc_t *self = g_cur;
    int do_resched = g_need_resched;   /* 先取走: impl 内切换后不重复消费 */
    g_need_resched = 0;
    long ret = syscall_dispatch_impl(nr, a1, a2, a3);
    if (self)
        *(u64 *)((u8 *)self->ksp_saved + 96) = (u64)ret;
    if (do_resched && g_cur == self && !self->exited) {
        proc_t *next = pick_next(self);
        if (next && next != self) switch_to(next);
    }
    return ret;
}

/* ---- 创建 / 启动 ---- */

int proc_create(const char *name, const u8 *bin, u64 size, const char *arg) {
    if (!name || !bin || !size) return -1;
    if (size > USER_CODE_LIMIT) {
        printk("[proc] ERR: %s binary too big (%u > %u, %d-page code limit)\n",
               name, (u32)size, (u32)USER_CODE_LIMIT, USER_CODE_PAGES);
        return -1;
    }

    proc_t *p = 0;
    for (int i = 0; i < MAX_PROC; i++)
        /* 阶段 8: 复用已退出且非当前的槽 (spawn 模型下反复启停应用不再漏槽) */
        if (!g_procs[i].used ||
            (g_procs[i].exited && &g_procs[i] != g_cur)) { p = &g_procs[i]; break; }
    if (!p) return -1;

    kmemset(p, 0, sizeof(*p));
    p->used = 1;
    p->pid  = g_next_pid++;
    p->uid  = g_cur ? g_cur->uid : 0;   /* 9a (8.23): uid 随父继承 (boot 首进程=0 管理员) */
    for (int i = 0; i < 23 && name[i]; i++) p->name[i] = name[i];
    p->name[23] = 0;

    /* 1) 进程地址空间 */
    p->pml4_phys = vmm_alloc_user_pml4();
    if (!p->pml4_phys) { p->used = 0; return -1; }

    /* 2) 代码区: USER_CODE_PAGES 页全量分配+映射+清零 (静态帧表, 内核单线程无重入)
     *    8.14: +1 页 = 参数页 (挪出代码区, qithon BSS 涨不再踩参数) */
    static u64 cf[USER_CODE_PAGES + 1];
    int const frames = USER_CODE_PAGES + 1;    /* 代码区 + 参数页 */
    for (int i = 0; i < frames; i++) cf[i] = 0;
    int ok = 1;
    for (int i = 0; i < frames && ok; i++) {
        cf[i] = pmm_alloc_frame();
        if (!cf[i]) {
            for (int j = 0; j < i; j++) pmm_free_frame(cf[j]);
            ok = 0;
        }
    }
    if (ok)
        for (int i = 0; i < frames && ok; i++)
            if (vmm_map_user_page(p->pml4_phys, USER_CODE_BASE + i * 4096ULL,
                                  cf[i])) ok = 0;
    u64 magic = 0;
    if (ok) {
        for (int i = 0; i < frames; i++) kmemset((void *)cf[i], 0, 4096);
        /* 拷贝二进制 (bin 在 initramfs 身份映射区, 连续; 跨页拷贝) */
        for (u64 off = 0; off < size; off += 4096) {
            u64 pg = off / 4096;
            u64 chunk = size - off;
            if (chunk > 4096) chunk = 4096;
            kmemcpy((void *)(cf[pg] + (off & 0xFFFULL)), bin + off, chunk);
        }
        /* 隔离魔数: 参数页页尾 (pid 编码, 每进程不同) */
        magic = 0x30303030ULL | ((u64)(p->pid & 0xFF) << 24) |
                ('G' << 16) | ('R' << 8) | 'P';
        *(volatile u64 *)(cf[USER_CODE_PAGES] + 4088) = magic;
        /* 阶段 6/8.14: 参数页 (代码区下一页) 页首写 argv 字符串
         * (boot/exec 传脚本路径; 页已清零, 不写则首字节为 0 = 无参数) */
        if (arg) {
            char *ap = (char *)cf[USER_CODE_PAGES];
            int ai = 0;
            while (arg[ai] && ai < USER_ARG_MAX) { ap[ai] = arg[ai]; ai++; }
            ap[ai] = 0;
            /* 10-16 临时诊断: pid1 跑到 demo.jky (参数页读出空), 回写验证 */
            printk("[proc] DBG arg页=%x len=%d 首字节=%02x '%s'\n",
                   (u32)cf[USER_CODE_PAGES], ai, (u8)ap[0], ap);
        }
        p->code_frame = cf[0];
    }
    if (!ok) {
        printk("[proc] ERR: code alloc/map failed for %s\n", p->name);
        p->used = 0;
        return -1;
    }

    /* 3) 用户栈: USER_STACK_PAGES 页 */
    static u64 sf[USER_STACK_PAGES];
    for (int i = 0; i < USER_STACK_PAGES; i++) sf[i] = 0;
    ok = 1;
    for (int i = 0; i < USER_STACK_PAGES && ok; i++) {
        sf[i] = pmm_alloc_frame();
        if (!sf[i]) {
            for (int j = 0; j < i; j++) pmm_free_frame(sf[j]);
            ok = 0;
        }
    }
    for (int i = 0; i < USER_STACK_PAGES && ok; i++) {
        kmemset((void *)sf[i], 0, 4096);
        if (vmm_map_user_page(p->pml4_phys, USER_STACK_BASE + i * 4096ULL,
                              sf[i])) ok = 0;
    }
    if (!ok) {
        printk("[proc] ERR: stack alloc/map failed for %s\n", p->name);
        for (int i = 0; i < USER_CODE_PAGES; i++) if (cf[i]) pmm_free_frame(cf[i]);
        p->used = 0;
        return -1;
    }
    p->ustack_frame = sf[USER_STACK_PAGES - 1];

    /* 4.5) 内核窗口映射 —— 用户 CR3 下 syscall 要访问的物理区:
     *      a) initramfs -> 固定虚拟地址 RAMFS_WINDOW_BASE (ramfs_read 用)
     *      b) GOP 帧缓冲 -> 按原地址身份映射 (fb 直写物理地址当虚拟地址)
     *      均为 supervisor 权限 (无 US): 内核态可写, 用户态访问 #PF,
     *      保持地址空间隔离。
     *      不能依赖内核页表: 用户 PML4 只共享内核高半区, 低物理区的
     *      身份映射不在这张表里 (阶段 5 initramfs / 阶段 6 fb 两次实测 #PF) */
    if (g_initramfs_phys && g_initramfs_size) {
        u64 ia = g_initramfs_phys & ~0xFFFULL;
        u64 ia_end = (g_initramfs_phys + g_initramfs_size + 0xFFFULL) & ~0xFFFULL;
        for (u64 pg = ia; pg < ia_end; pg += 4096)
            vmm_map_page(p->pml4_phys, RAMFS_WINDOW_BASE + (pg - ia), pg, 0);
    }
    if (fb_phys() && fb_span()) {
        u64 fa = fb_phys() & ~0xFFFULL;
        u64 fa_end = (fb_phys() + fb_span() + 0xFFFULL) & ~0xFFFULL;
        for (u64 pg = fa; pg < fa_end; pg += 4096)
            vmm_map_page(p->pml4_phys, pg, pg, 0);
    }

    /* 5) 内核栈顶 + 预置首次调度现场 (iret 帧, 与 syscall_entry.S 一致):
     * 高→低: [SS][RSP][RFLAGS][CS][RIP][rax][rbx][rbp][r12-r15][rdi][rsi][rdx][r8][r9][r10]
     * 共 18 槽 (13 通用 + 5 iret); restore/proc_launch pop 13 个通用寄存器后 iretq 弹回 ring3。
     * CS/SS 手写 0x1B/0x23 (STAR/sysret 装载实测异常, 见 syscall_entry.S 注释) */
    p->ksp_entry = (u64)&p->kstack[PROC_KSTACK_U64];
    {
        u64 *sp = (u64 *)p->ksp_entry;
        *--sp = 0x23;                 /* SS: 用户数据段 | RPL3 */
        *--sp = USER_STACK_TOP - 8;   /* 用户 rsp: ≡8 (mod 16) —— 模拟"被 call
                                       * 调用"的函数入口约定, SSE 对齐指令依赖 */
        *--sp = 0x202;                /* 用户 rflags (IF=1) */
        *--sp = 0x1B;                 /* CS: 用户代码段 | RPL3 */
        *--sp = USER_CODE_BASE;       /* 用户 rip (iret 目标) */
        *--sp = 0;                    /* rax (阶段 8: 帧内 rax 槽, 同 syscall_entry.S) */
        *--sp = 0;                    /* rbx */
        *--sp = 0;                    /* rbp */
        *--sp = 0;                    /* r12 */
        *--sp = 0;                    /* r13 */
        *--sp = 0;                    /* r14 */
        *--sp = 0;                    /* r15 */
        *--sp = 0;                    /* rdi */
        *--sp = 0;                    /* rsi */
        *--sp = 0;                    /* rdx */
        *--sp = 0;                    /* r8 */
        *--sp = 0;                    /* r9 */
        *--sp = 0;                    /* r10 */
        p->ksp_saved = (u64)sp;        /* 首次被调度时从这里恢复 */
    }

    printk("[proc] created %s pid=%d: pml4=%x code=%upages stack=%upages "
           "magic=%x\n", p->name, p->pid, (u32)p->pml4_phys,
           USER_CODE_PAGES, USER_STACK_PAGES, (u32)magic);
    return p->pid;
}

void proc_syscall_init(void) {
    g_kernel_cr3 = read_cr3();

    /* EFER (0xC0000080): 置 SCE 位开启 SYSCALL/SYSRET */
    u32 lo, hi;
    rdmsr(0xC0000080, &lo, &hi);
    wrmsr(0xC0000080, lo | 1, hi);

    /* STAR (0xC0000081): [63:48]=SYSRET 段, [47:32]=SYSCALL 段。
     * 注: 阶段 6 起 ring3 返回已改用 iretq (手写 CS/SS), STAR 仅供
     * `syscall` 入口段 ([47:32]=0x08) 使用; [63:48] 保留 0x1B 以备万一
    wrmsr(0xC0000081, 0x00000000u, 0x001B0008u);

    /* LSTAR (0xC0000082): 入口地址 */
    u64 entry = (u64)(u64 *)syscall_entry;
    wrmsr(0xC0000082, (u32)entry, (u32)(entry >> 32));

    /* SFMASK (0xC0000084): 进入内核屏蔽 IF */
    wrmsr(0xC0000084, 0x200, 0);

    printk("[proc] syscall ready: LSTAR=%p EFER.SCE=1 kernel-cr3=%x\n",
           (void *)(u64 *)syscall_entry, (u32)g_kernel_cr3);
}

void proc_run_all(void) {
    proc_t *p = pick_next(0);
    if (!p) {
        printk("[sched] no process to run\n");
        return;
    }
    printk("[sched] entering ring3: pid=%d (%s) entry=0x400000\n",
           p->pid, p->name);
    g_cur = p;
    g_cur_ksp_entry = p->ksp_entry;
    g_cur_ksp_saved = p->ksp_saved;
    /* 首跳与 yield 切换统一: 恢复预置现场 (无访存, 不依赖当前栈) */
    proc_launch(p->pml4_phys, p->ksp_saved);
    /* 不应到达这里 */
    for (;;) __asm__ volatile ("hlt");
}

/* PIT IRQ0 定时回调: 每 TICKS_PER_SLICE 次 tick 设抢占标志 */
void pit_irq0_tick(void) {
    g_tick_total++;                      /* 阶段 6: 单调累计, SYS_time 用 */
    g_tick_count++;
    if (g_tick_count >= PIT_TICKS_PER_SLICE) {
        g_tick_count = 0;
        g_need_resched = 1;
    }
}

/* 阶段 8.10: 输入 IRQ 通知 —— 键盘/鼠标事件到达时立即标记抢占,
 * 当前进程的下一次 syscall 边界就让出 CPU (键盘响应不再等满时间片)。
 * 由 isr.c 在 IRQ1/IRQ12 后调用。 */
void proc_wake_hint(void) {
    g_need_resched = 1;
}
