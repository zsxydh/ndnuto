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
 * GRND Kernel - FAT16 文件系统驱动实现 (阶段 8.6)
 *
 * 磁盘布局 (fat16_format 生成, MBR 单分区):
 *   LBA 0        : MBR (分区表 1 项 type=0x0E, 1MB 对齐)
 *   LBA 2048     : 分区起始 = FAT16 引导扇区 (BPB)
 *   +1           : FAT1 (256 扇区) → +256: FAT2 (双副本)
 *   +513         : 根目录 (512 项 x 32B = 32 扇区)
 *   +545         : 数据区 (簇 2 起, 32KB/簇, ~65495 簇)
 *
 * FAT 表按需读改写 (512B 扇区缓冲, 不整表缓存);
 * 每次写 FAT 同步更新两个副本 (FAT1/FAT2)。
 * 文件名 8.3 ASCII (中文 LFN 后续阶段)。
 * ============================================================ */
#include "fat16.h"
#include "../drivers/ide.h"
#include "../lib/print.h"
#include "../lib/string.h"

/* ---- 挂载状态 ---- */
static int g_mounted = 0;
static u32 g_part_start;      /* 分区起始 LBA (绝对) */
static u32 g_part_sectors;    /* 分区总扇区 */
static u32 g_spc;             /* 每簇扇区数 */
static u32 g_fat_lba;         /* FAT1 起始 (绝对) */
static u32 g_fat_size;        /* FAT 扇区数 (单份) */
static u32 g_root_lba;        /* 根目录起始 (绝对) */
static u32 g_root_sectors;    /* 根目录扇区数 */
static u32 g_data_lba;        /* 数据区起始 (绝对, = 簇 2) */
static u32 g_total_clusters;
static u32 g_cluster_bytes;   /* spc * 512 */

#define FAT16_EOC   0xFFFF
#define FAT16_FREE  0x0000

int fat16_ok(void) { return g_mounted; }

/* 簇号 → 数据区首扇区 (绝对 LBA); 簇 2 = 数据区第一簇 */
static u32 cluster_lba(u32 c) { return g_data_lba + (c - 2) * g_spc; }

/* ------------------------------------------------------------
 * FAT 表项读写 (u16, 双副本同步)
 * ------------------------------------------------------------ */
static int fat_get(u32 c, u16 *val) {
    u8 sec[512];
    u32 idx = c * 2;
    if (ide_read_sector(g_fat_lba + idx / 512, sec)) return -1;
    *val = *(u16 *)(sec + idx % 512);
    return 0;
}

static int fat_set(u32 c, u16 val) {
    u8 sec[512];
    u32 idx = c * 2;
    u32 off = idx % 512;
    u32 fat1 = g_fat_lba + idx / 512;
    if (ide_read_sector(fat1, sec)) return -1;
    *(u16 *)(sec + off) = val;
    if (ide_write_sector(fat1, sec)) return -1;
    /* FAT2 同偏移副本 */
    if (ide_read_sector(fat1 + g_fat_size, sec)) return -1;
    *(u16 *)(sec + off) = val;
    return ide_write_sector(fat1 + g_fat_size, sec);
}

/* ------------------------------------------------------------
 * 8.3 名转换: "GRND.TXT" → 11B FAT 名 ("GRND    TXT")
 * ------------------------------------------------------------ */
static int name_to_fat(const char *in, u8 out[11]) {
    kmemset(out, ' ', 11);
    int ni = 0;
    const char *p = in;
    while (*p && *p != '.') {
        if (ni >= 8) return -1;
        char ch = *p++;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')))
            return -1;
        out[ni++] = (u8)ch;
    }
    if (*p == '.') {
        p++;
        int ei = 8;
        while (*p) {
            if (ei >= 11) return -1;
            char ch = *p++;
            if (ch >= 'a' && ch <= 'z') ch -= 32;
            if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')))
                return -1;
            out[ei++] = (u8)ch;
        }
    }
    if (*p) return -1;
    if (ni == 0) return -1;
    return 0;
}

/* ------------------------------------------------------------
 * 目录项查找: 命中时 sec=所在扇区内容, sec_lba/entry_off 供回写
 * ------------------------------------------------------------ */
static int dir_lookup(const u8 fatname[11], u8 sec[512],
                      u32 *sec_lba, int *entry_off) {
    for (u32 s = 0; s < g_root_sectors; s++) {
        if (ide_read_sector(g_root_lba + s, sec)) return -1;
        for (int e = 0; e < 16; e++) {
            u8 *ent = sec + e * 32;
            if (ent[0] == 0x00) return -1;   /* 目录结束 */
            if (ent[0] == 0xE5) continue;    /* 已删 */
            if (kmemcmp(ent, fatname, 11) == 0) {
                *sec_lba = g_root_lba + s;
                *entry_off = e * 32;
                return 0;
            }
        }
    }
    return -1;
}

/* ------------------------------------------------------------
 * 挂载: MBR 分区表 → FAT16 分区 → BPB 校验 → 布局计算
 * ------------------------------------------------------------ */
int fat16_init(void) {
    g_mounted = 0;
    if (!ide_present()) return -1;

    u8 mbr[512];
    if (ide_read_sector(0, mbr)) return -1;
    if (!(mbr[510] == 0x55 && mbr[511] == 0xAA)) return -1;  /* 无 MBR */

    u32 pstart = 0, psize = 0;
    u8 *pt = mbr + 0x1BE;
    for (int i = 0; i < 4; i++, pt += 16) {
        u8 type = pt[4];
        if (type == 0x04 || type == 0x06 || type == 0x0E) {
            pstart = *(u32 *)(pt + 8);
            psize = *(u32 *)(pt + 12);
            break;
        }
    }
    if (psize == 0) return -1;   /* 无 FAT16 分区 */

    /* BPB (分区引导扇区) */
    u8 bpb[512];
    if (ide_read_sector(pstart, bpb)) return -1;
    u16 bps = *(u16 *)(bpb + 11);
    u8 spc = bpb[13];
    u16 reserved = *(u16 *)(bpb + 14);
    u8 nfats = bpb[16];
    u16 root_entries = *(u16 *)(bpb + 17);
    u16 fat_size = *(u16 *)(bpb + 22);
    u32 total = *(u16 *)(bpb + 19);
    if (total == 0) total = *(u32 *)(bpb + 32);

    if (bps != 512 || spc == 0 || reserved == 0 || nfats == 0 ||
        root_entries == 0 || fat_size == 0 || total == 0) return -1;

    g_part_start = pstart;
    g_part_sectors = psize;
    g_spc = spc;
    g_fat_lba = pstart + reserved;
    g_fat_size = fat_size;
    g_root_lba = g_fat_lba + (u32)nfats * fat_size;
    g_root_sectors = ((u32)root_entries * 32 + 511) / 512;
    g_data_lba = g_root_lba + g_root_sectors;
    g_cluster_bytes = (u32)spc * 512;
    u32 data_sectors = total - (g_data_lba - pstart);
    g_total_clusters = data_sectors / spc;
    if (g_total_clusters < 4085 || g_total_clusters > 65524) return -1;

    g_mounted = 1;
    printk("[fat16] 挂载: 分区@LBA%u (%u 扇区), 簇%uB x%u, 根目录%u扇区\n",
           pstart, psize, g_cluster_bytes, g_total_clusters, g_root_sectors);
    return 0;
}

/* ------------------------------------------------------------
 * 格式化: MBR + BPB + 双 FAT + 根目录清零 → 重新挂载
 * ------------------------------------------------------------ */
int fat16_format(void) {
    u32 total_disk = ide_sector_count();
    if (!ide_present() || total_disk == 0) return -1;

    /* 分区参数: 1MB 对齐, 32KB 簇 (2GB 盘标准) */
    u32 pstart = 2048;
    if (pstart >= total_disk) return -1;
    u32 psize = total_disk - pstart;
    u32 spc = 64;
    u32 reserved = 1, nfats = 2;
    u32 root_entries = 512;
    u32 root_sectors = (root_entries * 32 + 511) / 512;    /* 32 */
    /* fat_size 迭代收敛: 粗估 → 收敛 */
    u32 fat_size = (psize / spc * 2 + 511) / 512 + 1;
    u32 clusters = (psize - reserved - nfats * fat_size - root_sectors) / spc;
    fat_size = ((clusters + 2) * 2 + 511) / 512;
    clusters = (psize - reserved - nfats * fat_size - root_sectors) / spc;
    if (clusters > 65524) return -1;   /* 超出 FAT16 范围 */

    u8 sec[512];

    /* 1. MBR (分区表 1 项: FAT16 LBA) */
    kmemset(sec, 0, 512);
    u8 *pt = sec + 0x1BE;
    pt[0] = 0x80;                          /* 可启动 */
    pt[1] = 0xFE; pt[2] = 0xFF; pt[3] = 0xFF;
    pt[4] = 0x0E;                          /* FAT16 (LBA) */
    pt[5] = 0xFE; pt[6] = 0xFF; pt[7] = 0xFF;
    *(u32 *)(pt + 8) = pstart;
    *(u32 *)(pt + 12) = psize;
    sec[510] = 0x55; sec[511] = 0xAA;
    if (ide_write_sector(0, sec)) return -1;

    /* 2. 分区引导扇区 (BPB) */
    kmemset(sec, 0, 512);
    sec[0] = 0xEB; sec[1] = 0x3C; sec[2] = 0x90;      /* jmp short */
    kmemcpy(sec + 3, "GRND8.6", 8);                   /* OEM 名 */
    *(u16 *)(sec + 11) = 512;                         /* 每扇区字节 */
    sec[13] = (u8)spc;                                /* 每簇扇区 */
    *(u16 *)(sec + 14) = (u16)reserved;
    sec[16] = (u8)nfats;
    *(u16 *)(sec + 17) = (u16)root_entries;
    *(u16 *)(sec + 19) = 0;                           /* total16: 用 total32 */
    sec[21] = 0xF8;                                   /* 硬盘介质 */
    *(u16 *)(sec + 22) = (u16)fat_size;
    *(u16 *)(sec + 24) = 63;                          /* 每磁道扇区 */
    *(u16 *)(sec + 26) = 16;                          /* 磁头数 */
    *(u32 *)(sec + 28) = pstart;                      /* 隐藏扇区 */
    *(u32 *)(sec + 32) = psize;                       /* 总扇区 (32bit) */
    sec[36] = 0x80;                                   /* 驱动器号 */
    sec[38] = 0x29;                                   /* 扩展引导签名 */
    *(u32 *)(sec + 39) = 0x20260926;                  /* 卷序列号 */
    kmemcpy(sec + 43, "GRND_DISK  ", 11);             /* 卷标 */
    kmemcpy(sec + 54, "FAT16   ", 8);                 /* 文件系统类型 */
    sec[510] = 0x55; sec[511] = 0xAA;
    if (ide_write_sector(pstart, sec)) return -1;

    /* 3. FAT 区清零 (双份) + FAT[0]/FAT[1] 签名 */
    u32 fat_lba = pstart + reserved;
    kmemset(sec, 0, 512);
    for (u32 f = 0; f < nfats; f++)
        for (u32 s = 0; s < fat_size; s++)
            if (ide_write_sector(fat_lba + f * fat_size + s, sec)) return -1;
    for (u32 f = 0; f < nfats; f++) {
        if (ide_read_sector(fat_lba + f * fat_size, sec)) return -1;
        sec[0] = 0xF8; sec[1] = 0xFF;   /* FAT[0] = 0xFFF8 (介质) */
        sec[2] = 0xFF; sec[3] = 0xFF;   /* FAT[1] = 0xFFFF (EOC) */
        if (ide_write_sector(fat_lba + f * fat_size, sec)) return -1;
    }

    /* 4. 根目录清零 */
    u32 root_lba = fat_lba + nfats * fat_size;
    kmemset(sec, 0, 512);
    for (u32 s = 0; s < root_sectors; s++)
        if (ide_write_sector(root_lba + s, sec)) return -1;

    printk("[fat16] 格式化: 分区 %u 扇区@LBA%u, 簇%uB, FAT%u扇区x%d, %u 簇\n",
           psize, pstart, spc * 512, fat_size, nfats, clusters);
    return fat16_init();   /* 重新挂载 */
}

/* ------------------------------------------------------------
 * 新建/覆盖文件: 分配 FAT 链 → 写数据 → 写目录项
 * ------------------------------------------------------------ */
int fat16_create(const char *name83, const u8 *data, u32 len) {
    if (!g_mounted) return -1;
    u8 fatname[11];
    if (name_to_fat(name83, fatname)) return -1;

    /* 同名文件: 释放旧 FAT 链 (目录槽复用) */
    u8 sec[512];
    u32 slba = 0;
    int soff = 0;
    int reuse = (dir_lookup(fatname, sec, &slba, &soff) == 0);
    if (reuse) {
        u32 c = *(u16 *)(sec + soff + 26);
        while (c >= 2 && c < 0xFFF8) {
            u16 next;
            if (fat_get(c, &next)) return -1;
            if (fat_set(c, FAT16_FREE)) return -1;
            c = next;
        }
    }

    /* 分配簇链 (first-fit, 逐簇链接) */
    u32 need = (len + g_cluster_bytes - 1) / g_cluster_bytes;
    u32 first_cluster = 0, prev = 0, allocated = 0;
    for (u32 c = 2; c < 2 + g_total_clusters && allocated < need; c++) {
        u16 v;
        if (fat_get(c, &v)) return -1;
        if (v != FAT16_FREE) continue;
        if (prev == 0) first_cluster = c;
        else if (fat_set(prev, (u16)c)) return -1;
        prev = c;
        allocated++;
    }
    if (allocated < need) {
        /* 空间不足: 回滚已分配簇 */
        u32 c = first_cluster;
        while (c >= 2 && c < 0xFFF8) {
            u16 next;
            if (fat_get(c, &next)) break;
            if (fat_set(c, FAT16_FREE)) break;
            c = next;
        }
        printk("[fat16] 磁盘满: 需 %u 簇只有 %u\n", need, allocated);
        return -1;
    }
    if (prev) { if (fat_set(prev, FAT16_EOC)) return -1; }

    /* 写数据: 逐扇区, 末尾零填充 */
    if (len > 0 && first_cluster) {
        u32 c = first_cluster, off = 0, left = len;
        while (left > 0) {
            for (u32 s = 0; s < g_spc && left > 0; s++) {
                u32 chunk = (left >= 512) ? 512 : left;
                if (chunk == 512) {
                    if (ide_write_sector(cluster_lba(c) + s,
                                         (const u8 *)data + off)) return -1;
                } else {
                    u8 pad[512];
                    kmemset(pad, 0, 512);
                    kmemcpy(pad, (const u8 *)data + off, chunk);
                    if (ide_write_sector(cluster_lba(c) + s, pad)) return -1;
                }
                off += chunk; left -= chunk;
            }
            u16 next;
            if (fat_get(c, &next)) return -1;
            c = next;
        }
    }

    /* 写目录项 (新文件找空槽: 0x00 结束 / 0xE5 复用) */
    if (!reuse) {
        int found = 0;
        for (u32 s = 0; s < g_root_sectors && !found; s++) {
            if (ide_read_sector(g_root_lba + s, sec)) return -1;
            for (int e = 0; e < 16; e++) {
                if (sec[e * 32] == 0x00 || sec[e * 32] == 0xE5) {
                    slba = g_root_lba + s;
                    soff = e * 32;
                    found = 1;
                    break;
                }
            }
        }
        if (!found) { printk("[fat16] 根目录满\n"); return -1; }
        if (ide_read_sector(slba, sec)) return -1;
    }
    kmemset(sec + soff, 0, 32);
    kmemcpy(sec + soff, fatname, 11);
    sec[soff + 11] = 0x20;                      /* attr: archive */
    *(u16 *)(sec + soff + 26) = (u16)first_cluster;
    *(u32 *)(sec + soff + 28) = len;
    if (ide_write_sector(slba, sec)) return -1;

    printk("[fat16] 写 %s: %uB 首簇%u\n", name83, len, first_cluster);
    return 0;
}

/* ------------------------------------------------------------
 * 读文件: 目录项 → 沿 FAT 链逐扇区读
 * 返回 0=成功, -1=不存在/链断, -2=缓冲区放不下
 * ------------------------------------------------------------ */
int fat16_read_file(const char *name83, u8 *buf, u32 max, u32 *out_len) {
    if (!g_mounted) return -1;
    u8 fatname[11];
    if (name_to_fat(name83, fatname)) return -1;
    u8 sec[512];
    u32 slba; int soff;
    if (dir_lookup(fatname, sec, &slba, &soff)) return -1;

    u32 size = *(u32 *)(sec + soff + 28);
    u32 first = *(u16 *)(sec + soff + 26);
    if (out_len) *out_len = size;
    if (size == 0 || first == 0) { if (out_len) *out_len = 0; return 0; }
    if (size > max) return -2;

    u32 c = first, off = 0, left = size;
    u8 tmp[512];
    while (left > 0) {
        if (c < 2 || c >= 0xFFF8) return -1;   /* 链断 */
        for (u32 s = 0; s < g_spc && left > 0; s++) {
            if (ide_read_sector(cluster_lba(c) + s, tmp)) return -1;
            u32 chunk = (left >= 512) ? 512 : left;
            kmemcpy(buf + off, tmp, chunk);
            off += chunk; left -= chunk;
        }
        u16 next;
        if (fat_get(c, &next)) return -1;
        c = next;
    }
    return 0;
}

/* ------------------------------------------------------------
 * 列根目录: 8.3 名还原, 跳过已删/卷标
 * ------------------------------------------------------------ */
int fat16_list(fat16_dirent_t *out, int max) {
    if (!g_mounted) return 0;
    int n = 0;
    u8 sec[512];
    for (u32 s = 0; s < g_root_sectors; s++) {
        if (ide_read_sector(g_root_lba + s, sec)) break;
        for (int e = 0; e < 16; e++) {
            u8 *ent = sec + e * 32;
            if (ent[0] == 0x00) return n;      /* 目录结束 */
            if (ent[0] == 0xE5) continue;       /* 已删 */
            if (ent[11] & 0x08) continue;      /* 卷标 */
            if (n >= max) return n;
            int k = 0;
            for (int i = 0; i < 8 && ent[i] != ' '; i++)
                out[n].name[k++] = (char)ent[i];
            if (ent[8] != ' ') {
                out[n].name[k++] = '.';
                for (int i = 8; i < 11 && ent[i] != ' '; i++)
                    out[n].name[k++] = (char)ent[i];
            }
            out[n].name[k] = 0;
            out[n].size = *(u32 *)(ent + 28);
            out[n].is_dir = (ent[11] & 0x10) ? 1 : 0;
            n++;
        }
    }
    return n;
}

/* ------------------------------------------------------------
 * 删除文件: 释放 FAT 链 + 目录项标记 0xE5
 * ------------------------------------------------------------ */
int fat16_delete(const char *name83) {
    if (!g_mounted) return -1;
    u8 fatname[11];
    if (name_to_fat(name83, fatname)) return -1;
    u8 sec[512];
    u32 slba; int soff;
    if (dir_lookup(fatname, sec, &slba, &soff)) return -1;

    u32 c = *(u16 *)(sec + soff + 26);
    while (c >= 2 && c < 0xFFF8) {
        u16 next;
        if (fat_get(c, &next)) return -1;
        if (fat_set(c, FAT16_FREE)) return -1;
        c = next;
    }
    sec[soff] = 0xE5;
    if (ide_write_sector(slba, sec)) return -1;
    printk("[fat16] 删除 %s\n", name83);
    return 0;
}

/* ------------------------------------------------------------
 * 串口自测: 创建 → 读回比对 → 列表 → 删除 → 重建
 * ------------------------------------------------------------ */
int fat16_selftest(void) {
    if (!g_mounted) { printk("[fat16] 自测跳过: 未挂载\n"); return -1; }

    static const char *msg =
        "GRND FAT16 OK!\n阶段 8.6: 自研内核首次在磁盘上创建文件!\n";
    u32 mlen = (u32)kstrlen(msg);

    /* 1. 创建 */
    if (fat16_create("GRND.TXT", (const u8 *)msg, mlen)) {
        printk("[fat16] 自测 FAIL: 创建失败\n");
        return -1;
    }
    /* 2. 读回比对 */
    static u8 rbuf[512];
    u32 rlen = 0;
    if (fat16_read_file("GRND.TXT", rbuf, sizeof(rbuf), &rlen)) {
        printk("[fat16] 自测 FAIL: 读回失败\n");
        return -1;
    }
    if (rlen != mlen || kmemcmp(rbuf, msg, mlen)) {
        printk("[fat16] 自测 FAIL: 内容不一致 (%u vs %u B)\n", rlen, mlen);
        return -1;
    }
    printk("[fat16] 自测: 写入+读回一致 (%u B)\n", rlen);

    /* 3. 列表 */
    static fat16_dirent_t ents[16];
    int n = fat16_list(ents, 16);
    printk("[fat16] 自测: 根目录 %d 项:\n", n);
    for (int i = 0; i < n; i++)
        printk("   %s (%u B)%s\n", ents[i].name, ents[i].size,
               ents[i].is_dir ? " [目录]" : "");

    /* 4. 删除 → 读应失败 (FAT 链释放验证) */
    if (fat16_delete("GRND.TXT")) {
        printk("[fat16] 自测 FAIL: 删除失败\n");
        return -1;
    }
    if (fat16_read_file("GRND.TXT", rbuf, sizeof(rbuf), &rlen) == 0) {
        printk("[fat16] 自测 FAIL: 删除后仍可读\n");
        return -1;
    }
    /* 5. 重建 (目录槽 0xE5 复用 + 簇重分配) */
    if (fat16_create("GRND.TXT", (const u8 *)msg, mlen)) {
        printk("[fat16] 自测 FAIL: 重建失败\n");
        return -1;
    }
    printk("[fat16] 自测 PASS: 创建→读回→列表→删除→重建 全链路 OK\n");
    return 0;
}
