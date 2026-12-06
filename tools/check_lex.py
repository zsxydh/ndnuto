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

"""check_lex.py — qithon 词法自检 (复刻 qithon.c lex(), 按 UTF-8 字节工作)
用法:
    python tools/check_lex.py 终端.jky [...]
    python tools/check_lex.py initramfs/apps/*.jky        # 全量
检查:
  1. 标识符不被关键字前缀吃掉 (记号起点关键字优先, 历史多次坑)
  2. 块结构配平 (定义/如果/当/对于/试试/捕获 vs 结束)
  3. 字符串闭合
  4. 裸逻辑词 (或/和) — 词法上合法但运行时是未定义变量陷阱

与 apps/qithon.c 的 KWS 表保持同步 (改关键字时两处一起改)。
"""
import sys

# KWS 表 — 必须与 apps/qithon.c 完全一致 (字节长度降序)
KWS = [
    ("鼠标是否悬停在上边".encode(), 27),
    ("里边绘制菜单项显示".encode(), 27), ("里边绘制标签显示".encode(), 24),
    ("鼠标是否点击了它".encode(), 24),
    ("里边绘制按钮显示".encode(), 24), ("里边绘制图标显示".encode(), 24),
    ("的窗口标题等于".encode(), 21), ("的窗口大小等于".encode(), 21),
    ("的背景颜色等于".encode(), 21), ("的右键事件等于".encode(), 21),
    ("的空白点击等于".encode(), 21), ("的按键事件等于".encode(), 21),
    ("里边绘制滚动条".encode(), 21),
    ("的窗口拉伸等于".encode(), 21),
    ("的图标网格等于".encode(), 21), ("绑定点击事件".encode(), 18),
    ("字体大小为".encode(), 15), ("的无框窗口".encode(), 15),
    ("否则如果".encode(), 12), ("无论如何".encode(), 12),
    ("大于等于".encode(), 12), ("小于等于".encode(), 12), ("创建名为".encode(), 12),
    ("的主窗口".encode(), 12), ("自动布局".encode(), 12), ("连接界面".encode(), 12),
    ("清除屏幕".encode(), 12), ("重新加载".encode(), 12),
    ("创建图层".encode(), 12), ("检测按钮".encode(), 12),
    ("转换为".encode(), 9), ("不等于".encode(), 9), ("浮点数".encode(), 9),
    ("布尔值".encode(), 9), ("字符串".encode(), 9), ("命名为".encode(), 9),
    ("的控件".encode(), 9),
    ("丢入".encode(), 6), ("等于".encode(), 6), ("结束".encode(), 6),
    ("定义".encode(), 6), ("如果".encode(), 6), ("否则".encode(), 6),
    ("对于".encode(), 6), ("返回".encode(), 6), ("跳出".encode(), 6),
    ("丢出".encode(), 6), ("捕获".encode(), 6), ("借用".encode(), 6),
    ("取余".encode(), 6), ("大于".encode(), 6), ("小于".encode(), 6),
    ("不是".encode(), 6), ("或者".encode(), 6), ("试试".encode(), 6),
    ("整数".encode(), 6), ("设置".encode(), 6), ("显示".encode(), 6),
    ("清空".encode(), 6), ("宽度".encode(), 6), ("颜色".encode(), 6),
    ("执行".encode(), 6),
    ("让".encode(), 3), ("把".encode(), 3), ("当".encode(), 3), ("在".encode(), 3),
    ("真".encode(), 3), ("假".encode(), 3), ("空".encode(), 3), ("和".encode(), 3),
    ("加".encode(), 3), ("减".encode(), 3), ("乘".encode(), 3), ("除".encode(), 3),
    ("幂".encode(), 3), ("问".encode(), 3), ("给".encode(), 3), ("为".encode(), 3),
    ("从".encode(), 3),
]
BLOCK_OPEN = {"定义", "如果", "当", "对于", "试试", "捕获"}
ASCII_ID = set(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_")
BARE_LOGICAL = {"或", "和", "且"}   # 裸用是运行时陷阱 (未定义变量)

def utf8_len(b):
    if b < 0x80: return 1
    if (b & 0xE0) == 0xC0: return 2
    if (b & 0xF0) == 0xE0: return 3
    if (b & 0xF8) == 0xF0: return 4
    return 0

def lex(data):
    toks, pos, line, n = [], 0, 1, len(data)
    while pos < n:
        c = data[pos]
        if c == 0x0A: line += 1; pos += 1; continue
        if c in (0x20, 0x09, 0x0D): pos += 1; continue
        if c == 0x23:  # '#'
            while pos < n and data[pos] != 0x0A: pos += 1
            continue
        if c == 0x22:  # '"'
            pos += 1; off = pos
            while pos < n and data[pos] != 0x22 and data[pos] != 0x0A: pos += 1
            if pos >= n or data[pos] != 0x22:
                raise SyntaxError(f"第{line}行: 字符串未闭合")
            toks.append(("STR", data[off:pos].decode('utf-8', 'replace'), line))
            pos += 1; continue
        if 0x30 <= c <= 0x39:  # digit
            off = pos
            while pos < n and 0x30 <= data[pos] <= 0x39: pos += 1
            if pos + 1 < n and data[pos] == 0x2E and 0x30 <= data[pos+1] <= 0x39:
                pos += 1
                while pos < n and 0x30 <= data[pos] <= 0x39: pos += 1
            toks.append(("NUM", data[off:pos].decode(), line)); continue
        if c in ASCII_ID:
            off = pos; pos += 1
            while pos < n and data[pos] in ASCII_ID: pos += 1
            toks.append(("IDENT", data[off:pos].decode(), line)); continue
        if c >= 0x80:
            for kw, ln in KWS:
                if data[pos:pos+ln] == kw:
                    toks.append(("KW", kw.decode(), line)); pos += ln
                    break
            else:
                off = pos; L = utf8_len(c)
                if not L: raise SyntaxError(f"第{line}行: 非法字符 0x{c:02X}")
                pos += L
                while pos < n:
                    c2 = data[pos]
                    if c2 >= 0x80:
                        L2 = utf8_len(c2)
                        if not L2: break
                        pos += L2; continue
                    if c2 in ASCII_ID: pos += 1; continue
                    break
                toks.append(("IDENT", data[off:pos].decode('utf-8', 'replace'), line))
            continue
        two = data[pos:pos+2]
        if two in (b"**", b"==", b"!=", b">=", b"<=", b"&&", b"||"):
            toks.append(("OP", two.decode(), line)); pos += 2; continue
        toks.append(("OP", chr(c), line)); pos += 1
    return toks

def check(path):
    data = open(path, 'rb').read()
    toks = lex(data)
    errs, depth, bare = [], 0, []
    for kind, text, line in toks:
        if kind == "KW":
            if text in BLOCK_OPEN: depth += 1
            elif text == "结束": depth -= 1
            if depth < 0:
                errs.append(f"第{line}行: 『结束』多于块开启"); depth = 0
        elif kind == "IDENT" and text in BARE_LOGICAL:
            bare.append(f"第{line}行: 裸用『{text}』 (运行时是未定义变量, 应写全 或者/和)")
    if depth != 0:
        errs.append(f"块未闭合: 还差 {depth} 个 『结束』")
    errs += bare
    kwn = sum(1 for t in toks if t[0] == "KW")
    idn = sum(1 for t in toks if t[0] == "IDENT")
    print(f"[词法] {path}: 记号 {len(toks)} (关键字 {kwn}/标识符 {idn}) 块深度 {depth}")
    for e in errs: print(f"  !! {e}")
    return len(errs) == 0

if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__); sys.exit(1)
    ok = True
    for p in sys.argv[1:]:
        try:
            ok = check(p) and ok
        except SyntaxError as e:
            print(f"  !! {p}: {e}")
            ok = False
    sys.exit(0 if ok else 1)
