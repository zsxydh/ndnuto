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
"""生成示例 .jui 文件 (与 tools/ui-editor.html 导出格式完全一致)
用法: python tools/gen_jui.py > initramfs/apps/演示界面.jui
容器 = 头部20B + 资源表 + UI文本段 + RLE资源; 首尾512B对调 (混金烤)"""
import struct, sys

def rle_encode(rgba):           # rgba: bytes, len = w*h*4
    out = []
    n = len(rgba) // 4
    i = 0
    while i < n:
        v = struct.unpack_from("<I", rgba, i*4)[0]
        c = 1
        while i+c < n and struct.unpack_from("<I", rgba, (i+c)*4)[0] == v and c < 0xFFFF:
            c += 1
        out.append(c); out.append(v); i += c
    return struct.pack(f"<{len(out)}I", *out)

def make_img(w, h, fn):
    """生成 w×h RGBA 像素 (A=255), fn(x,y)->(r,g,b)"""
    px = bytearray(w*h*4)
    for y in range(h):
        for x in range(w):
            r, g, b = fn(x, y)
            o = (y*w + x) * 4
            px[o] = r; px[o+1] = g; px[o+2] = b; px[o+3] = 255
    return bytes(px)

# 控件: win + 1 label + 1 input + 1 button + 1 image(渐变 64×64)
win = "win|w=400|h=300|title=演示应用"
ctrls = [
    f"button|id=btn1|x=20|y=240|w=90|h=34|text=确定",
    f"label|id=lbl1|x=20|y=20|w=300|h=22|text=你好 NDNUTO，点击确定看输入框内容",
    f"input|id=inp1|x=20|y=60|w=300|h=32",
    f"image|id=img1|x=240|y=120|asset=bg1",
]
ui_str = "\n".join([win] + ctrls) + "\n"
ui_bytes = ui_str.encode("utf-8")

# 资源: 32×32 对角渐变 (小图限 64×64, .jui 限 16KB)
img = make_img(32, 32, lambda x, y: (x*8, y*8, 128))
rle = rle_encode(img)
res = {"bg1": (32, 32, rle)}

# 组装
R = len(res)
ui_off = 20 + 16*R
entries = []
cur = ui_off + len(ui_bytes)
for name, (w, h, rle_data) in res.items():
    total = 8 + len(rle_data)
    entries.append((name, cur, total, w, h, rle_data))
    cur += total

buf = bytearray(cur)
buf[0:4] = b"JUI1"
struct.pack_into("<I", buf, 4, 1)
struct.pack_into("<I", buf, 8, ui_off)
struct.pack_into("<I", buf, 12, len(ui_bytes))
struct.pack_into("<I", buf, 16, R)
for i, (name, off, total, w, h, rle_data) in enumerate(entries):
    b = 20 + i*16
    nm = name.encode()[:8].ljust(8, b"\0")
    buf[b:b+8] = nm
    struct.pack_into("<I", buf, b+8, off)
    struct.pack_into("<I", buf, b+12, total)
buf[ui_off:ui_off+len(ui_bytes)] = ui_bytes
for name, off, total, w, h, rle_data in entries:
    struct.pack_into("<I", buf, off, w)
    struct.pack_into("<I", buf, off+4, h)
    buf[off+8:off+8+len(rle_data)] = rle_data

# 首尾 512B 对调 (混金烤)
N = 512 if len(buf) >= 1024 else len(buf)//2
head = buf[:N]; tail = buf[len(buf)-N:]
buf[:N] = tail; buf[len(buf)-N:] = head

# 直接写文件 (不用 stdout, 避免 PowerShell > 重定向 UTF-16 编码破坏二进制)
out_path = sys.argv[1] if len(sys.argv) > 1 else "initramfs/apps/演示界面.jui"
with open(out_path, "wb") as f:
    f.write(bytes(buf))
print(f"OK: 写入 {out_path} ({len(buf)} B)")
