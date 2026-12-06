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

# JUI — 可视化 UI 格式与编辑器方案（阶段 8.8）

> 目标一句话：**Windows 上跑一个图形化 UI 编辑器（拖放设计），编译出 `.jui` 文件（本质=压缩容器+首尾对调加密），GRND 系统端只负责加载渲染；应用代码（qithon）可引用 `.jui` 里的按钮/输入框/图片等控件**。从此应用 UI 由用户自己画，不再由 AI 手写坐标。

---

## 1. 总体架构

| 角色 | 宿主 | 文件 | 说明 |
|------|------|------|------|
| UI 编辑器（开发环境） | Windows 浏览器 | `tools/ui-editor.html` | 单文件 HTML，双击浏览器打开；拖放控件、属性面板、JPG 贴图导入、导出 `.jui` |
| `.jui` 文件 | — | `xxx.jui` | 界面描述文本 + 压缩像素资源，装进二进制容器后**首尾对调**（"损坏"态） |
| GRND 端加载器 | 系统 | `qithon.c` native `加载界面` | 读 `.jui` → 对调还原 → 解析容器 → 逐控件创建 → 控件 id 注入为 qithon 变量 |
| 应用代码 | 系统 | `xxx.jky` | `加载界面("/apps/x.jui")` 后直接引用控件变量、绑定事件 |

**职责边界**：系统里只加载渲染，不做开发；编辑器只在 Windows 上。

## 2. `.jui` 容器格式

### 2.1 明文容器（加密前）

小端 32bit。头部 20B + 资源表 + UI 文本段 + 资源数据段。

```
偏移   长度   内容
0      4     magic "JUI1"
4      4     版本 = 1
8      4     UI 段偏移
12     4     UI 段长度
16     4     资源数 R
20     16R   资源表[R]: 每项 { 名8B | 偏移4B | 长度4B }
...          UI 段（UTF-8 文本，行式控件描述）
...          资源数据段，每资源: { 宽4B | 高4B | RLE 像素 }
```

限制（v1）：总文件 ≤ 64KB（qithon 加载缓冲）；单图 ≤ 128×128（内核图片池 64KB/张）。

### 2.2 UI 段（行式 KV，非 JSON，qithon 端零库解析）

每行一个控件，`|` 分隔字段，字段内可含空格：

```
win|w=400|h=300|title=我的应用
button|id=btn1|x=10|y=20|w=80|h=32|text=确定|color=FF0000|asset=img1
label|id=lbl1|x=10|y=70|text=你好 NDNUTO
input|id=inp1|x=10|y=110|w=160|h=32
image|id=img1|x=200|y=20|asset=bg1
```

- 首行 `win`：窗口尺寸/标题（缺省 400×300）
- `asset=`：引用资源表里的图片名（贴图）

### 2.3 图片资源：JPG → RGBA → RLE

编辑器端用 Canvas 解码 JPG → `getImageData` 得 RGBA → 游程 RLE：

```
重复 { u32 count | u32 RGBA }   （A=0 视为透明，绘制时跳过）
```

GRND 端解 RLE 就是 while 循环展开，零依赖。系统内**不做 JPG 解码**（解码在编辑器端完成）。

### 2.4 首尾对调加密（混金烤同款思路）

```
加密: swap(文件前 512B, 文件后 512B)      → 文件呈"损坏"态（magic 沉到尾部）
解密: 再 swap 一次（对调自反）            → 还原明文容器
```

- 对调长度 N=512（文件 <1024B 时对调前后半段）
- 特征：损坏的压缩包以特定方式换回来就正常 —— 与 `.qbc` 混淆同源的"看似损坏"哲学
- 识别：解密后检查 magic "JUI1" 在偏移 0

## 3. GRND 端控件映射

| UI 类型 | WM 控件 | syscall | 说明 |
|---------|---------|---------|------|
| `button` | WM_CTRL_BUTTON（已有） | SYS_win_button | color v1 忽略 |
| `label`  | WM_CTRL_LABEL（已有）  | SYS_win_label  | |
| `input`  | **WM_CTRL_INPUT（新）** | SYS_win_input | 白底黑框+光标；**焦点输入框自动吃键盘**（qithon 应用零代码可打字） |
| `image`  | **WM_CTRL_IMAGE（新）** | SYS_win_image | 内核图片池 16×64KB，≤128×128 |

### 3.1 输入框的键盘路由（内核自动，应用无感）

`wm_sys_poll` 每帧先弹键盘事件：**有焦点 input 控件且属主匹配 → 字符追加/退格删除**（其他键 `ps2_push_back` 塞回队列）；无焦点 input → 全部塞回，qithon `取按键()` 照旧拿到。`ps2.c` 新增 `ps2_push_back()`。点击 input 控件获得焦点。

### 3.2 qithon 加载 API

```
加载界面("/apps/我的应用.jui")   → 创建窗口+全部控件
                                  → 每个 id=xxx 注入 qithon 变量 xxx（值为控件号）
                                  → 返回窗口号
绑定控件点击(btn1, "点确定")      → 新 native：按控件号绑定点击函数
取输入框内容(inp1)               → 新 native：读焦点框文本
设置 btn1 显示 "新文本"            → 现有语法直接可用（变量已注入）
```

## 4. 编辑器设计（tools/ui-editor.html）

单文件 HTML，无依赖，浏览器直接开：

- **控件面板**：按钮/标签/输入框/图片，点击添加到画布中心
- **画布**：窗口模拟（缩放显示），控件可拖动、8 点缩放
- **属性面板**：id / x / y / w / h / 文本 / 颜色 / 贴图（JPG 导入按钮）
- **导出**：收集 → 生成 UI 文本段 + 资源 RLE → 组装容器 → 首尾对调 → 下载 `.jui`
- **载入**：选 `.jui` → 对调还原 → 解析 → 重建画布（可再编辑）

## 5. 工作量与实施顺序

| 步 | 内容 | 难度 |
|----|------|------|
| 1 | 本文档 | 已完成 |
| 2 | 编辑器 HTML（~700 行） | 中（不难直接写） |
| 3 | 内核 WM input/image 控件 + SYS_win_input/image + ps2_push_back | 中 |
| 4 | qithon `加载界面`/`绑定控件点击`/`取输入框内容` natives + 容器解析 | 中 |
| 5 | 示例 `.jui` + 示例 `.jky` 全链路 VM 验证 | 低 |
| 6 | FM 右键"新建文本文件"（写磁盘+列表合并显示磁盘文件） | 低 |
| 7 | 新建文件夹 = FAT16 子目录支持 → **留后续阶段**（目录项 0x10 + . .. 链接，中等工程量） |
| 8 | 新建快捷方式 = 可写 VFS（桌面扫磁盘） → **留后续**（依赖全盘 VFS） |

## 6. 已确认的其它决策

- **系统名**：内核 banner 与应用标题从 GRND 改为 **NDNUTO**（GRND 仅为启动器名，bootloader 保留）
- **启动界面开关**：bootloader 加 `BOOT_SPLASH` 编译期开关，默认 0 直接启动（省时间）；正式发布时改环境变量为 1 打开
- **`.qbc` 混淆（混金烤）**：已完成并在线上（桌面.qbc 等全部为不可读字节码发布），`.jui` 采用同款"对调后看似损坏"思路

> AI生成
