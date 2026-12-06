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
"""生成 UI 字符串的 GB2312 编码, 供 kernel.c 使用"""

strings = {
    'TITLE':   'GRND 启动器',
    'MENU':    '主菜单',
    'RES':     '分辨率: ',
    'X':       ' x ',
    'FB':      '帧缓冲地址: ',
    'ITEM1':   '[1] 启动内核',
    'ITEM2':   '[2] 系统信息',
    'ITEM3':   '[3] 重启',
    'ITEM4':   '[4] 关机',
    'PROMPT':  '请按键: ',
    'MSG1':    '正在加载内核...',
    'MSG2':    '系统信息就绪',
    'MSG3':    '正在重启...',
    'MSG4':    '正在关机...',
}

for name, text in strings.items():
    gb_bytes = bytearray()
    for ch in text:
        if ord(ch) < 0x80:
            gb_bytes.append(ord(ch))
        else:
            gb_bytes.extend(ch.encode('gb2312'))
    gb_bytes.append(0x00)  # null terminator
    hex_str = ','.join(f'0x{b:02X}' for b in gb_bytes)
    print(f'// {name} = "{text}"')
    print(f'{{ {hex_str} }};')
    print()
