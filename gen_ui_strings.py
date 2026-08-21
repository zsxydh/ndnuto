#!/usr/bin/env python3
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
