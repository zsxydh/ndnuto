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

# 字体与编码方案 — TTF 矢量字体 + UTF-8 全链路（阶段 7）

> 本文是阶段 7 的实施依据。目标一句话：**抛弃 GOP 时代的 HZK16 点阵 + GB2312，内核自研 TTF 矢量字体引擎（任意字号、抗锯齿、Unicode 全覆盖），全系统文本统一 UTF-8，文字更全更好看。**

---

## 1. 现状与问题

| 项 | 现状（阶段 6 止） | 问题 |
|----|----|----|
| 字形来源 | `kernel/fb/hzk16.h` 点阵字库（8363 字形） | 只有 GB2312 常用字，无生僻字/拉丁扩展/符号 |
| 字号 | 固定 16×16 | 不可缩放，锯齿明显，观感差 |
| 编码 | 内核渲染吃 GB2312；qithon 脚本是 UTF-8，经 `apps/qithon_utf2gb.h` 7445 项双向表转换 | 双编码转换链路冗长；超出表外的字直接丢失 |
| 内核中文字面量 | GB2312 字节数组手写（`MSG_*[] = {0x47,...}`） | 不可读、易错 |

## 2. 决策总览

| 决策 | 选择 | 理由 |
|----|----|----|
| 字体文件 | **微软雅黑 `msyh.ttc`（18.7MB）**；本机缺失时回退 `simhei.ttf`（9.3MB 单 TTF） | 雅黑观感最好、覆盖广；构建脚本两级回退，内核两种魔数都认 |
| 字体存放 | 构建时拷入 initramfs **`/boot/font.ttf`**（不进 git，`.gitignore`） | 与内核镜像同一分发渠道；ramfs 窗口天然可达 |
| 解析范围 | head / maxp / cmap(4，有 12 用 12) / loca / glyf / hmtx(+hhea) | 最小可用集；跳过 hinting / kerning / GSUB / GPOS |
| 光栅化 | 二次贝塞尔展平 + 扫描线填充，**4 次垂直子采样抗锯齿** | 无 hinting 下观感已足够；实现量可控 |
| 字形缓存 | 内核 BSS direct-mapped 表，key=(字形号, 字号)，约 1.7MB | 多进程共享；首帧慢、后续零成本 |
| 访问路径 | **不切 CR3**：initramfs 全量已在用户页表 RAMFS 窗口（supervisor），`SYS_win_poll` 在用户 CR3 下经 `ramfs_window_ptr()` 读字体；缓存写内核 BSS（高半区共享） | M6 已把 fb 也映射进用户页表，同模式；避免 CR3 切换的现场复杂度 |
| 编码 | **UTF-8 全链路**，删 qithon 端 GB2312 转换 | 与 .jky 脚本/源码字面量同编码，链路最短 |
| 字号支持 | `SYS_win_label` 高位 pack 字号；UI 默认 20px | qithon `字体大小为 N` 生效 |

## 3. 容量与限制核查（2026-10-01 实查）

- `bootloader/loader.c` `read_file_via_fs` **单文件上限 16MB → 改 32MB**（临时缓冲 phys 0x2000000 容量 32MB 已就位，一行改动；kernel.elf 与 initramfs.tar 共用该函数）
- efi.img FAT 卷 **16MB → 32MB**（`build_all.py` dd count 32768 → 65536；initramfs ~20MB + kernel.elf 放不下 16MB）
- initramfs ~20MB → 每用户进程 ramfs 窗口映射 ~5120 页（vmm 页表帧来自 PMM，多 ~11 页/进程，VM 1024MB 内存无压力）
- 地址布局无冲突：窗口 `0x60000000+20MB ≈ 0x61400000`，用户代码区 `0x400000~0x480000`、用户栈顶 `0x70000000`
- `paging.c` 身份映射 0~4GB：字体物理位置（initramfs 内）天然覆盖，内核 CR3 下亦可直访

## 4. TTF 解析器（`kernel/fb/font.c`）

### 4.1 文件级结构
- 魔数 `'ttcf'`（TTC 集合）：`u32 版本, u32 字体数, u32 偏移[]` → 取 **face 0** 偏移，再按单字体解析
- 魔数 `00 01 00 00` / `'true'`：单字体直接解析（simhei.ttf 回退路径）
- sfnt 头：`u32 sfntVersion, u16 numTables, ...`；表目录项 `{tag[4], checksum, offset, length}`
- 只认上面列的 6 类表，缺 head/loca/glyf/cmap/maxp 之一即 `font_init` 失败

### 4.2 关键字段
- **head**：unitsPerEm、indexToLocFormat（0=short÷2，1=long）
- **maxp**：numGlyphs
- **cmap**：遍历编码表找 `(3,10)`（ UCS-4，格式 12）优先，其次 `(3,1)`（BMP，格式 4）；格式 4 二分段查（`segCount`，省略段终止符处理）；格式 12 按 `nGroups` 线性/二分（段数少，线性即可）。codepoint→gid，查不到 → gid 0（.notdef 缺字框）
- **glyf + loca**：简单字形 = xMin/yMin/xMax/yMax + numberOfContours(≥0) + endPtsOfContours[] + flags[] + xCoords/yCoords（On/Off、Δ2 标志）
- **composite 字形**（numberOfContours<0）：component 记录循环解析；支持 ARG_1_2_WORDS、ARGS_ARE_XY_VALUES、SCALE（2.14 定点）、XY_SCALE、TWO_BY_TWO 变换；**递归展开到同一条轮廓流**，深度上限 8 防环
- **hmtx + hhea**：advance 宽度（numberOfHMetrics 之外全部用最后一项）
- 字节序全部大端；内核无 libc，自写 `be16/be32` 读取

### 4.3 坐标系
TTF y 轴向上。光栅化前统一翻转为屏幕坐标（`y' = ascender - y`）。ascender/descender 取 hhea（雅黑 ascender≈0.106em 之上按 head.unitsPerEm 换算），行高用 `ascender - descender + lineGap` 的简化版：**行高 = ceil(px × 1.25)**。

## 5. 光栅化与抗锯齿

1. 轮廓点序列 → 相邻 on-curve 之间的 off-curve 隐式中点拆分 → **二次贝塞尔曲线**（P0,Q,P2）
2. 曲线按 16 段/曲线展平为线段（px≤32 时 16 段足够平滑）
3. **非零绕数**扫描线填充：收集边与扫描线交点，按 x 排序，绕数非零区间填充
4. **抗锯齿**：每像素行取 4 条子扫描线（y-1/8, y-3/8, y+3/8 …即子采样偏移 0.125/0.375/0.625/0.875），每条子扫描线内的覆盖按交点精确 x 分数计算 alpha 贡献，合计 /4
5. 输出 8bit alpha 位图（0~255），advance 用 hmtx 缩放值
6. **字形缓存**：1024 槽 direct-mapped（`(gid*31 + px) & 1023`），槽结构 `{u32 key_gid, u8 px, u8 w,h, i8 bearing_x; i16 advance; u8 alpha[40*40]}` ≈ 1604B/槽 → ~1.65MB BSS。**40×40 上限**：超出（px>40 或字形超界）直接降级为"无缓存逐次光栅化 + 截断"，不报错
7. alpha 合成：给 bg 色时按 `out = fg*a + bg*(255-a)` 混合；`bg=FB_TRANSPARENT` 时**逐像素读回帧缓冲**再混合（fb.c 需补 `fb_get_pixel` 读访问器——save_rect 已证明可读，无新风险）

## 6. 渲染接口（`kernel/fb/font.h` + fb 扩展）

```c
int  font_init(void);            /* kmain 在 ramfs_mount 后调用；失败置 g_font_ok=0 */
int  font_ready(void);           /* 0=未就绪（回落 hzk16） */
int  font_draw_text_sz(int x, int y, const char *utf8, u32 fg, u32 bg, int px);
                                   /* 返回绘制结束 x；内部逐字符查 cmap+缓存+光栅化 */
int  font_text_width_sz(const char *utf8, int px);
int  font_line_height(int px);   /* ceil(px*1.25) */
```

- `fb_draw_text`（旧接口）语义改为 **UTF-8、px=16**，实现委托 font 引擎；`font_ready()==0` 时回落原 hzk16/GB2312 路径（保留 hzk16.h 不删，串口打 `[font] WARN: fallback to hzk16`）
- 新增 `fb_draw_text_sz / fb_text_width_sz / fb_get_pixel`
- `fb_glyph_at`（逐字符取模）**废弃**：唯一消费者是 M1 编辑器选区渲染，随 UTF-8 迁移改为 `fb_draw_text_sz` 的区段绘制变体（起止字节偏移参数）——编辑器若暂不用可留 TODO

## 7. syscall 与 qithon 侧改动

- **`SYS_win_label`**：`a2 = x | (y<<12) | (size<<24)`（size=px，0 → 默认 20）。内核解包后把控件字号存进 wm 控件结构
- **qithon `字体大小为 N`**：v1.1 里解析后丢弃 → 存入 `NWADDLBL` 节点 op 字段，`显示` 时带进 SYS_win_label
- **删 GB2312 转换**：`apps/qithon.c` 删 `#include "qithon_utf2gb.h"` 与全部 `q_to_gb` 调用（10 处），GUI 桥直传 UTF-8；删除 `apps/qithon_utf2gb.h` 与 `.temp/gen_utf2gb.py`；`build_all.py` 文件表同步移除
- 宿主机自测（`-DQITHON_HOST_TEST`）：GUI 桩照旧只打印，不依赖字体
- WM 文本池 `g_wintext[8][16][128]` / `g_wintitle[8][160]` **不动**（存原始字节，两端约定 UTF-8；160B 标题 ≈53 个汉字，够用）

## 8. UI 指标整体调大（配合 20px）

| 项 | 旧 | 新 |
|----|----|----|
| UI 默认字号 | 16px 点阵 | **20px 矢量** |
| WM 标题栏高 | 24 | **32** |
| 按钮控件高（内核定死） | 24 | **32** |
| qithon 自动布局：标签行进 | 26 | **34** |
| qithon 自动布局：按钮行进 | 32 | **42** |
| FM 窗口 | 700×520，可见 10 项 | **700×560，可见 8 项**（`文件管理器.jky` 同步改） |

（wm.c 现行常量以实码为准，实现时逐个核对后按上表改。）

## 9. 内核中文字面量迁移

`kernel/main.c` gui_main 的 `MSG_*` GB2312 字节数组 → **UTF-8 字面量**（`"中文"` 直接写）。GCC `-finput-charset` 默认按源文件编码处理，源文件本身已是 UTF-8 存储，freestanding 下字面量字节即 UTF-8 字节流，无转换发生（阶段 5 顾虑的"编码歧义"实际不存在——当时是怕编辑器存成 GBK；统一约定：**仓库源文件一律 UTF-8**，构建机编译验证字形正确即闭环）。bootloader 菜单文字（HZK16）本阶段不动。

## 10. 验收标准

- [ ] FM 全界面雅黑 20px 抗锯齿渲染，中英数字混排、长名裁剪正常
- [ ] demo.jky 串口输出与阶段 5 逐行一致（回归）
- [ ] **故意不拷字体**构建一次：回落 HZK16 仍可读、串口有 WARN（字体缺不致命）
- [ ] FM host 自测 + 实机串口 PASS + **用户鼠标实机操作验收**（补阶段 6 欠账）
- [ ] initramfs 含 `/boot/font.ttf`；efi.img 32MB；ISO 同步桌面

## 11. 风险与回退

- 雅黑 cmap 有格式 4+12，生僻字/emoji 依赖格式 12；若某字查不到 → .notdef 方框（可接受，比 GB2312 直接丢字好）
- 18.7MB 字体使 initramfs ~20MB：启动多拷一次（loader 32MB 缓冲内），boot 时间 +秒级，可接受
- 光栅化性能：首帧 ~100 个唯一 (字,号) 各一次光栅化，-O1 内核约数百 ms 一次性开销；缓存后重绘零成本。若实测过慢再上 2MB 页窗口优化，不在本期
- 回退路径保底：`font_ready()==0` 全系统自动回落 hzk16（阶段 6 行为），不会因字体问题不可用

---

*实施时先 font.c 解析+光栅化（串口单字自测），再接 fb/wm/qithon 迁移，最后构建适配与实机验收。*

> AI生成