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
"""把 HZK16 字库文件转成 C 头文件 hzk16.h
HZK16: GB2312 16x16 点阵字库, 每字 32 字节
查找公式: offset = ((b1-0xA1)*94 + (b2-0xA1)) * 32
"""

import os

HZK16_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'HZK16')
OUTPUT_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'hzk16.h')

def main():
    with open(HZK16_PATH, 'rb') as f:
        data = f.read()

    print(f"HZK16 大小: {len(data)} 字节, {len(data)//32} 个字模")

    # 验证: "我" 的 GB2312 编码
    wo_bytes = '我'.encode('gb2312')
    print(f"'我' GB2312: {wo_bytes.hex().upper()}")
    b1, b2 = wo_bytes[0], wo_bytes[1]
    offset = ((b1 - 0xA1) * 94 + (b2 - 0xA1)) * 32
    print(f"  offset = {offset}")
    glyph = data[offset:offset+32]
    print(f"  字模: {glyph.hex().upper()}")
    # 可视化
    for row in range(16):
        hi, lo = glyph[row*2], glyph[row*2+1]
        line = (hi << 8) | lo
        s = ''.join('█' if line & (1<<(15-c)) else ' ' for c in range(16))
        print(f"  {s}")

    # 验证: "启" 的 GB2312 编码
    qi_bytes = '启'.encode('gb2312')
    print(f"\n'启' GB2312: {qi_bytes.hex().upper()}")
    b1, b2 = qi_bytes[0], qi_bytes[1]
    offset = ((b1 - 0xA1) * 94 + (b2 - 0xA1)) * 32
    glyph = data[offset:offset+32]
    print(f"  offset = {offset}")
    for row in range(16):
        hi, lo = glyph[row*2], glyph[row*2+1]
        line = (hi << 8) | lo
        s = ''.join('█' if line & (1<<(15-c)) else ' ' for c in range(16))
        print(f"  {s}")

    # 验证 ASCII: 'G' 用 A3 区全角
    # GB2312 A3 区: A3C1 = 'A', A3C2 = 'B', ... A3C7 = 'G'
    # 映射: ASCII ch (0x21-0x7E) -> GB2312 0xA3, ch+0x80
    for ch in ['G', 'R', 'N', 'D']:
        gb = bytes([0xA3, ord(ch) + 0x80])
        b1, b2 = gb[0], gb[1]
        offset = ((b1 - 0xA1) * 94 + (b2 - 0xA1)) * 32
        glyph = data[offset:offset+32]
        print(f"\n'{ch}' (GB2312 {gb.hex().upper()}) offset={offset}:")
        for row in range(16):
            hi, lo = glyph[row*2], glyph[row*2+1]
            line = (hi << 8) | lo
            s = ''.join('█' if line & (1<<(15-c)) else ' ' for c in range(16))
            print(f"  {s}")

    # 生成 hzk16.h
    with open(OUTPUT_PATH, 'w', encoding='utf-8') as out:
        out.write('// ============================================================\n')
        out.write('// hzk16.h - HZK16 字库数据 (自动生成)\n')
        out.write('// GB2312 16x16 点阵, 每字 32 字节\n')
        out.write('// 查找: offset = ((b1-0xA1)*94 + (b2-0xA1)) * 32\n')
        out.write('// ============================================================\n')
        out.write('#ifndef HZK16_H\n')
        out.write('#define HZK16_H\n\n')
        out.write('#include "kernel.h"\n\n')

        out.write(f'#define HZK16_SIZE {len(data)}\n')
        out.write(f'#define HZK16_GLYPHS {len(data)//32}\n\n')

        # 用 const 修饰, 让 GCC 放入 .rdata 段, 避免 PE 重定位污染
        out.write('// const 确保放入 .rdata 只读段, 避免 PE 重定位破坏数据\n')
        out.write('const u8 hzk16_data[HZK16_SIZE] = {\n')

        for i in range(0, len(data), 16):
            chunk = data[i:i+16]
            hex_vals = ','.join(f'0x{b:02X}' for b in chunk)
            out.write(f'  {hex_vals},\n')

        out.write('};\n\n')

        # ASCII 字模表: 0x20-0x7E (95个字符)
        # 空格(0x20)用全0, 其他用 HZK16 A3 区
        out.write('// ASCII 字符查找: 返回在 hzk16_data 中的偏移, -1 表示无\n')
        out.write('static int hzk16_ascii_offset(u8 ch) {\n')
        out.write('    if (ch == 0x20) return -1; // 空格, 用空白\n')
        out.write('    if (ch < 0x21 || ch > 0x7E) return -1;\n')
        out.write('    u8 gb2 = ch + 0x80; // 0x21->0xA1, 0x7E->0xFE\n')
        out.write('    return ((0xA3 - 0xA1) * 94 + (gb2 - 0xA1)) * 32;\n')
        out.write('}\n\n')

        # GB2312 汉字查找
        out.write('// GB2312 双字节查找: 返回在 hzk16_data 中的偏移, -1 表示无\n')
        out.write('static int hzk16_gb2312_offset(u8 b1, u8 b2) {\n')
        out.write('    if (b1 < 0xA1 || b1 > 0xFE) return -1;\n')
        out.write('    if (b2 < 0xA1 || b2 > 0xFE) return -1;\n')
        out.write('    int off = ((b1 - 0xA1) * 94 + (b2 - 0xA1)) * 32;\n')
        out.write('    if (off < 0 || off + 32 > HZK16_SIZE) return -1;\n')
        out.write('    return off;\n')
        out.write('}\n\n')

        out.write('#endif // HZK16_H\n')

    print(f"\nhzk16.h 已生成: {os.path.getsize(OUTPUT_PATH)} 字节")

if __name__ == '__main__':
    main()
