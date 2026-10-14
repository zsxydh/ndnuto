// ============================================================
// font_data.h - 自动生成, 勿手动修改
// 由 gen_font.py 从 msyh.ttc 提取, 使用 UTF-16 LE 编码
// ============================================================
#ifndef FONT_DATA_H
#define FONT_DATA_H

#include "../../include/handoff.h"

// 字模数据, 每字 32 字节 (16x16, 每行2字节)

/* 以下两个数组的实际定义见 font_data.c (extern 避免重复定义) */
extern u8 font_data[];
typedef struct { u16 code; u16 idx; } font_ent_t;
extern font_ent_t font_table[];

#define FONT_TABLE_SIZE 187

// 查找字符索引, 未找到返回 -1
static inline int font_lookup(u16 code) {
    for (int i = 0; i < FONT_TABLE_SIZE; i++) {
        if (font_table[i].code == code) return font_table[i].idx;
    }
    return -1;
}


#endif // FONT_DATA_H
