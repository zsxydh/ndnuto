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
"""验证 font_data.h 中 font_table 和 font_data 的对应关系是否正确"""
import re

with open('font_data.h', 'r', encoding='utf-8') as f:
    content = f.read()

# 提取 font_data 字节
data_match = re.search(r'u8 font_data\[\] = \{(.*?)\};', content, re.DOTALL)
data_bytes = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]+)', data_match.group(1))]
num_glyphs = len(data_bytes) // 32
print(f"font_data: {len(data_bytes)} 字节, {num_glyphs} 个字模")

# 提取 font_table
tbl_match = re.search(r'struct \{ u16 code; u16 idx; \} font_table\[\] = \{(.*?)\};', content, re.DOTALL)
tbl_raw = tbl_match.group(1)
# 按行解析: { 0x542F, 117 },  // 启
entries = re.findall(r'\{\s*0x([0-9A-Fa-f]+),\s*(\d+)\s*\}', tbl_raw)
print(f"font_table: {len(entries)} 个条目")

# FONT_TABLE_SIZE
size_match = re.search(r'#define FONT_TABLE_SIZE (\d+)', content)
print(f"FONT_TABLE_SIZE 宏定义: {size_match.group(1)}")
print()

# 检查每个条目 idx 是否等于实际排序位置
problems = []
for i, (code_hex, idx_str) in enumerate(entries):
    code = int(code_hex, 16)
    idx = int(idx_str)
    expected_idx = i  # 因为 font_data 和 font_table 都是按同顺序 enumerate
    # 但实际上: font_data[i*32] 是按排序后的第 i 个字符
    # font_table[i] 应该是 { code, i }
    if idx != expected_idx:
        problems.append((i, code, idx, expected_idx))

if problems:
    print(f"!!! 发现 {len(problems)} 个索引错位 !!!")
    for p in problems[:20]:
        i, code, idx, exp = p
        print(f"  font_table[{i}]: code=0x{code:04X}, idx={idx}, expected={exp}, diff={idx-exp:+d}")
else:
    print("font_table 索引与 font_data 顺序匹配 ✓")

# 检查特定字符: 启(0x542F), 动(0x52A8), 器(0x5668), 主(0x4E3B), 菜(0x83DC), 单(0x5355)
check_chars = {
    '启': 0x542F, '动': 0x52A8, '器': 0x5668,
    '主': 0x4E3B, '菜': 0x83DC, '单': 0x5355,
    'G': 0x0047, 'R': 0x0052, 'N': 0x004E, 'D': 0x0044,
    '分': 0x5206, '辨': 0x8FA8, '率': 0x7387,
    '帧': 0x5E27, '缓': 0x7F13, '冲': 0x51B2,
    '地': 0x5730, '址': 0x5740,
    '关': 0x5173, '机': 0x673A,
    '重': 0x91CD,
    '系': 0x7CFB, '统': 0x7EDF, '信': 0x4FE1, '息': 0x606F,
    '内': 0x5185, '核': 0x6838,
    '请': 0x8BF7, '按': 0x6309, '键': 0x952E,
}

print("\n=== 关键字符检查 ===")
for name, code in check_chars.items():
    found = False
    for i, (code_hex, idx_str) in enumerate(entries):
        if int(code_hex, 16) == code:
            idx = int(idx_str)
            # 可视化这个 idx 的字模
            start = idx * 32
            glyph = data_bytes[start:start+32]
            first_line_hi = glyph[0]
            first_line_lo = glyph[1]
            print(f"  '{name}' (U+{code:04X}): font_table[{i}] -> idx={idx}, first_line=0x{first_line_hi:02X}{first_line_lo:02X}")
            found = True
            break
    if not found:
        print(f"  '{name}' (U+{code:04X}): !!! 未找到 !!!")

# 检查 font_table 是否有重复 idx
print("\n=== 重复 idx 检查 ===")
seen = {}
dup = 0
for i, (code_hex, idx_str) in enumerate(entries):
    idx = int(idx_str)
    if idx in seen:
        dup += 1
        print(f"  重复: idx={idx} 出现在 font_table[{seen[idx]}] 和 font_table[{i}]")
    seen[idx] = i
if dup == 0:
    print("  无重复 idx ✓")
