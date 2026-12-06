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
"""可视化 font_data.h 里的字模数据，确认是否正确"""
import re

# 读取 font_data.h
with open('font_data.h', 'r', encoding='utf-8') as f:
    content = f.read()

# 提取 font_data[] 数组
font_data_match = re.search(r'u8 font_data\[\] = \{(.*?)\};', content, re.DOTALL)
if not font_data_match:
    print("找不到 font_data[]")
    exit(1)

# 解析所有字节数据
data_str = font_data_match.group(1)
bytes_list = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]+)', data_str)]
print(f"font_data 总字节数: {len(bytes_list)}")
print(f"字模数: {len(bytes_list) // 32}")

# 提取 font_table[]
table_match = re.search(r'font_table\[\] = \{(.*?)\};', content, re.DOTALL)
if not table_match:
    print("找不到 font_table[]")
    exit(1)

# 解析索引表: { 0xXXXX, N },  // 字符
entries = re.findall(r'\{\s*0x([0-9A-Fa-f]+),\s*(\d+)\s*\},\s*//\s*(.+)', table_match.group(1))
print(f"索引表条目数: {len(entries)}")

# 可视化几个关键字符
test_chars = ['启', '动', '器', '主', '菜', '单', 'G', 'R', 'N', 'D']
for code_hex, idx, name in entries:
    code = int(code_hex, 16)
    char = name.strip()
    if char in test_chars:
        idx_num = int(idx)
        print(f"\n=== '{char}' (U+{code:04X}, idx={idx_num}) ===")
        start = idx_num * 32
        glyph = bytes_list[start:start+32]
        for row in range(16):
            hi = glyph[row*2]
            lo = glyph[row*2+1]
            line = (hi << 8) | lo
            s = ''
            for col in range(16):
                if line & (1 << (15-col)):
                    s += '█'
                else:
                    s += ' '
            print(f"  {s}")
