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

# 临时脚本: 由 bootloader/font_data.h 生成 kernel/fb/font_data.h 与 kernel/fb/font_data.c
# 关键: font_data[] / font_table[] 在头文件中改为 extern 声明, 实际定义放到 font_data.c,
# 避免被 main.c 与 fb.c 重复包含导致 multiple definition。
import io

src = r"D:/Users/zhangky/WorkBuddy/Worktrees/ndnuto/main-9fba6d1a/bootloader/font_data.h"
hdst = r"D:/Users/zhangky/WorkBuddy/Worktrees/ndnuto/main-9fba6d1a/kernel/fb/font_data.h"
cdst = r"D:/Users/zhangky/WorkBuddy/Worktrees/ndnuto/main-9fba6d1a/kernel/fb/font_data.c"

with open(src, "r", encoding="utf-8") as f:
    s = f.read()

# 1) 换 include
s = s.replace('#include "bootloader.h"', '#include "../../include/handoff.h"')

# 2) 删除重复 typedef 块
block = '''// 基本类型 (避免重复定义)
#ifndef U8_DEFINED
#define U8_DEFINED
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#endif

'''
if block in s:
    s = s.replace(block, "")

# 3) 定位两个定义块
fd_start = s.index('u8 font_data[] = {')
fd_end = s.index('};', fd_start) + 2          # 含 '};'
ft_marker = 'struct { u16 code; u16 idx; } font_table[] = {'
ft_start = s.index(ft_marker)
ft_end = s.index('};', ft_start) + 2

fd_def = s[fd_start:fd_end]
ft_def = s[ft_start:ft_end]
ft_def = ft_def.replace('struct { u16 code; u16 idx; } font_table[] = {',
                        'font_ent_t font_table[] = {')

prefix = s[:fd_start]   # 头文件保护 + include + 注释, 但还没 extern 声明

# footer: 取 FONT_TABLE_SIZE 定义 + font_lookup, 丢弃 MSG_* (内核不用)
ftable_define = s.index('#define FONT_TABLE_SIZE')
msg_start = s.index('static const u8 MSG_TITLE')
footer = s[ftable_define:msg_start]

# ---- 写 font_data.h ----
header = prefix
header += "\n/* 以下两个数组的实际定义见 font_data.c (extern 避免重复定义) */\n"
header += "extern u8 font_data[];\n"
header += "typedef struct { u16 code; u16 idx; } font_ent_t;\n"
header += "extern font_ent_t font_table[];\n\n"
header += footer
header += "\n#endif // FONT_DATA_H\n"
with open(hdst, "w", encoding="utf-8", newline="\n") as f:
    f.write(header)

# ---- 写 font_data.c ----
cbody = '#include "font_data.h"\n\n'
cbody += "/* 字体点阵与索引表的唯一定义处 */\n"
cbody += fd_def + "\n\n"
cbody += ft_def + "\n"
with open(cdst, "w", encoding="utf-8", newline="\n") as f:
    f.write(cbody)

print("written", hdst, len(header), "bytes")
print("written", cdst, len(cbody), "bytes")
