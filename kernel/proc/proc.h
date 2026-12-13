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

#ifndef KERNEL_PROC_H
#define KERNEL_PROC_H

#include "../../include/handoff.h"

/* ---- 进程 / 调度 / 系统调用 (M2, 协作式)  [阶段 2] ---- */

/* 系统调用号 (用户程序 rax 传参) */
#define SYS_write   0    /* write(fd=1, buf, len) -> 串口输出, 返回 len */
#define SYS_yield   1    /* yield() 让出 CPU 给下一进程 */
#define SYS_getpid  2    /* getpid() 返回 pid */
#define SYS_exit    3    /* exit(code) 结束进程; code=1 请求"回桌面"(不重启文件管理器);
                          * 最后一个进程退出后走 idle hook */
#define SYS_open   10    /* open(path) -> fd (>=0) 或 -1 */
#define SYS_read   11    /* read(fd, buf, len) -> 实际读取字节数, 0=EOF, -1=错误 */
#define SYS_close  12   /* close(fd) -> 0 或 -1 */
#define SYS_exec   13   /* exec(path, arg) -> 从 ramfs 加载程序替换当前进程;
                          * arg(可空) 拷入新进程参数页; 0=成功, -1=失败 */

/* ---- 阶段 6: 目录列举 / 时间 ---- */
#define SYS_dir_select 14 /* dir_select(prefix) -> 条目数; 内核记住前缀 */
#define SYS_dir_fetch  15 /* dir_fetch(idx, buf, len) -> 写入字节数; idx 越界 -1 */
#define SYS_time       16 /* time() -> PIT tick 累计数 (~10ms/单位, 单调) */

/* ---- 阶段 6: GUI 窗口 syscall (文本一律 GB2312 字节, 由 VM 转换) ----
 * 坐标打包进一个参数 (syscall 只有 3 个传参):
 *   label:   a2 = x | (y<<12)
 *   button:  a2 = x | (y<<12) | (w<<24), 高固定 24
 * 控件全局编号 = 窗口序号*16 + 控件序号 + 1 (1 基, 同 wm_sys_poll) */
#define SYS_win_create  20 /* win_create(title, w, h) -> 窗口号(1基), 0=满 */
#define SYS_win_title   21 /* win_set_title(win, text) */
#define SYS_win_size    22 /* win_set_size(win, w, h) (居中重摆, 重建布局用) */
#define SYS_win_label   23 /* win_label(win, xy, text) -> 控件号(1基), 0=满 */
#define SYS_win_button  24 /* win_button(win, xyw, text) -> 控件号(1基), 0=满 */
#define SYS_win_settext 25 /* win_set_text(ctrl, text) 更新控件文本 */
#define SYS_win_poll    26 /* win_poll() -> 被点击控件号(1基), 0=无 (泵输入+重绘) */
#define SYS_win_clear   27 /* win_clear(win) 清空该窗口全部控件 */
#define SYS_win_reset   28 /* win_reset() 重置整个 WM (进程启动时清旧窗口) */

/* ---- 阶段 8: 桌面环境 ---- */
#define SYS_spawn       29 /* spawn(path, arg) -> 新进程 pid(>0), 0=满/失败;
                             * 不替换当前进程, 不立即切换, 调度器随后投入 */
#define SYS_check_child 30 /* check_child(pid) -> 0=仍在运行, 1=已退出, -1=无此进程 */
#define SYS_win_paint   31 /* win_paint(win, color) 把窗口客户区整块涂色 (桌面背景) */

/* ---- 阶段 8.1: 桌面右键菜单 ---- */
#define SYS_ev_info     32 /* ev_info() -> win(8b,1基,0=无)|x(12b)<<8|y(12b)<<20
                             * (最近一次右键/空白点击, wm 锁存) */
#define SYS_win_close   33 /* win_close(win) 关闭自己的窗口 (菜单消亡, 槽可复用) */
#define SYS_win_at      34 /* win_at(win, x, y) 移动自己的窗口 (含屏幕内钳位) */
#define SYS_screen      35 /* screen() -> 宽 | 高<<16 (应用自适应布局) */

/* ---- 阶段 8.2: 桌面 v2 视觉 ---- */
#define SYS_win_menuitem 36 /* 菜单项 (无边框/左对齐/按下高亮); 打包同 win_button */
#define SYS_win_icon     37 /* 桌面图标: a2=x|y<<12|color<<24, a3=文字 */
#define SYS_win_select   38 /* 选中某控件高亮 (单击选中; 0=取消全部) */
#define SYS_key_poll     39 /* 阶段 8.5: 弹一个键盘事件; 返回 type|key<<8|ch<<16|
                             * ctrl<<24|shift<<25; 0=无事件 */

/* ---- 阶段 8.6: 磁盘 FAT16 文件操作 (记事本保存/壁纸上传/布局持久化地基) ---- */
#define SYS_disk_ok      40 /* disk_ok() -> 1=FAT16 已挂载, 0=不可用 */
#define SYS_disk_write   41 /* disk_write(name, buf, len) -> 0=成功, -1=失败 */
#define SYS_disk_read    42 /* disk_read(name, buf, cap) -> 实际长度;
                             * -1=不存在, -2=放不下 */
#define SYS_disk_list    43 /* disk_list() -> 刷新缓存, 返回根目录文件数 */
#define SYS_disk_item    44 /* disk_item(idx, buf, cap) -> 文件大小; 名字写入 buf */

/* ---- 阶段 8.8: .jui 界面控件 ---- */
#define SYS_win_input    45 /* win_input(win, xyw打包|h<<12) -> 控件号; 点击获焦点自动吃键盘 */
#define SYS_win_image    46 /* win_image(win, xywh, 像素ptr, 字节len) -> 控件号 (≤128×128) */
#define SYS_win_gettext  47 /* win_gettext(控件号, buf, cap) -> 拷入控件文本长度 */

/* ---- 阶段 8.8: 设置 (全局字号缩放) ---- */
#define SYS_set_fontsize 48 /* set_fontsize(px) -> 0=成功; 12-48 范围 */
#define SYS_get_fontsize 49 /* get_fontsize() -> 当前全局字号 */
#define SYS_win_layer    50 /* win_layer(win, layer) 设窗口层级 0/1/2 */

/* ---- 阶段 8.9: 任务管理器 (进程列举/终止) ---- */
#define SYS_ps           51 /* ps() -> 刷新缓存, 返回存活进程数 */
#define SYS_ps_item      52 /* ps_item(idx, buf, cap) -> 该进程 pid;
                              * 名字拷入 buf (buf 空=只要 pid); 越界 -1 */
#define SYS_kill         53 /* kill(pid) -> 0=成功; -1=失败 (自杀/不存在/已退出) */

/* ---- 阶段 8.14: 检测按钮 (qithon 检测按钮 x 鼠标是否悬停在上边) ---- */
#define SYS_ctrl_hover   54 /* ctrl_hover(ctrl_id) -> 1=鼠标在控件内, 0=否 */

/* ---- 阶段 8.15: 垂直滚动条 (文件管理器列表滚动用) ---- */
#define SYS_win_vscroll  55 /* vscroll(win, y|h<<12) -> 控件号 (x 自动贴窗口右缘) */
#define SYS_vscroll_get  56 /* vscroll_get(ctrl) -> 当前滚动值 */
#define SYS_vscroll_set  57 /* vscroll_set(ctrl, vmax) 设最大值 (当前值同步钒位) */
#define SYS_vscroll_pos  58 /* vscroll_pos(ctrl, value) 设当前值 (列表重建后恢复) */
#define SYS_win_resizable 59 /* 8.17: win_resizable(win, on) 设可拉伸 (0=禁, 1=开) */

/* ---- 阶段 9a (8.23): 用户与权限 (设计见 docs/USERS-PERM.md; 号段 60-69) ----
 * 用户表内存态 (boot 种子 /etc/用户.jky, 运行时可改重启丢失; 持久化属 9b);
 * proc_t.uid 随 spawn/exec 继承; 普通用户受可运行应用清单限制 */
#define SYS_login        60 /* login(name, pass) -> uid(>=0) 或 -1 */
#define SYS_setuid        61 /* setuid(name) -> 0 或 -1; 仅 uid0 可设任意, 其余只能设自己 */
#define SYS_user_add      62 /* user_add(name, pass, allowed_csv) -> 0/-1; 仅 uid0 */
#define SYS_user_del      63 /* user_del(name) -> 0/-1; 仅 uid0; 不可删管理员 */
#define SYS_user_count    64 /* user_count() -> 用户数 (登录界面/用户管理列用户用) */
#define SYS_user_item     65 /* user_item(idx, buf, len) -> 写入用户名字节数; 越界 -1 */
#define SYS_whoami        66 /* whoami(buf, len) -> 写入当前用户名字节数 */
#define SYS_allow_count   67 /* allow_count() -> 当前用户可运行应用条数 ("*"=全部) */
#define SYS_allow_item    68 /* allow_item(idx, buf, len) -> 写入应用路径字节数 */
#define SYS_shutdown      69 /* shutdown() -> 仅 uid0; cli+hlt 关机 */

/* ---- 9a (8.23 续): UAC 提权 / 属性窗权限管理 / 控件几何 ---- */
#define SYS_priv_spawn    70 /* priv_spawn(app, admin_pass) -> pid/-1; 验证管理员口令后
                                 * 以 uid0 spawn (普通用户点未授权图标 -> UAC 链提权) */
#define SYS_perm_set      71 /* perm_set(user, app, allow) -> 0/-1; 仅 uid0; 清单增/删 */
#define SYS_perm_query    72 /* perm_query(user, app) -> 1=允许 0=拒绝 (属性窗按用户显示) */
#define SYS_ctrl_radius   73 /* ctrl_radius(ctrl, r) 设控件圆角 (0=直角; .jui radius=N 链) */
#define SYS_ctrl_get_pos  75 /* ctrl_get_pos(ctrl) -> x | y<<12 (控件几何查询) */
#define SYS_ctrl_set_pos  76 /* ctrl_set_pos(ctrl, x, y) 移动控件 (桌面布局/图标定位) */
#define SYS_disk_del     80 /* 9a (8.23 续): disk_del(name83) -> 0/-1 (UAC 清中转请求; 45~79 已占) */
#define SYS_secure_mode  77 /* 8.23d: secure_mode(1/0) —— UAC/锁屏安全模式:
                              * 全屏纯黑 + 任务栏/壁纸/浮层隐藏 + 仅属主进程窗口可操作可显示;
                              * 属主=调用进程 (拉起它的 UAC/锁屏专属, 关闭即复原) */
#define SYS_mouse_pos    78 /* 8.23d: mouse_pos() -> x | y<<12 (锁屏壁纸检测鼠标划动) */
#define SYS_mouse_warp   81 /* 10-31i: mouse_warp(x,y) 光标归中 (锁屏手势解锁后, exec 断档期间
                              * 余动聚合不再顶到屏角; 79=sleep_ms, 80=disk_del 已占) */
#define SYS_sleep_ms     79 /* 8.23f: sleep_ms(ms) —— hlt 到点+每 tick 查 need_resched;
                              * 根治全速空转烧宿主 CPU (壁纸 107% 卡顿/稍等(ms) 忙轮询) */
#define SYS_win_textarea 82 /* 12-14: win_textarea(win, x|(y<<12)|(w<<24)|(h<<36)) -> 控件号;
                              * 多行文本区: 自动换行+视口滚动+回车/退格 (记事本) */

/* 内核 tick 计数 (wm.c 画时钟用) */
u64 proc_tick_total(void);

/* 阶段 8.10: 输入到达唤醒调度 (isr.c 键鼠 IRQ 后调; 立即标记抢占提速键盘响应) */
void proc_wake_hint(void);

/* PIT IRQ0 定时回调 (isr.c IRQ0 后调; 每 TICKS_PER_SLICE 次 tick 设抢占标志) */
void pit_irq0_tick(void);

/* ---- 用户地址空间布局 (阶段 5: 多页程序) ----
 * 代码区 192 页 = 768KB @ 0x400000, 放得下 qithon 解释器等大运行时;
 * 程序文件尺寸上限 = 192 页 (参数页已挪出代码区, 见下方 8.14 注) */
#define USER_CODE_BASE   0x400000ULL
#define USER_CODE_PAGES  192    /* 阶段 8.14: 192页=768KB —— 8.13/8.14 新语法把
                                 * qithon BSS 顶爆 128 页上限 (启动即 #PF@0x480000),
                                 * 扩 64 页给解释器留增长空间 (商店等大应用) */
#define USER_CODE_END    (USER_CODE_BASE + (USER_CODE_PAGES * 4096ULL))
#define USER_CODE_LIMIT  (USER_CODE_PAGES * 4096ULL)   /* 整区可用 (参数页已挪出) */
#define USER_STACK_TOP   0x70000000ULL
#define USER_STACK_PAGES 8                       /* 用户栈 32KB (解释器递归用) */
#define USER_STACK_BASE  (USER_STACK_TOP - (USER_STACK_PAGES * 4096ULL))

/* ---- 阶段 6/8.14: 进程参数页 ----
 * 8.14 起挪出代码区: 固定在代码区末尾的下一页 (= 0x400000 + 192页
 * = 0x4C0000)。之前放代码区最后一页 (0x47F000) —— qithon BSS 一涨
 * 就踩掉参数 (桌面进程读到垃圾路径跑成 demo.jky, 无限崩溃重启循环
 * 耗尽内存)。
 * ⚠ USER_CODE_PAGES 再改时, apps/qithon.c 里 argp 的硬编码必须同步!
 * (曾两处错位 32 页, qithon 读全零页误判无参数, 全桌面跑成 demo.jky)
 * 页首放 exec/boot 传入的参数字符串 (如 qithon 脚本路径), 上限 255B;
 * 页尾 4088 处是隔离魔数。代码区 192 页满可用, 与参数页互不冲突。 */
#define USER_ARG_PAGE  (USER_CODE_BASE + (USER_CODE_PAGES * 4096ULL))
#define USER_ARG_MAX   255

typedef void (*proc_idle_hook_t)(void);   /* 全部进程退出后的内核续点 (如 GUI) */

void proc_syscall_init(void);             /* 配置 SYSCALL MSR + 保存内核 CR3 */
int  proc_create(const char *name, const u8 *bin, u64 size, const char *arg);
                                         /* 从二进制创建用户进程 (多页); arg 可空 */
int  proc_create_from_file(const char *path);  /* 从 ramfs 文件创建用户进程; 返回 pid */
int  proc_create_from_file_arg(const char *path, const char *arg);
                                          /* 同上 + 写参数页 (exec/boot 传脚本路径) */
long proc_spawn_app(const char *qbc);     /* 8.15: 内核态安全 spawn qithon 应用
                                           * (WM 开始菜单用); 相对名补 /apps/ 前缀 */
void proc_run_all(void);                  /* 启动调度 (首跳 ring3); 不返回 */
void proc_set_idle_hook(proc_idle_hook_t hook);  /* 全部退出后的续点 */

/* 阶段 6: 全部进程退出后重启带参进程 (如文件管理器)。
 * 成功则直接切入新进程并返回 0 —— 调用方 (idle hook) 必须立即 return,
 * 汇编按 g_cur_ksp_saved 恢复新进程现场; 失败返回 -1 (调用方走兜底) */
long proc_restart_with_arg(const char *path, const char *arg);

/* 阶段 6: 最近一次 exit 是否请求"回桌面" (SYS_exit code==1) */
int  proc_exit_to_desktop(void);

/* 阶段 9a (8.23): 用户表初始化 —— 解析 /etc/用户.jky 种子 (ramfs 只读,
 * 行式 "uid:名:口令:可运行清单"; 运行时增删改在内存, 重启丢失, 9b 补持久化)。
 * 无种子文件时保底内置管理员 (uid 0 无口令全权限)。 */
void user_init(const char *path);

/* 8.23d: 内核 CR3 访问器 (WM 在用户 CR3 下读 initramfs 物理区用; 不切必 #PF) */
u64 proc_kernel_cr3(void);

/* 9a (8.23 续): 按 uid 查用户名 (无则 0); 桌面进程 uid (无则 -1)。
 * 供 wm 任务栏/开始菜单显示会话用户。 */
const char *user_name_by_uid(int uid);
int  proc_desktop_uid(void);

#endif
