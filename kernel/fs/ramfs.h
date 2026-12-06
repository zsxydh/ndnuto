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

#ifndef KERNEL_RAMFS_H
#define KERNEL_RAMFS_H

#include "../../include/handoff.h"

/* ---- Ramfs (内存文件系统, ustar tar 解析) ----
 * 从 initramfs 物理内存解析 ustar tar, 构建内存文件表。
 * 文件数据不拷贝, 直接指向 initramfs 内存 (身份映射可读)。
 * 用户态通过 syscall open/read/close 访问文件。 */

#define RAMFS_MAX 128
#define RAMFS_MAX_FD 8   /* 每进程最多 8 个打开的文件描述符 */

typedef struct {
    char name[256];
    const u8 *data;
    u64  size;
} ramfs_entry_t;

extern ramfs_entry_t g_ramfs[RAMFS_MAX];
extern u32 g_ramfs_count;
extern u64 g_initramfs_phys;   /* initramfs 物理地址 (mount 时记录) */
extern u64 g_initramfs_size;   /* initramfs 总大小 */

/* initramfs 内核窗口: 用户页表里把 initramfs 映射到该固定虚拟地址
 * (supervisor 权限, 无 US)。作用: 用户 CR3 下内核 syscall 读文件。
 * 不能 1:1 映射 —— initramfs 物理区 (如 0x428000) 可能落在用户代码区
 * (0x400000 起 128 页) 内, 1:1 会把用户页覆盖成只读 (2026-10-01 实测
 * qithon 写 .bss 时 #PF@0x428CE0, err=0x7)。 */
#define RAMFS_WINDOW_BASE 0x60000000ULL

/* initramfs 内物理地址 -> 用户页表内核窗口虚拟地址 (ramfs_read 用) */
const u8 *ramfs_window_ptr(const u8 *phys_ptr);

void ramfs_mount(const u8 *base, u64 total);
const ramfs_entry_t *ramfs_lookup(const char *path);

/* ---- 阶段 6: 目录列举 (initramfs 是扁平命名空间, 用前缀模拟目录) ----
 * 条目 = 前缀匹配后的剩余部分; 剩余含 '/' 的是子文件夹 (首次出现
 * 位置去重, 名字保留尾部 '/'), 否则是文件。扫描按 g_ramfs 顺序。
 * 例: 前缀 ""  -> "apps/" "boot/"; 前缀 "apps/" -> 7 个文件名。 */

/* 统计 prefix 下的条目数 */
int ramfs_dir_count(const char *prefix);

/* 取 prefix 下第 idx 个条目名 (拷入 buf, 截断到 buflen-1);
 * 返回写入字节数, idx 越界返回 -1 */
int ramfs_dir_entry(const char *prefix, int idx, char *buf, int buflen);

/* ---- 文件描述符表 (每进程) ----
 * fd 0-2 预留 (stdin/stdout/stderr); 3+ 为 ramfs 文件 */
typedef struct {
    int  used;
    int  file_idx;     /* g_ramfs 索引 */
    u64  offset;       /* 读/写位置 */
} ramfs_fd_t;

/* 打开文件: 返回 fd (>=0), -1=不存在 */
int  ramfs_open(ramfs_fd_t *fds, const char *path);

/* 读文件: fd, buf(用户地址), len -> 实际读取字节数 */
long ramfs_read(ramfs_fd_t *fds, int fd, void *buf, long len);

/* 关闭文件 */
int  ramfs_close(ramfs_fd_t *fds, int fd);

#endif
