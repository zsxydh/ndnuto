#!/usr/bin/env python3

# Copyright (C) 2026 zsxydh
# GPLv3 (同 tools/make_jui.py)

"""jui_editor.py - .jui 可视化编辑器 (tkinter)

用法: python tools/jui_editor.py  (或双击 tools/编辑JUI界面.bat)

设计要点 (12-15 重写, 修无响应):
  - 双缓冲思路: 数据改动只更新模型, redraw() 一次性画; 属性面板回填变量
    期间挂起 trace 回调 (self._suspend), 杜绝 "面板写回->重绘->面板写回"
    递归风暴 (上版无响应根因)。
  - 拖动中只 move 画布 item (不整体 delete/all 重建), 松手才全量重绘。
  - check_lines/validation 全部在导出时跑一次, 编辑态零校验开销。
"""
import os, sys
import tkinter as tk
from tkinter import ttk, filedialog, messagebox, simpledialog

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_jui  # build_jui / dump_jui / check_lines / kw_prefix_bad

DEF_W = {"button": 120, "label": 80, "input": 160, "scroll": 16, "textarea": 320}
DEF_H = {"button": 32, "label": 24, "input": 30, "scroll": 200, "textarea": 120}
CN = {"button": "按钮", "label": "标签", "input": "输入框",
      "scroll": "滚动条", "textarea": "输入区"}


class Ctrl:
    __slots__ = ("tp", "id", "x", "y", "w", "h", "text", "vmax", "layer")

    def __init__(self, tp, **kw):
        self.tp = tp
        self.id = kw.get("id", "")
        self.x = int(kw.get("x", 20))
        self.y = int(kw.get("y", 20))
        self.w = int(kw.get("w", DEF_W[tp]))
        self.h = int(kw.get("h", DEF_H[tp]))
        self.text = kw.get("text", "")
        self.vmax = int(kw.get("vmax", 0))
        self.layer = kw.get("layer", "")

    def to_line(self):
        p = "id=%s|x=%d|y=%d" % (self.id, self.x, self.y)
        if self.tp in ("button", "input", "textarea", "scroll"):
            p += "|w=%d|h=%d" % (self.w, self.h)
        if self.tp == "button" and self.text:
            p += "|text=%s" % self.text
        if self.tp == "scroll":
            p += "|vmax=%d" % self.vmax
        if self.layer:
            p += "|layer=%s" % self.layer
        return "%s|%s" % (self.tp, p)

    def contains(self, px, py):
        return self.x <= px <= self.x + self.w and self.y <= py <= self.y + self.h


class Editor:
    def __init__(self, root):
        self.root = root
        root.title("NDNUTO JUI 编辑器")
        self.win_w, self.win_h = 700, 400
        self.win_title, self.resizable = "NDNUTO 应用", 1
        self.ctrls = []
        self.sel = None
        self._layer_view = None      # 12-16: None=看全部层
        self._drag = None           # (ctrl, dx, dy) 拖动中
        self._resize = False        # 12-16: 右下角手柄缩放中
        self._suspend = False       # 属性回填期间挂起 trace
        self._build()
        self.redraw()

    # ---------- UI 构建 ----------

    def _build(self):
        top = ttk.Frame(self.root)
        top.pack(fill="x", padx=4, pady=3)
        ttk.Button(top, text="载入 .jui", command=self.load_jui).pack(side="left")
        ttk.Button(top, text="导出 .jui", command=self.save_jui).pack(side="left", padx=4)
        ttk.Button(top, text="新建", command=self.new_doc).pack(side="left")
        ttk.Separator(top, orient="vertical").pack(side="left", fill="y", padx=6)
        for tp in CN:
            ttk.Button(top, text="+" + CN[tp],
                       command=lambda t=tp: self.add_ctrl(t)).pack(side="left", padx=1)
        ttk.Button(top, text="删除", command=self.del_ctrl).pack(side="right")

        main = ttk.Frame(self.root)
        main.pack(fill="both", expand=True)
        self.cv = tk.Canvas(main, bg="#F0F0F0", width=1024, height=768,
                            scrollregion=(0, 0, 1024, 768))
        self.cv.pack(side="left", fill="both", expand=True, padx=4, pady=4)
        self.cv.bind("<Button-1>", self.on_press)
        self.cv.bind("<B1-Motion>", self.on_drag)
        self.cv.bind("<ButtonRelease-1>", self.on_release)

        prop = ttk.LabelFrame(main, text="属性", width=260)
        prop.pack(side="right", fill="y", padx=4, pady=4)
        prop.pack_propagate(0)
        self.vars = {}
        for key, label in (("id", "id"), ("x", "x"), ("y", "y"), ("w", "w"),
                           ("h", "h"), ("text", "文字"), ("vmax", "vmax"),
                           ("layer", "layer")):
            f = ttk.Frame(prop)
            f.pack(fill="x", padx=6, pady=2)
            ttk.Label(f, text=label, width=6).pack(side="left")
            v = tk.StringVar()
            ttk.Entry(f, textvariable=v).pack(side="left", fill="x", expand=True)
            v.trace_add("write", lambda *a, k=key: self.on_prop(k))
            self.vars[key] = v
        # 12-16: 窗口属性面板化 (不再弹对话框; 手改宽高标题)
        wf = ttk.LabelFrame(prop, text="窗口")
        wf.pack(fill="x", padx=4, pady=6)
        self.wvars = {}
        for key, label in (("ww", "宽"), ("wh", "高"), ("wt", "标题")):
            f = ttk.Frame(wf)
            f.pack(fill="x", padx=4, pady=1)
            ttk.Label(f, text=label, width=4).pack(side="left")
            v = tk.StringVar()
            ttk.Entry(f, textvariable=v).pack(side="left", fill="x", expand=True)
            v.trace_add("write", lambda *a, k=key: self.on_winvar(k))
            self.wvars[key] = v
        self.win_chk = tk.IntVar(value=1)
        self.win_chk.trace_add("write", lambda *_: self.on_winchk())
        ttk.Checkbutton(wf, text="可拉伸", variable=self.win_chk).pack(anchor="w")
        # 12-16: 图层板 (layer 板块管理; "全部" 模式看所有)
        lf = ttk.LabelFrame(prop, text="图层")
        lf.pack(fill="both", expand=True, padx=4, pady=4)
        self.layer_list = tk.Listbox(lf, height=6, exportselection=False)
        self.layer_list.pack(fill="both", expand=True, padx=2, pady=2)
        self.layer_list.bind("<<ListboxSelect>>", self.on_layer_pick)
        btnf = ttk.Frame(lf)
        btnf.pack(fill="x", pady=2)
        ttk.Button(btnf, text="加层", command=self.layer_add, width=6).pack(side="left", padx=1)
        ttk.Button(btnf, text="删层", command=self.layer_del, width=6).pack(side="left", padx=1)
        # 当前选中控件的 layer 改到选中层
        ttk.Button(lf, text="把控件移入选中层", command=self.move_sel_to_layer).pack(pady=2)

        # 12-16: Ctrl+S 快速保存 (记住上次路径, 免每次导出对话框)
        self.last_path = None
        self.root.bind("<Control-s>", lambda e: self.quick_save())
        ttk.Button(prop, text="快速保存 (Ctrl+S)", command=self.quick_save).pack(pady=4)

        self.status = ttk.Label(self.root, text="点选控件后拖动; 右下角白点调大小; Ctrl+S 保存", anchor="w")
        self.status.pack(fill="x")

    # ---------- 画布交互 ----------

    def add_ctrl(self, tp):
        c = Ctrl(tp, id=self._unique_id(tp),
                 text=CN[tp] if tp == "button" else "",
                 vmax=10 if tp == "scroll" else 0)
        self.ctrls.append(c)
        self.sel = c
        self.redraw()

    def _unique_id(self, tp):
        used = {c.id for c in self.ctrls}
        i = 1
        while "%s%d" % (CN[tp], i) in used:
            i += 1
        return "%s%d" % (CN[tp], i)

    def del_ctrl(self):
        if self.sel and self.sel in self.ctrls:
            self.ctrls.remove(self.sel)
        self.sel = None
        self.redraw()

    def on_press(self, e):
        self.sel = None
        self._drag = None
        self._resize = False
        for c in reversed(self.ctrls):
            if c.contains(e.x, e.y):
                # 12-16: 命中右下角 10px 手柄 -> 缩放模式, 否则拖动
                if (e.x >= c.x + c.w - 10 and e.y >= c.y + c.h - 10
                        and c.tp in ("button", "input", "textarea", "scroll")):
                    self.sel = c
                    self._resize = True
                else:
                    self.sel = c
                    self._drag = (c, e.x - c.x, e.y - c.y)
                break
        self.redraw()

    def on_drag(self, e):
        if self._resize and self.sel:
            # 12-16: 拖手柄 -> 改 w/h (最小 12)
            self.sel.w = max(12, e.x - self.sel.x)
            self.sel.h = max(12, e.y - self.sel.y)
            self.redraw_light()
            return
        if not self._drag:
            return
        c, dx, dy = self._drag
        c.x, c.y = max(0, e.x - dx), max(0, e.y - dy)
        self.redraw_light()   # 拖动帧: 不回填属性面板 (轻)

    def on_release(self, e):
        self._drag = None
        self._resize = False
        self.redraw()

    # ---------- 属性面板 ----------

    def on_prop(self, key):
        if self._suspend or not self.sel:
            return
        raw = self.vars[key].get()
        c = self.sel
        if key in ("x", "y", "w", "h", "vmax"):
            if raw and raw.lstrip("-").isdigit():
                setattr(c, key, int(raw))
        else:
            setattr(c, key, raw)
        self.redraw_light()

    # 12-16: 窗口可拉伸勾选
    def on_winchk(self):
        if self._suspend:
            return
        self.resizable = self.win_chk.get()
        self.redraw_light()

    # 12-16: 窗口属性面板实时 (宽/高/标题/可拉伸)
    def on_winvar(self, key):
        if self._suspend:
            return
        raw = self.wvars[key].get()
        if key == "wt":
            self.win_title = raw
        elif raw.isdigit():
            if key == "ww":
                self.win_w = max(80, int(raw))
            elif key == "wh":
                self.win_h = max(80, int(raw))
        self.redraw_light()

    # 12-16: 图层管理 ------------------------------------------------
    def layers(self):
        """全部 layer 名 (含 ''=主层; 按出现序)"""
        seen = []
        for c in self.ctrls:
            if c.layer not in seen:
                seen.append(c.layer)
        return seen

    def layer_add(self):
        name = simpledialog.askstring("加层", "层名 (留空=主层):", parent=self.root)
        if name is None:
            return
        if name and make_jui.kw_prefix_bad(name):
            messagebox.showwarning("层名非法", "层名以 qithon 关键字开头, 会切碎!")
            return
        if name == "全部":
            messagebox.showwarning("层名非法", "'全部' 是保留名")
            return
        self._layer_view = name if name else ""
        self.refresh_layers(select=name if name else "")

    def layer_del(self):
        sel = self.layer_list.curselection()
        if not sel:
            return
        name = self.layer_list.get(sel[0])
        real = "" if name == "(主层)" else name
        n = sum(1 for c in self.ctrls if c.layer == real)
        if n and not messagebox.askyesno("删层", f"层 '{name}' 有 {n} 个控件, 一起删?"):
            return
        self.ctrls = [c for c in self.ctrls if c.layer != real]
        if self.sel and self.sel.layer == real:
            self.sel = None
        self._layer_view = None
        self.redraw()

    def on_layer_pick(self, _e=None):
        sel = self.layer_list.curselection()
        if not sel:
            return
        name = self.layer_list.get(sel[0])
        self._layer_view = None if name == "全部" else ("" if name == "(主层)" else name)
        self.redraw()

    def move_sel_to_layer(self):
        if not self.sel:
            self.status.config(text="先选中一个控件")
            return
        sel = self.layer_list.curselection()
        if not sel:
            self.status.config(text="先在图层列表选一层")
            return
        name = self.layer_list.get(sel[0])
        self.sel.layer = "" if name in ("(主层)", "全部") else name
        self.redraw()

    def refresh_layers(self, select=None):
        self.layer_list.delete(0, "end")
        self.layer_list.insert("end", "全部")
        for l in self.layers():
            self.layer_list.insert("end", l if l else "(主层)")
        if select is not None:
            for i in range(self.layer_list.size()):
                if self.layer_list.get(i) == (select if select else "(主层)"):
                    self.layer_list.selection_set(i)
                    break

    # 12-16: 快速保存 (Ctrl+S; 无上次路径时才弹) --------------------
    def quick_save(self):
        text = self.to_juit()
        errs = make_jui.check_lines(text)
        errs += ["控件 %d (%s) 缺 id" % (i, c.tp)
                 for i, c in enumerate(self.ctrls, 1) if not c.id]
        if errs:
            messagebox.showerror("校验错误", "\n".join(errs))
            return
        if not self.last_path:
            p = filedialog.asksaveasfilename(title="保存 .jui (之后 Ctrl+S 不再弹)",
                                             defaultextension=".jui",
                                             filetypes=[("JUI 界面", "*.jui")],
                                             initialdir=self._apps_dir())
            if not p:
                return
            self.last_path = p
        blob = make_jui.build_jui(text)
        with open(self.last_path, "wb") as f:
            f.write(blob)
        ok = make_jui.dump_jui(blob) == text
        self.status.config(text="已保存 %s (%d B) %s"
                           % (self.last_path, len(blob), "OK" if ok else "回读不一致!"))

    def win_props(self):
        w = simpledialog.askinteger("窗口", "宽", initialvalue=self.win_w,
                                    parent=self.root)
        h = simpledialog.askinteger("窗口", "高", initialvalue=self.win_h,
                                    parent=self.root)
        t = simpledialog.askstring("窗口", "标题", initialvalue=self.win_title,
                                   parent=self.root)
        if w:
            self.win_w = w
        if h:
            self.win_h = h
        if t is not None:
            self.win_title = t
        self.redraw()

    # ---------- 渲染 ----------

    def redraw_light(self):
        """拖动/属性帧: 全量重建但零附加逻辑 (tk delete/all + 重画很便宜,
        上版卡是因为属性回填触发递归, 本版 _suspend 已断; 保守再走轻画)"""
        self.redraw(fill_props=False)

    def redraw(self, fill_props=True):
        cv = self.cv
        cv.delete("all")
        # 窗口壳 + 标题栏
        cv.create_rectangle(0, 0, self.win_w, self.win_h, fill="#E8E8E8",
                            outline="#888", width=2)
        cv.create_rectangle(0, 0, self.win_w, 22, fill="#3450D8", outline="")
        cv.create_text(6, 4, text=self.win_title, anchor="nw", fill="white")
        if self.resizable == 0:
            cv.create_text(self.win_w - 6, 4, text="锁", anchor="ne", fill="white")
        for c in self.ctrls:
            # 12-16: 图层视图过滤 (选中某层时只画该层; None=全部)
            lv = getattr(self, "_layer_view", None)
            if lv is not None and c.layer != lv:
                continue
            sel = (c is self.sel)
            edge = ("#D00", 2) if sel else ("#666", 1)
            if c.tp == "button":
                cv.create_rectangle(c.x, c.y, c.x + c.w, c.y + c.h,
                                    fill="#3450D8", outline=edge[0], width=edge[1])
                cv.create_text(c.x + c.w // 2, c.y + c.h // 2,
                               text=(c.text or c.id), fill="white")
            elif c.tp == "label":
                cv.create_text(c.x, c.y, text=(c.text or c.id), anchor="nw")
                if sel:
                    cv.create_rectangle(c.x - 2, c.y - 2, c.x + c.w + 2,
                                        c.y + c.h + 2, outline=edge[0],
                                        width=edge[1], dash=(3, 3))
            elif c.tp in ("input", "textarea"):
                cv.create_rectangle(c.x, c.y, c.x + c.w, c.y + c.h,
                                    fill="white", outline=edge[0], width=edge[1])
                hint = c.id[:10] if c.tp == "input" else "↵ " + c.id[:8]
                cv.create_text(c.x + 4, c.y + 4, text=hint, anchor="nw",
                               fill="#AAA")
            elif c.tp == "scroll":
                cv.create_rectangle(c.x, c.y, c.x + c.w, c.y + c.h,
                                    fill="#D8DCE4", outline=edge[0], width=edge[1])
                frac_top = c.y + 2
                frac_h = max(10, (c.h - 4) // 4)
                cv.create_rectangle(c.x + 2, frac_top, c.x + c.w - 2,
                                    frac_top + frac_h, fill="#506070", outline="")
            # 12-16: 选中控件右下角缩放手柄 (白点) + 图层名标注
            if sel and c.tp in ("button", "input", "textarea", "scroll"):
                cv.create_oval(c.x + c.w - 8, c.y + c.h - 8,
                               c.x + c.w + 2, c.y + c.h + 2,
                               fill="#FFF", outline="#D00", width=2)
            if c.layer:
                cv.create_text(c.x + c.w, c.y - 10, text="[" + c.layer + "]",
                               anchor="se", fill="#888")
        # 属性面板回填 (挂起 trace, 断递归)
        if fill_props and self.sel:
            self._suspend = True
            c = self.sel
            vals = {"id": c.id, "x": c.x, "y": c.y, "w": c.w, "h": c.h,
                    "text": c.text, "vmax": c.vmax if c.tp == "scroll" else "",
                    "layer": c.layer}
            for k, v in vals.items():
                self.vars[k].set(str(v))
            self._suspend = False
        # 12-16: 窗口属性面板回填 + 图层列表刷新 (suspend 保护)
        if fill_props:
            self._suspend = True
            self.wvars["ww"].set(str(self.win_w))
            self.wvars["wh"].set(str(self.win_h))
            self.wvars["wt"].set(self.win_title)
            self.win_chk.set(self.resizable)
            self._suspend = False
            if hasattr(self, "layer_list"):
                self.refresh_layers()
        # 状态栏 (选中 + 关键字预警)
        if self.sel:
            bad = make_jui.kw_prefix_bad(self.sel.id) if self.sel.id else None
            msg = "选中: %s 『%s』" % (self.sel.tp, self.sel.id)
            if bad:
                msg += "  ⚠ id 以关键字『%s』开头, 会切碎!" % bad
            self.status.config(text=msg, foreground="#B00" if bad else "#333")
        else:
            self.status.config(text="点选控件后拖动; 右下角白点调大小; Ctrl+S 保存",
                               foreground="#333")

    # ---------- 文本 <-> 模型 ----------

    def to_juit(self):
        lines = ["win|w=%d|h=%d|title=%s" % (self.win_w, self.win_h, self.win_title)]
        if self.resizable == 0:
            lines[0] += "|resizable=0"
        lines += [c.to_line() for c in self.ctrls]
        return "\n".join(lines) + "\n"

    def from_juit(self, text):
        self.ctrls = []
        for line in text.splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split("|")
            kv = dict(p.split("=", 1) for p in parts[1:] if "=" in p)
            tp = parts[0]
            if tp == "win":
                self.win_w = int(kv.get("w", 700))
                self.win_h = int(kv.get("h", 400))
                self.win_title = kv.get("title", "")
                self.resizable = int(kv.get("resizable", 1))
            elif tp in CN:
                self.ctrls.append(Ctrl(tp, **kv))
        self.sel = None
        self._layer_view = None
        self.last_path = None      # 12-16: 载入新文件后旧快速保存路径作废
        self.redraw()

    # ---------- 文件 ----------

    def _apps_dir(self):
        return os.path.join(os.path.dirname(os.path.dirname(
            os.path.abspath(__file__))), "initramfs", "apps")

    def load_jui(self):
        p = filedialog.askopenfilename(title="载入 .jui",
                                       filetypes=[("JUI 界面", "*.jui")],
                                       initialdir=self._apps_dir())
        if not p:
            return
        with open(p, "rb") as f:
            try:
                self.from_juit(make_jui.dump_jui(f.read()))
            except SystemExit as e:
                messagebox.showerror("载入失败", str(e))
                return
        self.status.config(text="已载入 " + os.path.basename(p))

    def save_jui(self):
        text = self.to_juit()
        errs = make_jui.check_lines(text)
        errs += ["控件 %d (%s) 缺 id" % (i, c.tp)
                 for i, c in enumerate(self.ctrls, 1) if not c.id]
        if errs:
            messagebox.showerror("校验错误", "\n".join(errs))
            return
        p = filedialog.asksaveasfilename(title="导出 .jui",
                                         defaultextension=".jui",
                                         filetypes=[("JUI 界面", "*.jui")],
                                         initialdir=self._apps_dir())
        if not p:
            return
        blob = make_jui.build_jui(text)
        with open(p, "wb") as f:
            f.write(blob)
        ok = make_jui.dump_jui(blob) == text
        self.status.config(text="导出 %s (%d B) 回读: %s"
                           % (p, len(blob), "OK" if ok else "不一致!"))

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
