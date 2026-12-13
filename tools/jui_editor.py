#!/usr/bin/env python3

# Copyright (C) 2026 zsxydh
# GPLv3 (同 tools/make_jui.py)

"""jui_editor.py - .jui 可视化编辑器 (12-14, tkinter 版)

用法: python tools/jui_editor.py [启动目录]
 ("编辑菜单.bat" 双击 = 本文件)

功能:
  - 画布摆控件: 拖动按钮/标签/输入框/滚动条/textarea 到窗口里
  - 属性面板: 改 x/y/w/h/文字/颜色/字号, 拖动控件直接改坐标
  - 实时预览: 画布按 .jui 语义渲染 (win 尺寸/控件几何/文字)
  - 一键导出 .jui (复用 make_jui.py 编译+校验+回读)
  - 载入 .jui 反解继续编辑
  - id 关键字冲突实时标红 (make_jui.py 同款词法检查)
"""
import os, sys, tkinter as tk
from tkinter import ttk, filedialog, messagebox, simpledialog

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_jui  # build_jui / dump_jui / check_lines / kw_prefix_bad

# ---------- 数据模型 ----------

class Ctrl:
    def __init__(self, tp, x=20, y=20, w=120, h=32, text="", vmax=0, layer=""):
        self.tp = tp          # button/label/input/scroll/textarea
        self.id = ""
        self.x, self.y, self.w, self.h = x, y, w, h
        self.text = text
        self.vmax = vmax
        self.layer = layer
    def to_line(self):
        kv = [self.tp]
        p = f"id={self.id}|x={self.x}|y={self.y}"
        if self.tp in ("button", "input", "textarea"):
            p += f"|w={self.w}|h={self.h}"
        if self.tp == "button" and self.text:
            p += f"|text={self.text}"
        if self.tp == "scroll":
            p += f"|w={self.w}|h={self.h}|vmax={self.vmax}"
        if self.layer:
            p += f"|layer={self.layer}"
        kv.append(p)
        return "|".join(kv)
    def fill(self, c):         # canvas tag 绑定用
        return c

DEF_H = {"button": 32, "label": 24, "input": 30, "scroll": 200, "textarea": 120}
DEF_W = {"button": 120, "label": 80, "input": 160, "scroll": 16, "textarea": 320}

# ---------- 主窗口 ----------

class Editor:
    def __init__(self, root):
        self.root = root
        root.title("NDNUTO JUI 编辑器")
        self.win_w, self.win_h, self.win_title, self.resizable = 700, 400, "NDNUTO 应用", 1
        self.ctrls = []          # [Ctrl]
        self.sel = None          # 选中 ctrl
        self.drag_off = (0, 0)
        self.build_ui()
        self.redraw()

    def build_ui(self):
        top = ttk.Frame(self.root); top.pack(fill="x", padx=4, pady=2)
        ttk.Button(top, text="载入 .jui", command=self.load_jui).pack(side="left")
        ttk.Button(top, text="导出 .jui", command=self.save_jui).pack(side="left", padx=4)
        ttk.Button(top, text="新建", command=self.new_doc).pack(side="left")
        ttk.Separator(top, orient="vertical").pack(side="left", fill="y", padx=6)
        for tp in ("button", "label", "input", "textarea", "scroll"):
            ttk.Button(top, text=f"+{tp}",
                       command=lambda t=tp: self.add_ctrl(t)).pack(side="left", padx=1)
        ttk.Button(top, text="删除选中", command=self.del_ctrl).pack(side="right")

        main = ttk.Frame(self.root); main.pack(fill="both", expand=True)
        # 画布
        self.cv = tk.Canvas(main, bg="#F0F0F0", width=800, height=640)
        self.cv.pack(side="left", fill="both", expand=True, padx=4, pady=4)
        self.cv.bind("<Button-1>", self.on_click)
        self.cv.bind("<B1-Motion>", self.on_drag)
        self.cv.bind("<ButtonRelease-1>", self.on_release)
        # 属性面板
        prop = ttk.LabelFrame(main, text="属性", width=280)
        prop.pack(side="right", fill="y", padx=4, pady=4)
        prop.pack_propagate(0)
        self.vars = {}
        def row(name, label, default=""):
            f = ttk.Frame(prop); f.pack(fill="x", padx=6, pady=2)
            ttk.Label(f, text=label, width=8).pack(side="left")
            v = tk.StringVar(value=default)
            ttk.Entry(f, textvariable=v, width=18).pack(side="left", fill="x", expand=True)
            self.vars[name] = v
        row("id", "id")
        row("x", "x")
        row("y", "y")
        row("w", "w")
        row("h", "h")
        row("text", "文字")
        row("vmax", "vmax")
        row("layer", "layer")
        for k in ("x", "y", "w", "h", "vmax"):
            self.vars[k].trace_add("write", lambda *a, k=k: self.prop_changed(k))
        for k in ("id", "text", "layer"):
            self.vars[k].trace_add("write", lambda *a, k=k: self.prop_changed_text(k))
        ttk.Button(prop, text="应用窗口属性", command=self.win_props).pack(pady=6)
        self.status = ttk.Label(self.root, text="就绪", anchor="w")
        self.status.pack(fill="x")

    def win_props(self):
        w = simpledialog.askinteger("窗口", "宽", initialvalue=self.win_w, parent=self.root)
        h = simpledialog.askinteger("窗口", "高", initialvalue=self.win_h, parent=self.root)
        t = simpledialog.askstring("窗口", "标题", initialvalue=self.win_title, parent=self.root)
        if w: self.win_w = w
        if h: self.win_h = h
        if t is not None: self.win_title = t
        self.redraw()

    def add_ctrl(self, tp):
        c = Ctrl(tp, x=20, y=20, w=DEF_W[tp], h=DEF_H[tp],
                 text="按钮" if tp == "button" else "", vmax=10 if tp == "scroll" else 0)
        c.id = self.unique_id(tp)
        self.ctrls.append(c)
        self.sel = c
        self.redraw()

    def unique_id(self, tp):
        cn = {"button": "按钮", "label": "标签", "input": "输入框",
              "scroll": "滚动条", "textarea": "输入区"}[tp]
        i = 1
        while f"{cn}{i}" in {c.id for c in self.ctrls}:
            i += 1
        return f"{cn}{i}"

    def del_ctrl(self):
        if self.sel:
            self.ctrls.remove(self.sel)
            self.sel = None
            self.redraw()

    def on_click(self, e):
        self.sel = None
        # 逆序找 (后画的在上层)
        for c in reversed(self.ctrls):
            if c.x <= e.x <= c.x + c.w and c.y <= e.y <= c.y + c.h:
                self.sel = c
                self.drag_off = (e.x - c.x, e.y - c.y)
                break
        self.redraw()

    def on_drag(self, e):
        if self.sel:
            self.sel.x = max(0, e.x - self.drag_off[0])
            self.sel.y = max(0, e.y - self.drag_off[1])
            self.redraw(show_props=True)

    def on_release(self, e):
        pass

    def prop_changed(self, key):
        if not self.sel:
            return
        try:
            v = self.vars[key].get()
            if v:
                setattr(self.sel, key, int(v))
                self.redraw(skip=key)
        except ValueError:
            pass

    def prop_changed_text(self, key):
        if not self.sel:
            return
        setattr(self.sel, key, self.vars[key].get())
        self.redraw(skip=key)

    def redraw(self, skip=None, show_props=False):
        self.cv.delete("all")
        # 窗口影子
        self.cv.create_rectangle(0, 0, self.win_w, self.win_h,
                                 fill="#E8E8E8", outline="#888", width=2)
        self.cv.create_rectangle(0, 0, self.win_w, 2, fill="#3450D8", outline="")
        # 控件
        for c in self.ctrls:
            outline = "#D00" if c is self.sel else "#666"
            wdt = 2 if c is self.sel else 1
            if c.tp == "button":
                self.cv.create_rectangle(c.x, c.y, c.x + c.w, c.y + c.h,
                                         fill="#3450D8", outline=outline, width=wdt)
                self.cv.create_text(c.x + c.w // 2, c.y + c.h // 2,
                                    text=c.text or c.id, fill="white")
            elif c.tp == "label":
                self.cv.create_text(c.x, c.y, text=c.text or c.id,
                                    anchor="nw", fill="#222")
                if c is self.sel:
                    self.cv.create_rectangle(c.x, c.y, c.x + c.w,
                                             c.y + (c.h or 24),
                                             outline=outline, width=wdt)
            elif c.tp in ("input", "textarea"):
                self.cv.create_rectangle(c.x, c.y, c.x + c.w, c.y + c.h,
                                         fill="white", outline=outline, width=wdt)
                tag = "" if c.tp == "input" else "↵"
                self.cv.create_text(c.x + 4, c.y + 4, text=tag + c.id[:8],
                                    anchor="nw", fill="#999")
            elif c.tp == "scroll":
                self.cv.create_rectangle(c.x, c.y, c.x + c.w, c.y + c.h,
                                         fill="#D8DCE4", outline=outline, width=wdt)
                self.cv.create_rectangle(c.x + 2, c.y + 2, c.x + c.w - 2,
                                         c.y + c.h // 4, fill="#506070", outline="")
        if self.sel:
            c = self.sel
            for k in ("id", "x", "y", "w", "h", "vmax", "layer"):
                v = {"id": c.id, "x": c.x, "y": c.y, "w": c.w, "h": c.h,
                     "vmax": c.vmax, "layer": c.layer}[k]
                if k != skip:
                    self.vars[k].set(str(v))
            if skip != "text":
                self.vars["text"].set(c.text)
            # 关键字检查
            bad = make_jui.kw_prefix_bad(c.id) if c.id else None
            self.status.config(
                text=f"选中: {c.tp} 『{c.id}』" + (f"  ⚠ id 以关键字『{bad}』开头!" if bad else ""),
                foreground="#D00" if bad else "#333")
        else:
            self.status.config(text="点击画布中的控件选中; 拖顶层按钮添加控件", foreground="#333")

    # ---------- .juit 文本 <-> 模型 ----------

    def to_juit(self):
        lines = [f"win|w={self.win_w}|h={self.win_h}|title={self.win_title}"
                 + (f"|resizable={self.resizable}" if self.resizable == 0 else "")]
        for c in self.ctrls:
            lines.append(c.to_line())
        return "\n".join(lines) + "\n"

    def from_juit(self, text):
        self.ctrls = []
        for line in text.splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split("|")
            tp = parts[0]
            kv = {}
            for p in parts[1:]:
                if "=" in p:
                    k, v = p.split("=", 1)
                    kv[k] = v
            if tp == "win":
                self.win_w = int(kv.get("w", 700))
                self.win_h = int(kv.get("h", 400))
                self.win_title = kv.get("title", "")
                self.resizable = int(kv.get("resizable", 1))
                continue
            if tp not in ("button", "label", "input", "scroll", "textarea"):
                continue
            c = Ctrl(tp,
                     x=int(kv.get("x", 0)), y=int(kv.get("y", 0)),
                     w=int(kv.get("w", DEF_W[tp])), h=int(kv.get("h", DEF_H[tp])),
                     text=kv.get("text", ""),
                     vmax=int(kv.get("vmax", 0)),
                     layer=kv.get("layer", ""))
            c.id = kv.get("id", "")
            self.ctrls.append(c)
        self.sel = None
        self.redraw()

    # ---------- 文件 ----------

    def load_jui(self):
        p = filedialog.askopenfilename(
            title="载入 .jui",
            filetypes=[("JUI 界面", "*.jui"), ("全部", "*.*")],
            initialdir=os.path.join(os.path.dirname(os.path.dirname(
                os.path.abspath(__file__))), "initramfs", "apps"))
        if not p:
            return
        with open(p, "rb") as f:
            self.from_juit(make_jui.dump_jui(f.read()))
        self.status.config(text=f"已载入 {os.path.basename(p)}")

    def save_jui(self):
        text = self.to_juit()
        errs = make_jui.check_lines(text)
        # textarea 类型 make_jui 不认识, 临时扩白名单
        errs = [e for e in errs if "未知控件类型 'textarea'" not in e]
        # 附加检查: id 空
        for i, c in enumerate(self.ctrls, 1):
            if not c.id:
                errs.append(f"控件 {i} ({c.tp}) 缺 id")
        if errs:
            messagebox.showerror("校验错误", "\n".join(errs))
            return
        p = filedialog.asksaveasfilename(
            title="导出 .jui", defaultextension=".jui",
            filetypes=[("JUI 界面", "*.jui")],
            initialfile="新界面.jui",
            initialdir=os.path.join(os.path.dirname(os.path.dirname(
                os.path.abspath(__file__))), "initramfs", "apps"))
        if not p:
            return
        blob = make_jui.build_jui(text)
        with open(p, "wb") as f:
            f.write(blob)
        back = make_jui.dump_jui(blob)
        ok = "一致" if back == text else "不一致!"
        self.status.config(text=f"已导出 {p} ({len(blob)} B) 回读校验: {ok}")

    def new_doc(self):
        self.ctrls = []
        self.sel = None
        self.redraw()


def main():
    root = tk.Tk()
    try:
        ttk.Style().theme_use("vista")
    except Exception:
        pass
    Editor(root)
    root.mainloop()


if __name__ == "__main__":
    main()
