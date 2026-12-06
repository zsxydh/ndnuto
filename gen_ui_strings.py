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
"""生成中文 UI 字符串的 UTF-16 LE 编码"""

strings = {
    'TITLE': "GRND 启动器",
    'MENU': "主菜单",
    'RES': "分辨率: ",
    'FB': "帧缓冲地址: ",
    'I1': "[1] 启动内核",
    'I2': "[2] 系统信息",
    'I3': "[3] 重启",
    'I4': "[4] 关机",
    'PROMPT': "请按键: ",
    'LOADING': "正在加载内核...",
    'INFO': "系统信息就绪",
    'REBOOT': "正在重启...",
    'SHUTDOWN': "正在关机...",
}

for name, text in strings.items():
    utf16_bytes = bytearray()
    for ch in text:
        b = ch.encode('utf-16-le')
        utf16_bytes.extend(b)
    utf16_bytes.extend(b'\x00\x00')  # null terminator (u16 0)
    hex_str = ','.join(f'0x{b:02X}' for b in utf16_bytes)
    print(f'// {name} = "{text}"')
    print(f'{{ {hex_str} }};')
    print()
