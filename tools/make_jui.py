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

"""make_jui.py - .jui 界面文件编译器 (8.16)

把纯文本 UI 描述编译成 .jui 二进制容器 (格式与 tools/ui-editor.html
的 buildContainer + swapEnds 完全一致 —— 生成的 .jui 可以直接用
ui-editor.html 的"载入 .jui"打开继续编辑)。

用法:
  编译:  python tools/make_jui.py 输入.juit 输出.jui
  反解:  python tools/make_jui.py --dump 某文件.jui
  自检:  python tools/make_jui.py --selftest

输入 .juit 就是 ui 文本段 (每行一个控件, UTF-8):
  win|w=700|h=640|title=NDNUTO 文件管理器
  button|id=返回按钮|x=12|y=0|w=120|h=32|text=返回上一级|color=3450D8
  label|id=路径标签|x=150|y=0|text=[根目录]
  scroll|id=滚动条|y=76|h=336|vmax=10
  (可选 layer=层名 字段, 供 qithon 创建图层 按 层 加载)

二进制布局 (ui-editor.html buildContainer 同款):
  [0..3]  magic "JUI1"
  [4..7]  版本 = 1 (le32)
  [8..11] ui 文本段偏移 (le32) = 20 + 16*R
  [12..15] ui 文本段长度 (le32)
  [16..19] 资源表项数 R (le32; 本工具 0 —— 贴图走编辑器)
  [20..]  ui 文本段 (UTF-8)
最后 swapEnds: 首尾 min(len/2, 512) 字节对调 ("混金烤" 呈损坏态, 自反还原)
"""
import sys, struct, io

# qithon 全部关键字 (与 apps/qithon.c KWS 表同步; 改关键字时两处一起改)。
# .jui 的 id / layer 名会成为 qithon 代码里的变量, 不能以关键字开头 ——
# 词法器会前缀吃掉 (历史坑: 结束按钮 撞 结束 / 返回按钮 撞 返回)。
QKWS = [w.encode("utf-8") for w in (
    "鼠标是否悬停在上边", "里边绘制菜单项显示", "鼠标是否点击了它",
    "里边绘制标签显示", "里边绘制按钮显示", "里边绘制图标显示",
    "里边绘制滚动条", "的窗口标题等于", "的窗口大小等于", "的背景颜色等于",
    "的右键事件等于", "的空白点击等于", "的按键事件等于", "的图标网格等于",
    "的窗口拉伸等于",
    "绑定点击事件", "字体大小为", "的无框窗口", "否则如果", "无论如何",
    "大于等于", "小于等于", "创建名为", "的主窗口", "自动布局", "连接界面",
    "清除屏幕", "重新加载", "创建图层", "检测按钮", "转换为", "不等于",
    "浮点数", "布尔值", "字符串", "命名为", "的控件", "创建名为", "连接",
    "取入", "等于", "结束", "定义", "如果", "否则", "对于", "返回", "跳出",
    "丢出", "捕获", "借用", "取余", "大于", "小于", "不是", "或者", "试试",
    "整数", "设置", "显示", "清空", "宽度", "颜色", "执行", "让", "把", "当",
    "在", "真", "假", "空", "和", "加", "减", "乘", "除", "幂", "问", "给",
    "为", "从", "是文件夹",
)]

def kw_prefix_bad(name: str):
    """id/layer 名以 qithon 关键字开头 -> 词法会切碎, 必须改名"""
    nb = name.encode("utf-8")
    for kw in QKWS:
        if nb.startswith(kw):
            return kw.decode("utf-8")
    return None

def swap_ends(buf: bytes) -> bytes:
    n = min(len(buf) // 2, 512)
    b = bytearray(buf)
    b[0:n], b[len(b)-n:] = b[len(b)-n:], b[0:n]
    return bytes(b)

def build_jui(ui_text: str) -> bytes:
    ui = ui_text.encode("utf-8")
    R = 0
    ui_off = 20 + 16 * R
    total = ui_off + len(ui)
    head = b"JUI1" + struct.pack("<IIII", 1, ui_off, len(ui), R)
    return swap_ends(head + ui)

def dump_jui(data: bytes) -> str:
    raw = swap_ends(data)          # 自反还原
    if len(raw) < 20 or raw[0:4] != b"JUI1":
        raise SystemExit("不是有效的 .jui (magic 不符)")
    _ver, ui_off, ui_len, R = struct.unpack("<IIII", raw[4:20])
    if ui_off + ui_len > len(raw) or R > 16:
        raise SystemExit(".jui 段表越界")
    return raw[ui_off:ui_off + ui_len].decode("utf-8", errors="replace")

def check_lines(text: str):
    """行级校验: 类型/id/x/y 必备字段 + 重复 id 检查"""
    ids, errs, wins = set(), [], 0
    for ln, line in enumerate(text.splitlines(), 1):
        line = line.rstrip()
        if not line or line.startswith("#"):
            continue
        parts = line.split("|")
        tp = parts[0]
        if tp == "win":
            wins += 1
            continue
        kv = {}
        for p in parts[1:]:
            if "=" in p:
                k, v = p.split("=", 1)
                kv[k] = v
        if tp not in ("button", "label", "input", "image", "scroll", "textarea"):
            errs.append(f"L{ln}: 未知控件类型 '{tp}'")
            continue
        if not kv.get("id"):
            errs.append(f"L{ln}: {tp} 缺 id (qithon 代码靠 id 变量操作控件)")
        else:
            bad = kw_prefix_bad(kv["id"])
            if bad:
                errs.append(f"L{ln}: id '{kv['id']}' 以关键字『{bad}』开头 —— "
                           f"词法会切碎, 改名 (如 结束按钮->终止按钮)")
            if kv["id"] in ids:
                errs.append(f"L{ln}: id '{kv['id']}' 重复")
            else:
                ids.add(kv["id"])
        if "layer" in kv:
            bad = kw_prefix_bad(kv["layer"])
            if bad:
                errs.append(f"L{ln}: layer '{kv['layer']}' 以关键字『{bad}』开头, 改名")
        if "x" not in kv and tp != "scroll":
            errs.append(f"L{ln}: {tp} 缺 x")
        if "y" not in kv:
            errs.append(f"L{ln}: {tp} 缺 y")
    if wins != 1:
        errs.append(f"win 行应恰好 1 行, 实际 {wins}")
    return errs

def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "--selftest":
        txt = ("win|w=400|h=300|title=测试\n"
               "button|id=确定|x=20|y=240|w=100|h=32|text=确定\n")
        jui = build_jui(txt)
        back = dump_jui(jui)
        print("[selftest] magic: %s" % ("OK" if dump_jui(jui) == back else "FAIL"))
        print("[selftest] 文本回读一致: %s" % ("OK" if back == txt else "FAIL"))
        print("[selftest] 尺寸: %d B (应 20+43=%d)" % (len(jui), 20 + len(txt.encode())))
        sys.exit(0 if back == txt else 1)
    if len(sys.argv) >= 3 and sys.argv[1] == "--dump":
        with open(sys.argv[2], "rb") as f:
            print(dump_jui(f.read()), end="")
        return
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(1)
    src, dst = sys.argv[1], sys.argv[2]
    with io.open(src, "r", encoding="utf-8") as f:
        text = f.read()
    if not text.endswith("\n"):
        text += "\n"
    errs = check_lines(text)
    if errs:
        for e in errs:
            print("[jui] 错误: %s" % e)
        sys.exit(1)
    blob = build_jui(text)
    with open(dst, "wb") as f:
        f.write(blob)
    # 编译后立即回读校验 (杜绝"写坏了还不知道")
    with open(dst, "rb") as f:
        back = dump_jui(f.read())
    status = "OK" if back == text else "FAIL(回读不一致!)"
    print("[jui] %s -> %s (%d B) 回读校验: %s" % (src, dst, len(blob), status))
    sys.exit(0 if back == text else 1)

if __name__ == "__main__":
    main()
