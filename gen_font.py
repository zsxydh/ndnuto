#!/usr/bin/env python3

# Copyright (C) 2026 zsxydh
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

# -*- coding: utf-8 -*-
"""
gen_font.py - 从 Windows msyh.ttc 提取汉字 16x16 点阵, 生成 font_data.h
              使用 UTF-16 LE 编码作为索引 (UEFI 原生支持, 避免 GB2312 异体字问题)
用法: python gen_font.py
输出: font_data.h (供 kernel.c #include)
"""
import freetype
import os
import sys

# ===== 配置 =====
FONT_PATH = r"C:\Windows\Fonts\msyh.ttc"
OUT_HEADER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "font_data.h")
FONT_SIZE = 16  # 16x16 点阵

# 需要渲染的所有字符 (去重后的字符集)
# 包括: 常用 ASCII + 界面用到的中文
CHARS = """
 !"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\]^_`abcdefghijklmnopqrstuvwxyz{|}~
GRND操作系统启动菜单分辨率帧缓冲地址输入协议显示内核正在加载运行测试程序关于关机重启请选择图形模式已就绪按任意键未知按键欢迎使用自制从零开始纯汇编与C语言编写无引导器内核测试颜色像素清屏绘制矩形光标移动信息按键数字启动器主菜单系统信息请按键正在加载就绪重启关机
"""

def get_unique_chars(text):
    """去重, 保留顺序, 保留空格 (用于字库)"""
    seen = set()
    result = []
    for ch in text:
        if ch not in seen:
            seen.add(ch)
            result.append(ch)
    return result

def render_char_to_bitmap(face, char, size=16):
    """渲染单个字符为 16x16 二值位图, 返回 32 字节 (每行2字节)"""
    face.set_pixel_sizes(0, size)
    face.load_char(char, freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_MONO)
    bitmap = face.glyph.bitmap
    width = bitmap.width
    rows = bitmap.rows
    buffer = bitmap.buffer

    # 转为 16x16, 居中对齐
    result = bytearray(32)
    
    offset_x = (16 - width) // 2 if width <= 16 else 0
    offset_y = (16 - rows) // 2 if rows <= 16 else 0
    if offset_y < 0:
        offset_y = 0

    for row in range(rows):
        if row + offset_y >= 16:
            break
        for col in range(width):
            if col + offset_x >= 16:
                break
            byte_index = row * bitmap.pitch + (col // 8)
            bit_index = 7 - (col % 8)
            if byte_index < len(buffer):
                byte = buffer[byte_index]
                if byte & (1 << bit_index):
                    out_row = row + offset_y
                    out_col = col + offset_x
                    byte_pos = out_row * 2 + (out_col // 8)
                    bit_pos = 7 - (out_col % 8)
                    result[byte_pos] |= (1 << bit_pos)
    return bytes(result)

def utf16_code(char):
    """字符转 UTF-16 LE 码点 (u16), 失败返回 None"""
    try:
        b = char.encode('utf-16-le')
        if len(b) == 2:
            return int.from_bytes(b, 'little')  # 返回 u16 码点
        # 代理对 (4 字节), 暂不支持
        return None
    except Exception:
        return None

def main():
    if not os.path.exists(FONT_PATH):
        print(f"错误: 找不到字体文件 {FONT_PATH}")
        sys.exit(1)

    chars = get_unique_chars(CHARS)
    print(f"需要渲染 {len(chars)} 个字符")

    face = freetype.Face(FONT_PATH, 0)

    # 生成字模数据: [(utf16_code, bitmap, char), ...]
    font_entries = []
    for ch in chars:
        code = utf16_code(ch)
        if code is None:
            print(f"警告: '{ch}' 无法编码为 UTF-16, 跳过")
            continue
        bmp = render_char_to_bitmap(face, ch, FONT_SIZE)
        font_entries.append((code, bmp, ch))

    # 按 UTF-16 码点排序
    font_entries.sort(key=lambda e: e[0])

    # 生成头文件
    with open(OUT_HEADER, 'w', encoding='utf-8') as f:
        f.write("// ============================================================\n")
        f.write("// font_data.h - 自动生成, 勿手动修改\n")
        f.write("// 由 gen_font.py 从 msyh.ttc 提取, 使用 UTF-16 LE 编码\n")
        f.write("// ============================================================\n")
        f.write("#ifndef FONT_DATA_H\n#define FONT_DATA_H\n\n")
        f.write('#include "kernel.h"\n\n')
        f.write("// 基本类型 (避免重复定义)\n")
        f.write("#ifndef U8_DEFINED\n")
        f.write("#define U8_DEFINED\n")
        f.write("typedef unsigned char u8;\n")
        f.write("typedef unsigned short u16;\n")
        f.write("typedef unsigned int u32;\n")
        f.write("#endif\n\n")

        # 字模数据: 每字 32 字节
        f.write("// 字模数据, 每字 32 字节 (16x16, 每行2字节)\n")
        f.write("u8 font_data[] = {\n")
        for i, (code, bmp, ch) in enumerate(font_entries):
            hex_bytes = ','.join(f'0x{b:02X}' for b in bmp)
            comment = ch if ord(ch) < 128 else f'{ch}(U+{code:04X})'
            f.write(f"  {hex_bytes},  // [{i}] {comment}\n")
        f.write("};\n\n")

        # 字模索引表: UTF-16 码点 -> 索引
        f.write("// 字符索引表: (UTF-16 码点, 索引)\n")
        f.write("// 内核通过 font_lookup(code) 查找索引\n")
        f.write("struct { u16 code; u16 idx; } font_table[] = {\n")
        for i, (code, bmp, ch) in enumerate(font_entries):
            f.write(f"  {{ 0x{code:04X}, {i} }},  // {ch}\n")
        f.write("};\n\n")
        f.write(f"#define FONT_TABLE_SIZE {len(font_entries)}\n\n")

        # 查找函数
        f.write("// 查找字符索引, 未找到返回 -1\n")
        f.write("static inline int font_lookup(u16 code) {\n")
        f.write("    for (int i = 0; i < FONT_TABLE_SIZE; i++) {\n")
        f.write("        if (font_table[i].code == code) return font_table[i].idx;\n")
        f.write("    }\n")
        f.write("    return -1;\n")
        f.write("}\n\n")

        # 菜单字符串 (UTF-16 LE 字节数组)
        menus = [
            ("MSG_TITLE",       "GRND 启动器"),
            ("MSG_MENU",        "主菜单"),
            ("MSG_RES",         "分辨率: "),
            ("MSG_FB",          "帧缓冲地址: "),
            ("MSG_ITEM1",       "[1] 启动内核"),
            ("MSG_ITEM2",       "[2] 系统信息"),
            ("MSG_ITEM3",       "[3] 重启"),
            ("MSG_ITEM4",       "[4] 关机"),
            ("MSG_PROMPT",      "请按键: "),
            ("MSG_LOADING",     "正在加载内核..."),
            ("MSG_INFO",        "系统信息就绪"),
            ("MSG_REBOOT",      "正在重启..."),
            ("MSG_SHUTDOWN",    "正在关机..."),
        ]

        for name, text in menus:
            utf16_bytes = bytearray()
            for ch in text:
                b = ch.encode('utf-16-le')
                utf16_bytes.extend(b)
            utf16_bytes.extend(b'\x00\x00')  # null terminator (u16 0)
            hex_str = ','.join(f'0x{b:02X}' for b in utf16_bytes)
            f.write(f"static const u8 {name}[] = {{ {hex_str} }};\n")

        f.write("\n#endif // FONT_DATA_H\n")

    print(f"已生成 {OUT_HEADER}")
    print(f"字模数: {len(font_entries)}")

if __name__ == '__main__':
    main()