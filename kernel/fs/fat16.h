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

#ifndef KERNEL_FAT16_H
#define KERNEL_FAT16_H

#include "../../include/handoff.h"   /* u8/u16/u32 类型 */

/* ============================================================
 * GRND Kernel - FAT16 文件系统驱动 (阶段 8.6)
 *
 * 建在 ide_read_sector/ide_write_sector 之上:
 *   - MBR 分区表 → 找 FAT16 分区 (type 0x04/0x06/0x0E)
 *   - BPB 解析 → FAT 区 / 根目录区 / 数据区定位
 *   - 空盘可格式化: fat16_format() 写 MBR+BPB+FAT+根目录
 *   - 根目录一级文件操作 (8.3 短名, 中文 LFN 后续阶段)
 *
 * 用法 (main.c):
 *   if (fat16_init() != 0) fat16_format();   // 空盘自动格式化
 *   fat16_create("GRND.TXT", data, len);     // 新建 (同名覆盖)
 *   fat16_read_file("GRND.TXT", buf, max, &out_len);
 *   fat16_list(entries, max);                // 列根目录
 *   fat16_delete("GRND.TXT");
 *
 * 验收标准: 串口自测 创建→读回→列表 全部 OK
 * ============================================================ */

/* 目录项 (根目录一级) */
typedef struct {
    char name[13];   /* 8.3 短名 + NUL, 如 "GRND.TXT" */
    u32  size;       /* 文件字节数 */
    int  is_dir;     /* 1=目录 (现阶段只读列出) */
} fat16_dirent_t;

/* 挂载: 找 FAT16 分区 + 读 BPB; 成功返回 0 */
int fat16_init(void);

/* 格式化空盘: MBR(1 分区 0x0E) + BPB + 双 FAT + 根目录; 成功返回 0 */
int fat16_format(void);

/* 是否已挂载 */
int fat16_ok(void);

/* 列根目录; 返回填充的条目数 */
int fat16_list(fat16_dirent_t *out, int max);

/* 新建/覆盖文件 (8.3 名 "NAME.EXT"); 成功返回 0 */
int fat16_create(const char *name83, const u8 *data, u32 len);

/* 读文件到 buf; out_len 可为 0; 成功返回 0, -1=不存在, -2=放不下 */
int fat16_read_file(const char *name83, u8 *buf, u32 max, u32 *out_len);

/* 删除文件 (释放 FAT 链); 成功返回 0 */
int fat16_delete(const char *name83);

/* 串口自测: 创建→读回→列表; 全过返回 0 */
int fat16_selftest(void);

#endif /* KERNEL_FAT16_H */
