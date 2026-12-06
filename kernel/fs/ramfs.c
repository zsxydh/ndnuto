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
 * GRND Kernel - Ramfs 内存文件系统  [阶段 5 地基]
 *
 * 从 initramfs 物理内存解析 ustar tar, 构建文件表;
 * 用户进程通过 open/read/close syscall 访问文件。
 * ============================================================ */
#include "ramfs.h"
#include "../lib/string.h"

ramfs_entry_t g_ramfs[RAMFS_MAX];
u32 g_ramfs_count = 0;

/* initramfs 物理范围 (mount 时记录; 供 vmm 映射到用户页表) */
u64 g_initramfs_phys = 0;
u64 g_initramfs_size = 0;

static u64 tar_octal(const char *p, u64 len) {
    u64 v = 0;
    for (u64 i = 0; i < len; i++) {
        char c = p[i];
        if (c < '0' || c > '7') break;
        v = (v << 3) | (u64)(c - '0');
    }
    return v;
}

void ramfs_mount(const u8 *base, u64 total) {
    g_initramfs_phys = (u64)base;
    g_initramfs_size = total;
    g_ramfs_count = 0;
    u64 off = 0;
    while (off + 512 <= total) {
        const u8 *hdr = base + off;
        int empty = 1;
        for (int i = 0; i < 100; i++) { if (hdr[i]) { empty = 0; break; } }
        if (empty) break;
        const u8 *name = hdr;
        u64 size = tar_octal((const char*)(hdr + 124), 12);
        u8 typeflag = hdr[156];
        off += 512;
        if (typeflag == '0' || typeflag == 0 || typeflag == '7') {
            if (g_ramfs_count < RAMFS_MAX) {
                u64 n = 0;
                while (n < 255 && name[n]) { g_ramfs[g_ramfs_count].name[n] = (char)name[n]; n++; }
                g_ramfs[g_ramfs_count].name[n] = 0;
                g_ramfs[g_ramfs_count].data = base + off;
                g_ramfs[g_ramfs_count].size = size;
                g_ramfs_count++;
            }
        }
        u64 blocks = (size + 511) / 512;
        off += blocks * 512;
    }
}

const ramfs_entry_t *ramfs_lookup(const char *path) {
    while (*path == '/') path++;
    for (u32 i = 0; i < g_ramfs_count; i++) {
        const char *n = g_ramfs[i].name;
        while (*n == '/') n++;
        if (kstrcmp(n, path) == 0) return &g_ramfs[i];
    }
    return 0;
}

/* ---- 阶段 6: 目录列举 ---- */

static int kstr_len(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* 取 prefix 下第 idx 个条目; 想要个数时传 idx=-1 只数不拷
 * 返回: idx=-1 -> 条目总数; 0<=idx<总数 -> 写入 buf 的字节数; idx 越界 -> -1 */
static int ramfs_dir_enum(const char *prefix, int idx, char *buf, int buflen) {
    int plen = kstr_len(prefix);
    int total = 0;
    for (u32 i = 0; i < g_ramfs_count; i++) {
        const char *name = g_ramfs[i].name;
        if (plen > 0) {
            if (kstr_len(name) < plen) continue;
            int eq = 1;
            for (int k = 0; k < plen; k++)
                if (name[k] != prefix[k]) { eq = 0; break; }
            if (!eq) continue;
        }
        const char *rest = name + plen;
        int rlen = kstr_len(rest);
        /* 找剩余部分里的 '/' */
        int slash = -1;
        for (int k = 0; k < rlen; k++)
            if (rest[k] == '/') { slash = k; break; }

        char item[256];
        int ilen;
        if (slash >= 0) {
            /* 子文件夹: 到 '/' 为止 (不含 '/') + 尾部 '/'
             * tar 路径如 "apps/demo.jky", '/' 在 [slash] 位置
             * item = "apps/" (目录名 + 一个尾斜杠), 不是 "apps//" */
            if (slash + 2 >= (int)sizeof(item)) continue;
            for (int k = 0; k < slash; k++) item[k] = rest[k];
            item[slash] = '/';
            ilen = slash + 1;
            /* 去重: 同名文件夹以首次出现为准 (比目录名部分, 不含尾斜杠) */
            int dup = 0;
            for (u32 j = 0; j < i; j++) {
                const char *prev = g_ramfs[j].name;
                int plen2 = plen, eq = 1;
                if (kstr_len(prev) < plen2) continue;
                for (int k = 0; k < plen2; k++)
                    if (prev[k] != prefix[k]) { eq = 0; break; }
                if (!eq) continue;
                const char *prest = prev + plen2;
                int ps = -1;
                for (int k = 0; prest[k]; k++)
                    if (prest[k] == '/') { ps = k; break; }
                if (ps < 0) continue;
                if (ps == slash) {
                    int same = 1;
                    for (int k = 0; k < slash; k++)
                        if (prest[k] != rest[k]) { same = 0; break; }
                    if (same) { dup = 1; break; }
                }
            }
            if (dup) continue;
        } else {
            /* 文件 */
            if (rlen >= (int)sizeof(item)) continue;
            for (int k = 0; k < rlen; k++) item[k] = rest[k];
            item[rlen] = 0;
            ilen = rlen;
        }

        if (total == idx) {
            if (ilen >= buflen) ilen = buflen - 1;
            for (int k = 0; k < ilen; k++) buf[k] = item[k];
            buf[ilen] = 0;
            return ilen;
        }
        total++;
    }
    return (idx < 0) ? total : -1;
}

int ramfs_dir_count(const char *prefix) {
    return ramfs_dir_enum(prefix, -1, 0, 0);
}

int ramfs_dir_entry(const char *prefix, int idx, char *buf, int buflen) {
    return ramfs_dir_enum(prefix, idx, buf, buflen);
}

/* ---- 文件描述符操作 ---- */

int ramfs_open(ramfs_fd_t *fds, const char *path) {
    const ramfs_entry_t *e = ramfs_lookup(path);
    if (!e) return -1;
    /* 找空闲 fd (3+, 0-2 预留) */
    for (int fd = 3; fd < RAMFS_MAX_FD; fd++) {
        if (!fds[fd].used) {
            fds[fd].used = 1;
            fds[fd].file_idx = (int)(e - g_ramfs);
            fds[fd].offset = 0;
            return fd;
        }
    }
    return -1;  /* fd 表满 */
}

long ramfs_read(ramfs_fd_t *fds, int fd, void *buf, long len) {
    if (fd < 0 || fd >= RAMFS_MAX_FD || !fds[fd].used) return -1;
    ramfs_entry_t *e = &g_ramfs[fds[fd].file_idx];
    u64 avail = e->size - fds[fd].offset;
    if (avail == 0) return 0;  /* EOF */
    long n = (len < (long)avail) ? len : (long)avail;
    /* 本函数运行在用户 CR3 下 (syscall 路径), 文件数据必须经内核窗口
     * 访问, 不能直接用物理地址 (窗口映射见 proc_create 第 4.5 步) */
    const u8 *src = ramfs_window_ptr(e->data) + fds[fd].offset;
    u8 *dst = (u8 *)buf;
    for (long i = 0; i < n; i++) dst[i] = src[i];
    fds[fd].offset += (u64)n;
    return n;
}

/* initramfs 物理地址 -> 用户页表内核窗口虚拟地址 */
const u8 *ramfs_window_ptr(const u8 *phys_ptr) {
    return (const u8 *)(RAMFS_WINDOW_BASE +
            ((u64)phys_ptr - (g_initramfs_phys & ~0xFFFULL)));
}

int ramfs_close(ramfs_fd_t *fds, int fd) {
    if (fd < 0 || fd >= RAMFS_MAX_FD || !fds[fd].used) return -1;
    fds[fd].used = 0;
    return 0;
}
