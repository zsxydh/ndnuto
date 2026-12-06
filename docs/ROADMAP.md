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

# GRND 系统总路线图（全中文 · qithon 应用语言）

> 本文档是系统的**总体实施路线**，覆盖：完成 UEFI→内核接管（第一步）、鼠标键盘底层、qithon 文件管理器，以及"系统全中文"的约定。
> **重要转向**：原 `ARCHITECTURE.md` 中"Java + Avian JVM"作为应用语言的方案**已废弃**，改为 **qithon 字节码虚拟机**（见 `QITHON-LANG.md`）。Java 路线不再使用。

---

## 1. 系统定位

- **启动方式**：UEFI 启动 → GRND Bootloader（UEFI 应用）→ 加载内核 + initramfs → `ExitBootServices` → 跳转内核 → 内核接管。
- **应用语言**：所有上层应用（文件管理器、编辑器、小游戏）**统一用 qithon 写**，编译/打包为 `.jky` / `.ndn` 可执行，由内核托管的 qithon 运行时（C 字节码 VM）执行。
- **全中文**：UI 文本、菜单、报错、命令均为中文；系统级缩写（GRND、GOP、VFS、UEFI）保留英文。
- **图形化 UI**：基于 GOP 帧缓冲 + 自研窗口管理器；文字显示阶段 7 起改用 **TTF 矢量字体 + UTF-8**（此前为 HZK16 点阵 + GB2312）。

---

## 2. 当前进度（基于现有代码盘点）

| 模块 | 现状 | 说明 |
|------|------|------|
| Bootloader 图形 | ✅ 已完成 | `boot_main.c` 已有 GOP 绘制、启动动画、鼠标双层渲染、中文 shell |
| Bootloader 加载内核 | ✅ 基本完成 | `loader.c` 解析 ELF64 加载段；`handoff.c` 建临时页表 + `ExitBootServices` + 跳转 `kmain` |
| 内核接管核心 | ✅ 已完成 | `main.c` 进入 GDT/IDT/堆；**2026-09-27 新增**：内核自建 4 级页表(long mode 自立)、帧缓冲驱动、PS/2 键鼠轮询驱动、黑屏/鼠标/输入框演示 |
| initramfs 加载/挂载 | ✅ 已完成 | 阶段 1 已打通：`loader.c` 读 `/boot/initramfs.tar`，内核 Ramfs 挂载读文件 |
| 内核帧缓冲驱动 | ✅ 已完成 | `kernel/fb/fb.c` 直写 GOP 帧缓冲 + HZK16 中文/ASCII 混排渲染 + 矩形背景保存/恢复（三层渲染架构） |
| 内核输入驱动 | ✅ 已完成(轮询) | `kernel/drivers/ps2.c` 轮询式 PS/2 键盘+鼠标；中断驱动(IRQ1/IRQ12)+事件队列 待 阶段 3 |
| 用户进程 / init | ❌ 未完成 | 内核尚无进程管理、无 init（PID 1）— 阶段 2 |
| 窗口管理器 | ❌ 未完成 | 仅有"输入框"雏形，无标题栏/控件/事件分发的完整 WM — 阶段 4 |
| qithon 虚拟机 | ❌ 未开始 | 现有 qithon 是 Python 翻译器，需按 `QITHON-LANG.md` 手写 C VM |

---

## 3. 阶段性里程碑

### 阶段 0 — 文档与规范（当前）
- [x] `QITHON-LANG.md`：qithon 语言规范 + C VM 设计 + `.jky/.ndn` 格式
- [x] `ROADMAP.md`：本路线图
- [x] 补充内核 syscall 号表、窗口管理器接口文档（已覆盖：`kernel/proc/proc.h` 注释即号表；GUI 原语见 `QITHON-LANG.md` 第 6/13 节）

### 阶段 1 — 完成 UEFI → 内核接管（第一步，最核心）
**目标**：让内核真正"接管"系统，而不是停在 `hlt`。
**状态**：✅ **实机验收通过（2026-09-29）**：串口日志确认 `M1 bootstrap OK` + Ramfs 挂载 3 文件 + 读出 hello.txt 内容 + GUI loop 就绪；用户进程/exec 进入阶段 2。

- [x] `loader.c` 增加读取 `/boot/initramfs.tar` 到连续物理内存（落位在内核镜像之后）
- [x] `handoff.c` 填充 `initramfs_phys` / `initramfs_size`（在 `ExitBootServices` 之前加载）
- [x] 内核进入后：解析 initramfs（ustar tar），挂载为内存文件表（Ramfs），并读文件验证（临时内联在 `kernel/main.c`，待阶段 2 拆到 `kernel/fs/`）
- [ ] 内核建立最小进程/线程框架，启动第一个用户进程 `init`（PID 1）— **边界进入阶段 2**
- [ ] 验收：内核启动后 `exec` 一个测试用户程序（如最简 ELF / 后续 qithon 运行时）— **阶段 2**

> **2026-09-29 实机验收补记（本次打通阶段一修复的 6 个根因 bug）**：
> 1. `boot_main.c` 的 `kmain` 曾被换成桩函数（只打印一行就 hlt）— 从 `boot_main.c.bak` 恢复完整版；
> 2. `kernel.ld` 所有段缺 LMA，ELF `p_paddr` 是高半区虚拟地址，loader 拷贝到错误物理地址 — 用 `AT(ADDR(.) - KERNEL_VIRT_BASE)` 修正为物理 0x100000；
> 3. `loader.c` EFI File.Open mode 误用 `0x8000000000000001`(CREATE|READ)，EDK2 FAT 驱动对 CREATE-without-WRITE 返回 INVALID_PARAMETER — 改为纯 READ `0x1`；
> 4. `handoff.c` 调 `handoff_asm_enter` 参数错位（少传栈顶，把入口当栈/handoff 当入口）— 补齐 4 参数 `(PML4, TEMP_STACK, entry, handoff)`；
> 5. BootServices 表偏移错误：GetMemoryMap 误用 0x58(实为 SetTimer) → 改 0x38；ExitBootServices 误用 0x158 → 实测定位在 **0xE8**（VMware 表在 HandleProtocol 前多一槽，其后函数整体 +8，表尾 HeaderSize=0x178 可证）；
> 6. 高半区页表 PDPT 索引手算错误：`0xFFFFFFFF80000000` 的 PDPT 索引是 **510**（bits 38:30 = 0x1FE）不是 511 — `handoff.c` 与 `kernel/paging.c` 两处同源 bug，全部修正；
> 7. auto-boot 时序：原 3 秒自动启动在 GOP 检测之前，handoff 帧缓冲信息全 0 — 倒计时只记标志，GOP 初始化完成后再启动内核。
>
> **遗留事项（阶段 2 前修）**：VMware 固件的真 `ExitBootServices` 在退出回调遍历时 #UD（RIP=0x40），已用"无效 MapKey 探测"确认 0xE8 身份后**暂时跳过真退出**直接跳内核（入口 `cli` 关中断，M1 实机验收不受影响）；后续需查固件回调兼容性（怀疑 ConnectController 连接的某驱动回调损坏），补上规范的 EBS 流程。
> **实机验证工具**：`scripts/test_vm.py`（自动停旧 VM→启动→等待→自动关机→抓串口日志→按关键字判定 PASS/EXCEPTION）；VM 串口已改 `file` 模式直写 `E:\vm\grnd\serial.log`（管道模式无缓冲，错过即丢）。
> **构建注意**：新增 `initramfs/` 示例目录与 `scripts/build_initramfs.py`；ISO 构建（`build_all.py` 中生成 `grnd2.iso` 的步骤）必须把 `initramfs.tar` 放进 `/boot/initramfs.tar`（与 `kernel.elf` 同目录）。内核 tar 解析代码目前内联在 `kernel/main.c`，后续阶段 2 迁到 `kernel/fs/tar.c` + `kernel/fs/ramfs.c`。

### 里程碑 — 内核自立 + 基础图形/输入演示（已完成并实机验收, 2026-09-29）
**目标**：让内核建立**自己的** long-mode 环境（脱离 bootloader 临时页表，真正"保护模式/long mode 自立"），并打通内核侧帧缓冲渲染 + PS/2 键鼠驱动，做出"黑屏 + 鼠标 + 键盘输入框"的初步连接测试。
**状态**：✅ **实机验收通过（2026-09-29）**：串口确认 `[paging] CR3 switched to kernel-owned PML4` + `OK: GOP fb=F0000000 1024x768` + `entering GUI loop`。

- [x] `kernel/arch/x86_64/paging.c/.h`：`paging_init()` 用内核 BSS 页对齐数组池自建 4 级页表（身份映射 0-4GB + 高半内核区 1GB + 帧缓冲全范围）并切 CR3，内核不再依赖 bootloader 临时页表
- [x] `kernel/fb/hzk16.h`：从 bootloader 移植完整 HZK16 GB2312 字库（8363 字形，`static const` + `static inline` 查找函数，去除 bootloader.h 依赖）——**取代 font_data 方案**（2026-09-30）
- [x] `kernel/fb/fb.c/.h`：帧缓冲驱动（清屏/像素/矩形/字模/GB2312+ASCII 混排文本/鼠标箭头/矩形背景保存/恢复，RGB/BGR 像素格式自适应）
- [x] `kernel/drivers/ps2.c/.h`：PS/2 键鼠**轮询**驱动（屏蔽 PIC、初始化 8042 + 鼠标、ScanCode Set1 解码含 shift 大小写/退格、标准 3 字节鼠标包）
- [x] `kernel/main.c`：UI 主循环（黑屏 + 中文标题/提示 + 输入框 + 已输入文字 + 文本光标 + 鼠标箭头；**三层渲染架构**，见 2026-09-30 补记）
- [x] `scripts/build_all.py`：纳入上述新文件并远程构建（STEP 0 含远程 .o 彻底清理）
- [x] 实机验收：串口确认 `[paging] CR3 switched` / `[fb] GOP fb` / `[ps2] init done` / `entering GUI loop (3-layer render)`
- **设计取舍**：键鼠用**轮询**而非 IRQ，是为避免在无实机环境下 IRQ 桩/IDT-32~47 出错导致 triple fault；中断驱动 + 内核输入事件队列留到正式 阶段 3。

> **2026-09-30 补记 — 字体错位修复 + 中文显示 + 三层渲染**：
> 1. **字体错位根因**：实机截图显示小写字母整体 +1（"input test" → "joqvu uftu"）。字节级 diff 发现**远程构建目录残留旧版编译产物**：本地 `font_data.c` 位图 187 条（[74]='i' 正确），但旧 kernel.elf 内只有 186 条、从 [62] 起错位 1 条（[62] 恰为大写/小写分界，故大写正常、小写全错）。**修复**：`build_all.py` STEP 0 增加 `find bootloader kernel -name '*.o' -delete` + 删除旧 ELF/EFI，彻底杜绝旧产物混入。
> 2. **中文显示**：放弃 font_data（91 字形小字体）方案，移植 bootloader 的完整 HZK16 字库到 `kernel/fb/hzk16.h`（8363 字形直区位索引，与 bootloader 显示同源同正确）；`fb.c` 新增 `fb_draw_text()` GB2312/ASCII 混排（每字符 16px 步进）、`fb_draw_glyph()`、`fb_text_width()`。源码中文用 **GB2312 字节数组**（如 `MSG_TITLE[] = {0x47,0x52,...}`），不用 UTF-8 字面量（freestanding 下避免编码歧义）。
> 3. **三层渲染架构**（解决鼠标移动时标题/输入框闪烁重绘）：**L1 静态层**（标题+提示+输入框背景/边框）启动只画一次；**L2 文字层**（输入内容+caret）仅 `g_kb_len` 变化时重绘输入框内部小区域；**L3 鼠标层**移动时只做"恢复旧背景→保存新背景→画箭头"（`fb_save_rect`/`fb_restore_rect` 保存原始帧缓冲值，越界同步裁剪）。文字层重绘前先恢复鼠标背景再重画，保证互不干扰。
> 4. **ELF 字库完整性验证**：`.temp/verify_hzk16.py` 从源码解析 267616 字节字库，在 kernel.elf 中整段精确匹配（@file offset 0x6000）+ 6 个中文字形/ASCII 抽查，从数据层面排除再次错位的可能。
> 5. 旧 `kernel/fb/font_data.c/.h` 保留在仓库但已退出编译列表（bootloader 自有同名文件不受影响）。
> 6. **验收状态**：串口 PASS（`M1 bootstrap OK` + `entering GUI loop (3-layer render)`）；画面效果（中文标题正常、鼠标移动不闪烁）待用户实机目视确认。
>
> **2026-09-30 补记二 — 实机反馈修复（键盘乱序 + 鼠标掉帧 + 输入溢出）**：
> 1. **键盘乱序根因（严重）**：`ps2.c` 键盘解码按 Set2 方式等 `0xF0` 断码前缀，但 VMware 8042 翻译输出的是 **Set1**（断码 = make|0x80）。后果：每个键的**松开码从不被识别**，直接拿去查只有 0x3C 项的键表 → **越界读内存**，垃圾字符随机插入输入缓冲（实测打 qwerty 显示成 "q n w o e..." 隔几个插一个错字符）。**修复**：Set1 断码 bit7 剥离（`d & 0x80` → break，`d &= 0x7F` 查表）；0xF0 前缀保留兼容 Set2。
> 2. **大小写/符号错乱根因**：Shift 松开码 0xAA（=0x2A|0x80）同样不被识别 → `kbd_shift` 一旦置位**永远卡在按下**，后续字母全大写、数字变符号。随 Set1 断码修复自然解决。
> 3. **鼠标掉帧根因**：3 字节包无**包首同步检查**，流一旦错位就永久错着解（坐标断续跳动）。**修复**：包首必须 bit3=1（byte0 恒定位）否则丢弃重同步；溢出标志（byte0 bit6/7）置位的包整包丢弃。
> 4. **查表越界防御**：`keycode_to_char()` 增加 `sc >= 0x3C` 拒绝，未知码不再触碰表外内存（此类 bug 以后不会再造成乱码）。
> 5. **输入溢出**：显示层按输入框宽度裁剪（shell 风格：超长只显示末尾 `max_view=(box_w-20)/16` 个字符，左滚）；光标恒贴可见文字末尾，不会画出框外。
> 6. **kernel 编译 -O0 → -O1**：渲染/轮询提速（内核 3.27MB→3.0MB），降低鼠标数据积压概率。bootloader 维持 -O0（UEFI 下保守）。
> 7. **PS/2 驱动经验**：轮询模式靠 0x64 状态口 bit5(AUX) 区分键鼠字节流——VMware 实测可靠；但断码格式取决于 8042 翻译设置（Set1），调试键鼠乱码先确认 Set1/Set2。
>
> **2026-09-30 补记三 — 输入框编辑器（选中/快捷键/文本光标）**：
> 1. **PS/2 驱动升级为事件模型**：不再直接写文本缓冲，产出 `ps2_event_t`（CHAR/KEY 两类，带 Ctrl/Shift 状态）入 64 槽环形队列（单生产者单消费者，无 IRQ 安全）；UI 层消费事件实现编辑逻辑——这是阶段 3 "内核输入事件队列" 的先行一步。
> 2. **快捷键/编辑操作**（`kernel/main.c` 编辑器模型：`ed_buf/ed_cursor/ed_anchor`）：**Ctrl+A 全选/再按取消**；←/→/Home/End 移动插入光标，**加 Shift 扩选**（锚点机制 anchor..cursor）；Backspace 删选区或光标前字符，Delete 删选区或光标处；输入字符时若有选区先删再插（标准替换）。
> 3. **鼠标编辑**：左键单击定位插入光标到点击字符；**按住拖动选字**（拖动中 cursor 跟随形成选区）；松开定格（未拖动的单击自动清选区）。
> 4. **beam.cur 文本光标**：工作目录 `beam.cur`（4 尺寸 32bpp .cur）由 `.temp/gen_beam.py` 构建期提取 32x32 帧 → `kernel/fb/beam_data.h`（`BEAM_W/H/HX/HY` + `0xAARRGGBB` 自顶向下数组，热点 15,15）——内核不解析 .cur，与 hzk16 同模式。鼠标悬停输入框 → I-beam 光标（`fb_draw_bitmap`，A=0 透明），框外 → 箭头；光标保存/恢复区按当前形状热点计算（箭头 0,0 / beam 15,15），切换时正确互不污染。
> 5. **选区渲染**：`render_text_layer()` 逐字符绘制（`fb_glyph_at` 取字模），选中字符反色高亮（蓝底白字），视口滚动保证光标恒可见（超长左滚）。
> 6. 重构注意：编辑器函数用文件级 static，**不用 GCC 嵌套函数**（trampoline 需可执行栈，内核避免）。
> 7. 验收状态：串口 PASS（`entering GUI loop (3-layer render + editor)`）；交互效果（全选/拖选/beam 光标）待用户实机操作确认。

### 阶段 2 — 内核基础补全
**状态**：✅ **核心全部完成并实机验收（2026-09-30）**：pmm/vmm/进程+协作调度/系统调用全链路跑通，两用户进程交替输出+地址空间隔离实证+退出回 GUI。

- [x] 物理内存分配器（pmm，按内存类型过滤）：`kernel/mm/pmm.c` 位图分配器（1bit/4KB 帧，上限 4GB；只纳 EfiConventionalMemory，标记内核/initramfs/mem_map/帧缓冲占用；释放回退 hint 立即复用）——串口验收：分配/释放/复用精确平衡
- [x] 4 级页表/虚拟内存（vmm）：`kernel/mm/vmm.c`（用户 PML4 从 pmm 分配+高半区共享内核映射+用户页 P|RW|US 按需 walk）
- [x] 进程/线程 + 调度器（轮转）+ 上下文切换：`kernel/proc/proc.c` + `syscall_entry.S`（**协作式**：yield/exit 时切换，无 IRQ 依赖；现场保存在每进程内核栈，15 寄存器 Linux ABI 兼容）
- [x] 系统调用表与入口（syscall MSR）：EFER.SCE/STAR/LSTAR/SFMASK；SYS_write(串口)/SYS_yield/SYS_getpid/SYS_exit
- [x] 验收：两用户进程（`apps/prog_a.c/prog_b.c`，flat binary @0x400000 打进 initramfs）交替输出；**地址空间隔离实证**：同一虚拟地址 0x400FF8 两进程读到不同页尾魔数（内核按进程写入）；全部退出后经 idle hook 回 GUI
- 注：write 的文件 I/O 骨架（ramfs 读文件给用户进程）留阶段 5 前补；PIT 抢占式调度留阶段 3+（现协作式）

> **2026-09-30 M2 验收补记（调试掉的 7 个内核 bug，均为真实内核开发经典坑）**：
> 1. **nasm 不认 `sysretq`**（裸 `sysret`=32位返回→compat 模式→#GP）：写 **`o64 sysret`**（编码 48 0F 07=SYSRETQ）；SYSRET 指令码是 0F 07（不是 0F 35，那是 SYSEXIT）
> 2. **kmain 跑在 bootloader 低物理栈 0x80000**：用户页表无低区身份映射→切 CR3 后任何 push 即 triple fault **无声重启**（无异常打印）。修复：kmain 入口换高半区主栈（`g_kernel_main_stack`）+ 首跳 `proc_launch` 无访存设计（cr3+pop 现场+sysret 一气呢成）
> 3. **首次调度到未运行进程**从空栈 pop 全 0 现场（RIP=0）：proc_create 在内核栈**预置首跳现场**，首次/yield/恢复统一走同一条恢复路径
> 4. `switch_to` 误用栈顶 ksp_entry 而非现场位置 ksp_saved：修正
> 5. proc_create 的 ksp_entry 赋值在编辑中丢失（CR2=-8 写 NULL-8）：补回+后续自检现场位置
> 6. 汇编现场位置只存全局不写回进程结构体：dispatch 入口 `g_cur->ksp_saved = g_cur_ksp_saved`
> 7. **Linux syscall ABI 兼容**（严重）：内核只保存了 callee-saved，用户程序（gcc 编译）把地址缓存在 caller-saved r10 → dispatch C 代码破坏后用户拿垃圾指针。修复：现场扩到 15 寄存器（全 caller-saved rdi/rsi/rdx/r8/r9/r10 + callee-saved）——**内核 syscall 必须承诺只破坏 rax/rcx/r11**
> 8. IDT 异常门 DPL=0 → 用户态异常直接 triple fault 无声重启：改 0xEE (DPL=3)，至少能打印现场
> 9. 诊断手段：反汇编 ELF 找崩溃指令（`objdump -d --start-address`）+ CR2/RBX 寄存器现场 + dispatch 加参数校验打印，一次定位 buf=0 来源

### 阶段 3 — 输入子系统（鼠标 + 键盘底层）
**状态**：✅ **核心完成并实机验收（2026-09-30）**：PS/2 键鼠 IRQ 化（IRQ1/IRQ12），事件队列经中断填充，GUI 编辑器照常消费。

- [x] PS/2 鼠标驱动 IRQ12：`isr_stub.S` 新增 IRQ0-15 stub（向量 32-47）+ `isr.c` IRQ 分发（EOI：从片 IRQ 两片都发）+ `ps2_irq_mouse()` 中断上下文包组装
- [x] PS/2 键盘驱动（扫描码→字符，IRQ1）：Set1 断码/扩展码/Ctrl/Shift 全套 → `ps2_event_t` 事件队列
- [ ] USB 鼠标/键盘（XHCI，后置；先用 PS/2 保证可玩）
- [x] 内核输入事件队列：鼠标坐标/按键/点击 → 供 GUI 编辑器与后续窗口管理器/qithon 问/显示 消费
- [x] 验收：串口确认 `first mouse packet via IRQ12 processed`（IRQ 闭环）；键盘路径同构（用户实测打字时串口会打 first keyboard event via IRQ1）
- **关键坑**：PIC 必须重映射（ICW1-4: 主片基 0x20/从片 0x28）——BIOS 默认向量基 0x08/0x70 会与异常冲突；解屏蔽顺序：重映射→全屏蔽→键鼠初始化→解 IRQ1/IRQ2(级联)/IRQ12→sti，确保 IDT 32-47 先装好（否则 triple fault）
- **poll 让位**：IRQ 模式下 `ps2_poll()` 退化 no-op（保留接口，万一 IRQ 被屏蔽可启用轮询兼容路径）
- **遗留**：PIT IRQ0 抢占式调度未做（现协作式 + sti 后 IRQ 键鼠已可打断）；中断上下文不 printk（只计数/一次性标志）

### 阶段 4 — 图形与窗口系统
**状态**：✅ **实机验收通过（2026-09-30）**：窗口管理器雏形跑通，带标题栏可拖动窗口 + 标签/按钮控件 + 鼠标事件分发；串口确认按钮点击回调触发（点我×5 + 退出）。

- [x] GOP 帧缓冲封装（`kernel/fb/fb.c` 全套绘制原语：矩形/文字/字模/位图/保存恢复）
- [x] 中文显示（复用 `hzk16` 字库，支持 GB2312）——已提前在里程碑实现（`kernel/fb/hzk16.h` + `fb_draw_text`，2026-09-30）
- [x] 窗口管理器雏形：`kernel/wm/wm.c/h`——窗口（标题栏+客户区+边框+拖动）+ 控件（标签/按钮带回调）+ 鼠标事件分发（点击/拖动边沿检测，多层窗口从后往前命中）
- [ ] 双缓冲（可选，防撕裂）——未做，后续扩展
- [x] 验收：串口确认 `button '点我' clicked: count=1~5` + `button '退出' clicked`——带标题栏、可拖动、可点击按钮的窗口跑通
- 遗留：无动态标签/多窗口 z 序管理/键盘事件分发——后续按需扩展；按钮回调用文件级 static（不用 GCC 嵌套函数，trampoline 需可执行栈）

### 阶段 5 — qithon 虚拟机（C 实现）
**状态**：✅ **v1 实机验收通过（2026-10-01）**：qithon 树遍历解释器作为 128 页 ring3 用户进程运行，从 initramfs 加载 demo.jky 解释执行，串口输出与构建机宿主机自测逐行一致。

**地基补充（2026-09-30 内核遗留补全）**：
- [x] 文件 I/O syscall：SYS_open/read/close + ramfs fd 表（每进程 8 个 fd）——用户进程可读 initramfs 文件
- [x] PIT 抢占式调度：8253 通道 0 模式 3 ~100Hz → IRQ0 tick 计数 → 每 10 tick 设 g_need_resched → dispatch 入口自动 yield
- [x] ramfs 独立模块化：`kernel/fs/ramfs.c/h`（从 main.c 内联抽出）
- [x] **handoff 安全副本**：kmain 开头拷贝到 BSS——原地址 0x6F000 在 pmm 眼里是"空闲"，页表帧 kmemset 会覆盖（实测 [fb] GOP fb=0 后 GUI 丢失）
- [x] vmm_map_page 增加 supervisor 权限（无 US）：用户页表映射 initramfs 为内核专用页，syscall 可读但用户态直接访问 #PF——隔离保安全

**qithon VM 主体（2026-10-01）**：
- [x] **多页用户进程**：内核代码区从单页 4088B 扩到 128 页 512KB（`USER_CODE_PAGES`），栈 8 页 32KB；文件尺寸上限 = 127 页；隔离魔数移到最后一页页尾（pid 编码，每进程不同）
- [x] 按 `QITHON-LANG.md` 实现：词法 → 语法(AST) → 树遍历解释器（不发射字节码）——`apps/qithon.c`（~1500 行，双模式：freestanding + `-DQITHON_HOST_TEST` 宿主机自测）
- [x] `.jky/.ndn` 源码加载器：SYS_open/read/close 加载 `/apps/demo.jky` → 解析 → 执行
- [x] 原生函数 + 系统调用桥：文件 I/O（open/read/write/exit）已接；GUI 原语与输入留阶段 6
- [x] `SYS_exec(13)`：用户程序可从 ramfs 加载程序替换自身（切内核 CR3 创建后切换）
- [x] 编译进 initramfs（`/apps/qithon.bin`，23.7KB；构建脚本含构建机宿主机自测步骤）
- [x] 验收：demo.jky 全链路通过（阶乘/循环/数组/条件/类型转换/浮点/内建函数/中文输出）

> **2026-10-01 M5 验收补记（实机调试掉的 3 个根因 bug，均为系统级经典坑）**：
> 1. **多函数 flat binary 的入口锚定**：内核固定跳 0x400000，但 ELF 入口在 .text 第 0x38c0 处（几十个函数排在 _start 前）→ 首跳进了 `q_memset`，从清零栈上 `ret` 弹出 RIP=0 → #PF。修复：`user.ld` 增加最优先的 `.text.entry` 段 + `_start` 加 `__attribute__((section(".text.entry")))`。prog_a/b 之前能跑纯属 -O1 全内联后入口恰在 0x400000。**教训：flat binary 内核跳固定地址时，多函数程序必须显式锚定入口。**
> 2. **initramfs 1:1 映射与用户代码区重叠**：initramfs 物理地址 0x428000 落在用户代码区 0x400000~0x480000 内，supervisor 1:1 映射把 26 个用户页覆盖成只读 → qithon 写 .bss 时 #PF（err=0x7）@0x428CE0。单页时代用户区只到 0x401000 永远撞不上，多页化后撞了。修复：initramfs 改映射到固定内核窗口 `RAMFS_WINDOW_BASE 0x60000000`，ramfs_read 经 `ramfs_window_ptr()` 访问。**教训：任何 1:1 映射都要检查与用户地址区间的重叠。**
> 3. **用户态入口栈对齐 ABI**：首跳 RSP=栈顶-16（≡0 mod 16），但 gcc 按"被 call 调用"假设入口 RSP≡8 → 所有栈帧对齐推算整体偏 8 → eval_call 绑定函数帧的 `movdqa` SSE 对齐拷贝 #GP(err=0)。修复：初始 RSP=栈顶-8（模拟 call 压过返回地址的入口约定）。prog_a/b 无 SSE 对齐指令从未暴露。**教训：用户进程入口要模拟 call 约定（RSP≡8 mod 16），否则任何 SSE 对齐指令全崩。**
> 4. **宿主机双模式自测法**：qithon.c 以 `-DQITHON_HOST_TEST` 编译后直接在构建机跑 demo.jky（同源码同静态池），构建日志里的宿主机输出与实机串口逐行对照——本方法在构建机上先抓掉了 parse_block 漏存语句链（所有块变空块）的逻辑 bug，省掉一轮 VM 往返。
> 5. **词法约定（写入 QITHON-LANG.md）**：关键字只在记号起点优先匹配、标识符内部不拆分（否则『阶乘』被拆成 阶+乘），中文运算符两侧须留空格或用 ASCII 别名；规范内建名『幂运算』以保留字『幂』开头无法词法化，已更名『求幂』。
> 6. 验收输出（串口实测）：阶乘(10)=3628800、1加到100=5050、数组遍历 5 项、长度(姓名)比较、转换为字符串、3.14159/开方(9)=3/求幂(2,16)=65536、长度("你好，世界")=5 全部正确；qithon exit 后正常回 GUI。
>
> **v1 范围外（阶段 6 起）**：GUI 原语（SYS_win_* 事件循环）、问（输入 syscall）、试试/捕获（异常处理）、借用模块真实化、argv 传参。

### 阶段 6 — qithon 文件资源管理器（首个正式应用）
**状态**：✅ **串口级验收通过（2026-10-01）**：qithon v1.1 GUI 原语 + `文件管理器.jky` 全链路实机跑通（开机→启动 FM→解析 357 记号/219 节点→事件循环稳定运行，PIT 10ms 打进 ring3 零异常）；桌面镜像已同步。**用户鼠标实机验收待做**（与阶段 7 新字体一起验收）。

- [x] 内核 GUI syscall 面：`SYS_win_create/title/size/label/button/settext/poll/clear/reset`(20-28)，窗口/控件 1 基编号，文本池 `g_wintext[8][16][128]`；坐标打包 label `a2=x|y<<12`、button `a2=x|y<<12|w<<24`
- [x] 目录列举 `SYS_dir_select/dir_fetch`(14/15)（ramfs 前缀过滤+文件夹去重）+ `SYS_time`(16)（PIT tick 单调钟）
- [x] `SYS_exec(13)` 带参数页（argv 写入 0x47F000 页首）；`SYS_exit` code 0=重启 FM / 1=回桌面（q_fail 走 1 防崩溃重启死循环）；idle hook 重启机制 `proc_restart_with_arg`
- [x] qithon v1.1：GUI 短语关键字（`创建名为…的主窗口`/`里边绘制标签显示`/`里边绘制按钮显示`/`绑定点击事件`/`字体大小为` 等）、VM 侧自动布局（标签/按钮自顶向下堆叠）、点击回调绑定表 `g_binds[64]`
- [x] 新 natives：取目录数/取目录项/找字符/取子串/读整个文件/运行文件/退出程序/回到桌面
- [x] `initramfs/apps/文件管理器.jky`：根目录/进入文件夹（initramfs 两层）/文件双击打开（<40 tick；`.jky`→运行文件 / `.txt`→状态栏+串口 / 其余提示）/返回上级/全中文界面；首个编号反推条目序（免数组）
- [x] 宿主机双模式自测扩到 FM 脚本（`-DQITHON_HOST_TEST` 跑 demo.jky + 文件管理器.jky），构建一次通过
- [ ] 用户鼠标实机验收（待阶段 7 新字体后一起做）

> **2026-10-01 M6 验收补记（实机调试掉的 3 个根因 bug + 1 个词法器 bug）**：
> 1. **bootloader 遗留段寄存器 CS=0x18（RPL0 却引用 DPL3 的用户代码段描述符）**：kmain 从 bootloader 接管后从未重载段寄存器；long mode 忽略段基址/限长所以一直“能跑”。阶段 6 把 ps2_init 提前到 kmain 后，第一次在纯 kmain 上下文开中断，IRQ12 的 iretq 装载 CS 时 RPL(0)≠DPL(3) → #GP(err=0x18)。老构建 ps2_init 在经历过 syscall 的 gui_main 里跑（CS 已被 sysret 装对）才没暴露。修复：`gdt_init` 在 lgdt 后用 far return 重建 CS=0x08 + DS/ES/SS=0x10。**教训：接管执行流后必须显式重载全部段寄存器，“能跑”不代表段寄存器是对的。**
> 2. **GOP 帧缓冲物理区未映射进用户页表**：GUI syscall 在用户 CR3 下运行，fb 直写物理地址（当虚拟地址用）→ 写 0xF0000000 时 #PF(err=0x2)。与 M5 initramfs 同源坑：用户 PML4 只共享内核高半区，低物理区身份映射不在用户页表里。修复：`proc_create` 第 4.5 步把 fb 物理范围按原地址 supervisor 映射进用户页表（新增 `fb_phys()/fb_span()` 查询接口）。**教训：每张用户页表都要独立检查“内核代码会替用户碰的所有物理区”。**
> 3. **本机 VMware 的 sysretq 实测装载 CS=STAR[63:48]+16（compat 语义），与 Intel SDM 字面语义相悖**：`syscall_entry.S` 用 `48 0F 07`（REX.W=1），按 SDM 应装 CS=0x1B，实测装 0x2B（TSS 型描述符）→ 用户进程 CS=0x2B，第一次 PIT 中断打进 ring3 后 iretq 装 CS=0x2B → #GP(err=0x28)。诊断三板斧：qithon 入口自报 CS/SS + 前 5 次 ring3 中断记录 + #GP 帧转储；STAR/EFER 读回全对（STAR=0x001B000800000000）排除配置错。修复：**ring3 返回路径整体弃用 sysretq，改手写 iretq 帧**（syscall_entry.S 全量重写：`[SS][RSP][RFLAGS][CS][RIP]`+13 通用寄存器，与 proc_create 预置帧同构；CS=0x1B/SS=0x23/RFLAGS=0x202 手写）。修复后 qithon 入口 CS=0x1B ✓，PIT 10ms tick 打进 ring3 全部正常返回。**教训：入口自检寄存器、实测为准；iretq 返回路径比 sysret 少踩 MSR 语义坑。**
> 4. **KWS 关键字表 len 字段是 memcmp 长度**：新增 GUI 短语关键字时把 len 标成字符数而非 UTF-8 字节数（`里边绘制标签显示` 标 27 实为 24、`的窗口标题等于` 标 24 实为 21）→ memcmp 永不匹配 → 关键字静默失效（能编译能跑，运行时解析成变量名）。本地 Python 复刻词法器静态自检（`.temp/check_fm_lex.py`）一次抓掉 2 处 + FM 脚本里 `并且`（应为 `和`）。**教训：中文关键字表改动的静态自检要进构建流程。**

### 阶段 7 — TTF 矢量字体 + UTF-8 全链路（文字更全更好看）
**状态**：✅ **实机验收通过（2026-10-01）**：内核自研 TTF 引擎解析微软雅黑（TTC/cmap 格式 12/UCS-4 全 Unicode/30133 字形），FM 全界面雅黑 20px 抗锯齿渲染，中英数字混排正常；UTF-8 全链路打通。方案详见 `FONT-UTF8.md`。

- [x] 内核 TTF 解析器 `kernel/fb/font.c`：head/maxp/cmap(格式4+12)/loca/glyf/hmtx(+hhea)，composite 字形递归展开，TTC 集合（ttcf 取 face 0）；字体从 initramfs `/boot/font.ttf` 读取
- [x] 光栅化：二次贝塞尔展平 + 扫描线非零绕数 + 4 次垂直子采样抗锯齿 + 字形缓存（direct-mapped by (字形号,字号)，.bss ~1.7MB）
- [x] `font_draw_text_sz/fb_text_width_sz` UTF-8 主路径；HZK16 留作 `font_ready()==0` 时回落（fb_draw_text 旧接口保留供 gui_main 编辑器兼底）
- [x] qithon 删 GB2312 转换（`qithon_utf2gb.h`/`q_to_gb` 全部调用点 + 生成脚本，文件已删），UTF-8 直传；内核 gui_main 的 GB2312 字节数组改 UTF-8 字面量
- [x] `SYS_win_label` a2 高位 pack 字号（x|y<<12|size<<24），qithon `字体大小为 N` 运行时求值生效；UI 指标整体调大（UI 20px、WM_TITLE_H 32、按钮 32、布局行进 34/42）
- [x] 构建适配：字体拷入 initramfs（优先 msyh.ttc 回退 simhei.ttf，`.gitignore`）；efi.img 16→32MB；loader 单文件上限 16→32MB；FM 窗口 700×560 可见 8 项
- [x] 验收：FM 全界面雅黑 20px 抗锯齿渲染正常（用户目视确认）；鼠标操作验收待用户后续核实（阶段 6 欠账）

> **2026-10-01 M7 实现补记**：
> 1. **TTC 表偏移是文件绝对偏移**：find_table 最初按 `base + 表偏移` 计算， standalone TTF（base=0）正常， TTC（base=face0 sfnt 偏移）双倍累加 → cmap 指错 → `nsub` 读出 332 垃圾值、全部子表越界。修复：表偏移直接用 `be32(record+8)`（从文件起始算）。**教训：TTC 各 face 的表目录 offset 字段是文件绝对偏移，不是 face 相对。**
> 2. **SYS_win_poll 切内核 CR3 渲染**：字体数据用原始物理指针（initramfs 身份映射），用户 CR3 下未映射 → poll 不碰用户内存（仅读内核 BSS 文本池/写 fb/读字体），故在 dispatch 入口切内核 CR3 渲染、返回前切回用户 CR3。免 ramfs 窗口转换、gui_main 兑底也直接可用。**原本设计走窗口，实测发现 poll 不碰用户内存后改切 CR3 更干净。**
> 3. **wm_add_label 不在创建期算宽度**：`font_text_width_sz` 要读字体数据，在用户 CR3 下未映射会 #PF。而 label 宽度不参与命中测试（仅按钮用）、渲染时也不读 c->w，故创建期留 0，宽度计算移到 draw_window（内核 CR3）里。**教训：syscall 路径（用户 CR3）里不能调读字体数据的函数。**
> 4. **alpha 累加用 int 不用 u8**：4 子采样各自 0..255、合计 0..1020， u8 会溢出（每子样本就截断丢量）→ AA 错误。改 int 累加器末尾 /4。
> 5. **find_table 的 out_len 传 NULL 会写物理地址 0**：低内存被身份映射不 #PF 但 corrupt。加 NULL 守卫。
> 6. 内核 BSS 因字形缓存涨到 ~5MB（fc_slot 1024 槽 × ~1.6KB + 边表/缓冲）， kernel.elf 5.5MB， efi.img 32MB 放得下（initramfs 含 18.7MB 字体）。
> 7. 验收输出（串口）：`[font] OK: upem=2048 glyphs=30133 hmtx=29873 asc=2167 cmap=fmt12 loca=long`；FM 解析 357 记号/219 节点，事件循环零异常。

### 阶段 8 — qithon 字节码编译器（混淆）+ 文件查看器 + 桌面环境
**状态**：全部 ✅（2026-10-01）：字节码编译器 + 文件查看器 + 桌面环境（无框背景窗口可调色 + .jkl 快捷方式图标 + 状态栏时钟 + spawn/等待多进程模型）。VM 实测 PASS：开机直进桌面（桌面.qbc 节点 174/函数 3 装载执行），25 秒零异常。**用户鼠标目视验收待做**（点图标→开应用→退应用回桌面）。

- [x] **qithon 字节码编译器**（`.jky` → `.qbc`）：宿主机 host 模式跑词法+语法，AST 节点（48B 定长）+ 函数表（60B 定长）+ 源码 + 字符串池序列化为二进制 `.qbc`（不可读，类似 Java `.class`）
- [x] **VM 装载 `.qbc`**：`_start` 读文件头探测 QBC magic → 分段读入各池 → 偏移转指针 → 直接执行 AST（跳过词法/语法）
- [x] **文件查看器.jky**：列目录选文件查看内容（.txt/.jky 显示文本、.qbc 提示已混淆、.bin 提示二进制）
- [x] 构建流程：`build_all.py` 自动编译所有 `.jky` → `.qbc` 打进 initramfs；main.c 启动用 `.qbc`
- [x] 验收：VM 实测 `.qbc` 装载 219 节点 + 7 函数 → FM 事件循环正常运行（串口 PASS）
- [x] `SYS_spawn`：不替换自身启动新用户进程（现只有 exec 替换自己），返回 pid；配套 `SYS_check_child`（0=运行中/1=已退出/-1=无此进程）、`SYS_win_paint`（整窗涂色）；exec 继承旧 pid（桌面按 pid 等待跨 exec 不断链）、进程槽回收（退出槽可复用，反复启停应用不漏槽）
- [x] 窗口所有权：WM 窗口记属主 pid（`dead`/`owner_pid`/`plain`/`bg_color` 字段），进程退出/exec 收尸其窗口；`SYS_win_reset` 改为只关属主自己的窗口（spawn 模型下不清他人窗口）；窗口槽死槽复用；状态栏改为永远置顶（重绘最后画）+ 时钟 HH:MM:SS（`proc_tick_total`，每秒自动标脏，双缓冲不闪）
- [x] `桌面.jky`（桌面.qbc 11921B）：全屏无框窗口深蓝背景 1980255 可调 + 左列图标按钮（宽度 200）+ 点击启动应用并等待退出（`稍等()` 让出 CPU，单前台模型）
- [x] 快捷方式：`/apps/*.jkl` 一行文本 = 目标 `.qbc` 路径；显示名 = 文件名去后缀；内置 文件管理器.jkl / 文件查看器.jkl
- [x] 文件管理器改造为桌面应用：`运行文件` 保留 exec（pid 继承保证桌面等待不断链）；`回到桌面` = 普通退出（桌面收尸其窗口后继续轮询）
- [x] **多进程 syscall 并发修复**（桌面模型首次暴露）：① rax 存帧 —— `syscall_entry.S` 帧新增 rax 槽（ksp_saved+96），dispatch 外壳把返回值写回发起者帧，rax 不再跨进程透传；② PIT 抢占延迟到系统调用完成之后（原入口抢占会把 case 体切到目标进程 CR3 下解引用发起者用户指针，单进程时代无症状）；③ `SYS_yield` 静默化（等待循环高频让出不刷串口）
- [x] qithon v1.2 新语法：`创建名为 X 的无框窗口`（空标题→内核 plain）、`设置 X 的背景颜色等于 N`、按钮 `宽度 N` 子句、natives `稍等/启动应用/查子进程`
- [x] 验收：开机直接进桌面（VM 实测串口 PASS，25s 零异常）；点图标开 FM → 关 FM 回桌面（待用户鼠标验收）

> **阶段 8 踩坑记录（多进程首发）**：
> 1. `KWS 表 len 字段必须等于 UTF-8 字节数`：`的背景颜色等于` 7 字 = **21B** 不是 18B（本地词法自检器抓到）；且表按字节长度降序插入。
> 2. `标识符/natives 不能以关键字开头`：`显示名` 被 `显示` 截断、`让出` 被 `让` 截断（词法器记号起点关键字优先），改名 `图标名`/`稍等`。
> 3. 抢占切在 dispatch 入口 → case 体用发起者的参数却跑在目标进程 CR3/fd 表下（用户指针串台）+ rax 透传把返回值送给错误进程。修复：调用体跑完再切 + rax 存帧。单进程时代不可能暴露，多进程必炸。
> 4. 桌面全屏窗口会被 `wm_create_window` 的 10px 边距钳位挤出屏幕 → 尺寸等于屏幕时取消钳位。
> 5. `.jkl` 内容不要尾换行（natives 里也做了尾白剔除兑底）。

### 阶段 8.1 — 桌面右键菜单 + 自适应（✅ 2026-10-02）
**状态**：✅ VM 实测 PASS（桌面.qbc 308 节点/13 函数，25s 零异常）。右键桌面弹菜单（更改壁纸颜色/刷新桌面）、右键 FM 弹菜单（刷新/返回/退出）、点空白关菜单、`屏幕宽()/屏幕高()` 自适应铺满。

- [x] 内核：`SYS_ev_info(32)`（右键/空白点击信息打包）、`SYS_win_close(33)`（关自己的窗口，菜单消亡）、`SYS_win_at(34)`（移动+屏幕内钳位）、`SYS_screen(35)`；`wm_sys_poll` 事件码 -2=右键 / -3=空白点击（右键按下沿锁存命中窗口+坐标）
- [x] qithon：`设置 X 的右键事件等于 F` / `设置 X 的空白点击等于 F`（KWS 各 21B，窗口级绑定表）；natives `事件窗口/事件横坐标/事件纵坐标/关闭窗口/移动窗口/屏幕宽/屏幕高`
- [x] 壁纸换色：右键 → `更改壁纸颜色` → 预设色子菜单（深蓝/墨绿/暗紫/石墨灰/暗夜黑）；FM 刷新按钮撤掉（右键取代）
- [x] **桌面 v2 需求清单**（用户 2026-10-02 口述）→ `DESKTOP.md` 第 12 节：任务栏/窗口三键/真多窗口/记事本/文件关联/壁纸上传，按依赖分阶段（8.5/8.6/8.7）

### 阶段 8.2 — 桌面 v2 视觉 + 多窗口共存（✅ 2026-10-02）
**状态**：✅ VM 实测 PASS（桌面.qbc 560 节点/18 函数，25s 零异常）。右键菜单改为菜单项样式（无边框左对齐按下高亮）、桌面图标改为缩略图色块+下方文字网格、单击选中高亮/双击打开/右键属性窗、.jkl 后缀系统级隐藏、**多应用窗口共存**（点图标不等待，FM 与查看器同时运行）。
- [x] 内核：`SYS_win_menuitem(36)`/`SYS_win_icon(37)`/`SYS_win_select(38)`；WM 新控件 `WM_CTRL_MENU`/`WM_CTRL_ICON`；**z 序表**（g_z[8]/g_zn，z_push/z_drop，渲染按 z 序、命中按 z 序、点击置顶，槽号与编号解耦）；**事件按属主路由** `wm_sys_poll(pid)`（多应用共存核心：事件窗口属主 != 调用者时不消费不返回，留锁存器等属主 poll）；plain 非全屏画 1px 边框
- [x] qithon：`在 X 里边绘制菜单项显示 T [绑定点击事件 F] [命名为 V]`（K_WMENUITEM 27B）、`在 X 里边绘制图标显示 T [颜色 N] [绑定点击事件 F] [命名为 V]`（K_WICON 24B + K_WICOLOR 颜色 6B）、`设置 X 的图标网格等于 列数, 横距, 纵距`（K_WGRID 21B）；natives `选中控件(编号)`；qwin 加 `icon_cols/gapx/gapy/idx` 网格布局字段
- [x] 桌面.jky v2：图标网格（`屏幕宽() 除 120` 列数自适应，色块按文件名长度取余 5 选色）、单击选中高亮/双击打开（~400ms 双击判定同 FM）、右键菜单含“打开/属性/更改壁纸颜色/刷新桌面”（选中时多前两项）、属性窗口（名称/目标/类型/大小）、**多开不等待**（点图标 启动应用 后直接回事件循环，可继续点其他图标，多应用并存）
- [x] 文件管理器.jky：菜单改菜单项样式（3 项）、`.jkl` 后缀系统级隐藏（显示名去后缀，打开仍用全名）、`.jkl` 双击 = 快捷方式语义 启动应用(读目标)（多窗口共存）
- [x] 验收：VM 实测 PASS，25s 零异常；桌面图标网格 + 右键菜单 + 多应用并存

> **阶段 8.2 踩坑**：变量名 `显示名` 又撞关键字 `显示`（第三次同款坑），改名 `列表名`。本轮新增 4 个 KWS（27B/24B/21B/6B）本地词法自检器全验证通过。

### 阶段 8.5 — 桌面 v2：任务栏 + 窗口三键 + 键盘路由（✅ 2026-10-02）
**状态**：✅ VM 实测 PASS（桌面.qbc 560 节点/18 函数，25s 零异常）。底部任务栏（窗口按钮列表+时钟）、窗口右上角三键（—最小化 / □最大化还原 / ✕关闭）、GUI 键盘事件路由（SYS_key_poll）、撤应用退出按钮。

- [x] 内核：`SYS_key_poll(39)` 弹键盘事件（type|key<<8|ch<<16|ctrl<<24|shift<<25）；ps2.c 加 F5(0x3F)/Up(E0 48)/Down(E0 50)/Enter(0x5A)/Esc(0x76) scancode；`PS2_KEY_F5=7`/`UP=8`/`DOWN=9`/`ENTER=10`/`ESC=11`
- [x] 窗口三键装饰：`wm_window_t` 加 `minimized/maximized/prev_x/y/w/h`；标题栏右上角画 ✕(红)/□(黄)/—(绿) 三按钮；命中测试 + `wm_minimize`/`wm_maximize`/`wm_restore`；最小化不渲染（draw_window 跳过 minimized）；最大化=整屏减状态栏减任务栏
- [x] 底部任务栏（`wm_draw_taskbar`）：高 40px，左 GRND 开始按钮 + 窗口按钮列表（每个 100px，截断标题 8 字符）+ 右侧时钟；`hit_taskbar` 点击窗口按钮 → z_push 置顶 + 取消最小化（还原）；任务栏在 wm_draw_desktop 后画 = 永远置顶
- [x] **窗口 ✕ 关闭 → 进程退出**：`wm_sys_poll` 检测调用者无 visible 窗口时返回 **-4**；qithon `NWSHOW` 收 -4 调 `q_exit(0)`（主窗口被 ✕ 关 → 进程自然退出，不用点"退出"按钮）
- [x] 撤应用退出按钮：FM "退出文件管理器" 按钮与右键菜单项已删（点窗口 ✕ 即退出）
- [x] qithon：`取按键()` native（NA_KEYPOLL）返回事件码

### 阶段 8.5 剩余待做
- [ ] F5 刷新桌面（需桌面.jky 接入取按键()）
- [ ] 记事本打字（需多行文本编辑控件 + 取按键() 接入，阶段 8.7）
- [ ] 桌面图标拖动排列/换图标（布局持久化依赖磁盘）
- [ ] 设置应用（字号缩放；分辨率运行时不可改见 8.6 说明）

### 阶段 8.6 — 磁盘驱动与可写文件系统（✅ 2026-10-02）
**状态**：IDE PIO 驱动（4 端口 IDENTIFY 签名判定 ATA/ATAPI，运行时锁定端口）+ FAT16 文件系统（MBR+BPB+双FAT+根目录，自研格式化）+ 磁盘 syscall 桥（40-44）+ qithon natives（磁盘就绪/保存磁盘文件/读磁盘文件/磁盘文件数/磁盘文件名）+ 文件管理器右键磁盘菜单全部落地，VM 实测全链路 PASS（探测→格式化→读写→持久性→用户态调用链）。FAT16 仅 8.3 ASCII 名（中文 LFN 后续）；VFS 统一接口/重命名/复制/移动剪切留 8.7 记事本一起做。

- [x] IDE PIO 驱动：`ide_init` 4 端口 IDENTIFY 探测（运行时 `g_ide_base/g_ide_slave` 锁定），`ide_read_sector`/`ide_write_sector`（LBA28），`ide_sector_count()` 暴露 IDENTIFY 扇区数
- [x] **IDE 探测调试**：① VMware VMX 缺 `ide1:1.present = "TRUE"` 导致磁盘根本不挂载（vmware.log 无 DISKUTIL 记录证实）；② IDENTIFY 签名判定（ATA=00 00 / ATAPI=14 EB / SATA=3C C3）区分光驱和硬盘
- [x] FAT16 文件系统驱动 `kernel/fs/fat16.c/h`：MBR 分区表 → BPB 解析 → FAT/根目录/数据区定位；空盘格式化（`fat16_format` 写 MBR+BPB+双FAT+根目录，fat_size 迭代收敛）；文件创建/读/列表/删除（FAT 链分配释放、目录槽复用）；内核自测创建→读回→列表→删除→重建
- [x] 磁盘 syscall 桥（40-44）：`SYS_disk_ok/write/read/list/item`，内核侧 64KB 静态缓冲中转（syscall 期间不抢占无重入），`fat16_dirent_t` 列表缓存
- [x] qithon natives：`磁盘就绪/保存磁盘文件/读磁盘文件/磁盘文件数/磁盘文件名`（命名避关键字前缀坑：磁/存/读/列 安全）；文件管理器右键菜单 +3 项（保存/读取/列出磁盘文件）+ 启动自检（串口验证 5 syscall 链路）
- [ ] VFS 层：ramfs 只读 + disk 可写统一接口（留 8.7 记事本）
- [ ] 文件重命名/复制/粘贴/移动/剪切 syscall + qithon natives（留 8.7 记事本）
- [ ] 壁纸上传图片文件（需可写 FS + 图片解码器 BMP 先行；留 8.7+）
- [ ] 运行时改分辨率：UEFI 限制（ExitBootServices 后 GOP 不可用），方案=bootloader 菜单加分辨率选项

**踩坑记录**：
1. **VMX `ide1:1.present` 缺失** — VMware Workstation 17 (HW22) 对 IDE 设备需显式 `present="TRUE"`；只写 `fileName` 不挂载，vmware.log 无 `DISKUTIL: ide1:1` 行即可证（光驱 `ide1:0.present="TRUE"` 有，磁盘漏写）
2. **IDENTIFY 签名判定** — 裸读 status 区分不出 ATAPI（光驱也回 0x50）；必须发 IDENTIFY(0xEC) 后读 LBA_MID/LBA_HI：ATA=00 00、ATAPI=14 EB、SATA=3C C3
3. **空盘 MBR 不能验 0x55AA** — MS-DOS.vmdk 是 2GB 空盘，sector 0 全零；改为 IDENTIFY 成功即就绪，读 LBA0 只打日志不验签名
4. **FAT16 fat_size 迭代收敛** — 粗估→算 clusters→重算 fat_size→再算 clusters；2GB 盘得 spc=64/簇 32KB、fat_size=256、65495 簇（4085-65524 范围内）
5. **qithon native 命名避关键字前缀** — `磁盘就绪/保存磁盘文件/读磁盘文件/磁盘文件数/磁盘文件名` 全用 磁/存/读/列 起头，避开 让把当在真假空和加减乘除/设置显示清空 等关键字截断（词法自检器 `.temp/check_desktop_lex.py` 全过）


### 阶段 8.7 — 桌面 v2：应用（✅ 2026-10-02）
**状态**：记事本 v1（按键事件路由 + 取字符 native + 打字编辑 + 保存/打开磁盘文件 + 启动自动载入）+ 文件关联（.txt→记事本，OPEN.TXT 中转）+ 打开方式对话框（未知类型弹应用选择）+ VFS 统一读（`读整个文件` 支持 `/disk/` 前缀路由到 FAT16）全部落地，VM 实测桌面启动稳定。另存为/编码选择/自动换行/二进制打开/LFN 中文长文件名留后续。GPU 渲染方案文档已出（`docs/GPU-SVGA.md`，实施归独立阶段）。

- [x] **记事本 v1** `initramfs/apps/记事本.jky`：qithon 按键事件路由（`设置 X 的按键事件等于 F` + 事件循环每轮 `q_key_poll` 分发 + `取最后按键` native）+ `取字符(ascii)` native（ASCII→单字符字符串）+ 打字追加/退格删除/回车保存 + 保存/打开 NOTE.TXT + 启动自动载入上次内容（磁盘持久化）
- [x] **qithon 按键事件机制**：新关键字 `的按键事件等于`（K_WKEY/NWKEY）+ `g_key_binds[8]` 窗口级绑定 + `g_last_key` 全局 + NWSHOW 循环每轮弹键盘事件分发 + `取最后按键`/`取字符` 两个 native（宿主桩+内核桥）
- [x] **文件关联**：FM 双击 `.txt` → 读内容写 `OPEN.TXT`（磁盘中转）→ 启动记事本（记事本优先读 OPEN.TXT）
- [x] **打开方式对话框**：FM 双击未知类型 → 弹"打开方式"窗口（菜单项：用记事本打开/用查看器打开）→ 选应用启动
- [x] **VFS 统一读**：`读整个文件(路径)` 内核侧 `/disk/` 前缀路由到 FAT16（去前缀传 8.3 名给 `q_disk_read`），否则走 ramfs；用户态统一 API 读两种 FS
- [x] **GPU 渲染方案文档** `docs/GPU-SVGA.md`：VMware SVGA II 设备/寄存器/FIFO/GMR/2D 命令/初始化流程/集成方案/实施步骤/工作量评估
- [ ] 另存为（需文件名输入控件/文件选择器；记事本 v2）
- [ ] 编码选择/自动换行/二进制打开（记事本 v2）
- [ ] FAT16 LFN 中文长文件名读写（UTF-8↔UTF-16 编解码 + LFN 目录项 + 8.3 短名生成；后续阶段）
- [ ] GPU 2D 加速实施（方案已出，独立阶段）
- [ ] **以管理员身份运行/UAC**（用户 2026-10-02 提出待后续）→ 阶段 9 用户权限落地后接

**踩坑记录**：
1. **`取余` 是运算符关键字非函数** — qithon 里 `取余` 是 K_MOD 中缀运算符（`a 取余 b`），不是 native 函数调用 `取余(a,b)`；记事本拆解按键值用 `原始 取余 256`、`(原始/256) 取余 256`
2. **qithon 全局变量机制** — 函数内 `让 X 等于` 时 `scope_find` 先查当前帧局部，找不到则 `scope_set` 新建**全局** `g_glob`；故主()里的 let 实际建全局，跨函数共享（记事本 文本/文件名 在主()建，处理按键/点保存直接访问）
3. **`取字符` native 必要** — ps2 键盘事件 ch 是 ASCII 码（数字），qithon 无 chr()，需新增 `取字符(码)` native 把 ASCII 码转单字符字符串（仅 0-127；中文输入法属阶段 10）
4. **VMX `ide1:1.present` 缺失**（8.6 遗留）— 已修，磁盘正常挂载


### 阶段 9 — 用户与权限管理（先文档后实现）
**目标**：用户表 / 登录会话 / 权限位；登录界面与管理应用用 qithon 写。方案详见 `USERS-PERM.md`（**先写文档再动代码**）。

- [ ] 设计文档 `USERS-PERM.md`
- [ ] 内核：`proc_t` 带 uid；受限 syscall（运行文件/关机等）加权限检查
- [ ] 用户数据：`/etc/用户.jky` 种子配置（initramfs 只读，运行时内存表；可写持久化等磁盘驱动后补）
- [ ] 登录界面 + 用户管理应用（qithon 写）
- [ ] 验收：不同用户登录可用功能不同

### 阶段 10 — 中文输入法（后续）
- [ ] 拼音/五笔输入法框架，接入键盘事件 → 候选词 → 文本框
- [ ] 验收：能在 qithon 应用里输入中文文件名

---

## 4. 全中文约定

- 所有面向用户的文本：菜单、提示、报错、命令、窗口标题 → 中文。
- 代码内标识符：qithon 变量/函数名用中文（如 `主窗口`、`用户名`）；C 内核代码保持英文（工程惯例）。
- 系统级缩写保留：GRND（系统名）、GOP（图形输出协议）、VFS（虚拟文件系统）、UEFI、RAMfs。
- 文件后缀：qithon 源 `.qithon`；可执行 `.jky` 或 `.ndn`。

---

### 阶段 8.8 — JUI 可视化 UI 编辑器 + 系统名修正（进行中 2026-10-02）
**状态**：JUI 文档已出；Windows 端 HTML 单文件编辑器已写（拖放设计、JPG 贴图导入、首尾对调加密导出）；GRND 端内核侧 input/image 控件 + 焦点吃键盘 + 3 个新 syscall + qithon `载入界面/绑定控件事件/取输入框内容` natives 全部就绪；示例 `演示界面.jui`（含 64×64 渐变图 RLE）+ `演示应用.jky` 已写。待构建机稳定编译+VM 实测。

- [x] **文档** `docs/JUI-FORMAT.md`：容器格式 + RLE + 首尾 512B 对调加密 + 控件映射 + 编辑器设计 + 加载 API
- [x] **Windows UI 编辑器** `tools/ui-editor.html`（单文件，浏览器打开）：拖放控件 + 8 点缩放 + 属性面板 + JPG 导入（Canvas→RGBA→RLE）+ 导出 .jui（容器组装+首尾对调）+ 载入 .jui（再编辑）
- [x] **.jui 生成器** `tools/gen_jui.py`（Python，模拟编辑器导出，生成示例 `演示界面.jui` 63822B 含 64×64 渐变图）
- [x] **内核 WM** `kernel/wm/wm.c/h`：`WM_CTRL_INPUT`（白底/焦点蓝框/末尾光标竖线）+ `WM_CTRL_IMAGE`（像素池 16×64KB 循环复用，A=0 透明跳过）+ `wm_set_focus_input` + `wm_poll_key_input`（焦点输入框自动吃键盘字符/退格，剩余键 `ps2_push_back` 塞回给用户态）+ 鼠标点击 input 设焦点
- [x] **ps2.c/h**：`ps2_push_back`（塞回队头，焦点 input 不吃的事件还给用户态 `取按键`）
- [x] **proc.c/h**：`SYS_win_input`(45) / `SYS_win_image`(46，像素数打包避 128×128 字节溢出) / `SYS_win_gettext`(47)
- [x] **qithon.c**：`载入界面`(NA_LOADUI，读文件→对调还原→解析容器→逐控件建到指定窗口→id 注入为全局变量) + `绑定控件事件`(NA_BINDCTL) + `取输入框内容`(NA_GETINP) + 3 个平台桥 + 宿主桩 + helpers(jui_swap/jui_le32/jui_atol/scope_set_str)
- [x] **示例应用** `initramfs/apps/演示应用.jky`：`载入界面` → `绑定控件事件(btn1,"点确定")` → 显示；点击确定读输入框更新标签
- [x] **系统名修正** GRND→NDNUTO：内核 banner（main.c）+ bootloader "=== NDNUTO Boot ===" + 应用标题（文件管理器/记事本/查看器/演示应用）+ demo.jky；GRND 保留为启动器名
- [x] **启动界面开关** `boot_main.c` 加 `BOOT_SPLASH` 编译常量：0=跳过 3 秒倒计时直接启动（开发省时间），1=显示倒计时+菜单（正式发布时 `gcc -DBOOT_SPLASH=1` 打开）
- [x] **FM 右键新建**：右键菜单加"新建文本文件"（自动找未占用的 NEW1.TXT..NEW20.TXT 写磁盘空文件）+ 列表合并显示磁盘 FAT16 文件（`[盘]` 前缀）+ 双击磁盘 .txt → OPEN.TXT 中转 → 启动记事本
- [ ] **VM 实测**：构建机网络稳定后构建+VM 实测 .jui 全链路（载入界面→控件显示→点击→读输入框）
- [ ] **新建文件夹** = FAT16 子目录支持 → 留后续（目录项 0x10 + . .. 链接，中等工程量）
- [ ] **新建快捷方式** = 可写 VFS（桌面扫磁盘） → 留后续
- [ ] **JUB1 自创文件系统** → 用户提出 NTFS/Ext2 之后自创 JUB1；FAT16 已可用，JUB1 留后续阶段（先文档再实现）

**踩坑记录**：
1. **qithon `取余` 是运算符非函数** — 中缀 `a 取余 b`（K_MOD），不是 `取余(a,b)` 调用
2. **图片像素数打包避 16 位溢出** — SYS_win_image 第 4 参数塞进 a2 高 16 位，128×128×4=65536B 超过 0xFFFF；改打包**像素数**（≤16384）×4=字节，内核还原
3. **qithon 全局变量机制** — 函数内 `let X` 找不到局部就建全局 g_glob；`scope_set_str` 按字符串建，与源码变量同表可互查（.jui id 直接变 qithon 变量）
4. **混金烤对调自反** — `swap(前512B, 后512B)` 加密即解密（两次对调还原）；.jui "损坏"态魔数在尾部偏移 len-512，对调后回头部
5. **q_load_ui 平台无关** — 用 `q_read_file`（内核=SYS_open 循环，宿主=fopen）而非直接 sys3，两种编译模式都能跑（宿主自测验证 JUI 解析链）

### 阶段 8.7-GPU — SVGA II 2D 加速探测（S1 完成 2026-10-02）
**状态**：GPU 渲染方案文档已出（`docs/GPU-SVGA.md`）；S1 探测（PCI BAR + 寄存器访问 + 读 ID）VM 实测通过。后续 S2-S8（VRAM 映射/FIFO/RECT_FILL/GMR blit/fb 双路径/wm 加速点）待实施。

- [x] **S1 探测** `kernel/drivers/svga.c/h`：PCI 找 00:0F.0 VID=15AD DID=0405 → 读 BAR0/BAR1 → IO 端口读 SVGA_REG_ID = 0x90000002 ✓
- [x] **关键发现**：BAR0 是 **IO 端口**（bit0=1）非 MMIO；VALUE 端口偏移是 **+1** 不是规范 +4（实测 `inl(BAR0+1)` 返回正确寄存器值，+4 读回 0xFFFFFFFF）
- [x] 探测读出：ENABLE=1（已使能） 1024×768 32bpp（与 GOP 一致）、CAPS=0x1000（GMR）、FIFO=16MB、FB_START=0xFB800000、FIFO_START=0x40000
- [x] S2-S3: VRAM 映射 + 使能 SVGA + 设模式（✅ 2026-10-04，详见阶段 8.18）
- [ ] S4-S6: FIFO 命令队列 + RECT_FILL/COPY + GMR blit
- [ ] S7-S8: fb.c 双路径 + wm.c 加速点（方案已出 docs/GPU-SVGA.md，~1500 行工作量）
- [x] **8.19 转向 virtio-gpu**：SVGA II FIFO 三组实验确认此 VMware 版本不支持传统 2D FIFO 命令（详 8.18），用户拍板转 virtio-gpu 路线（OASIS 规范公开 / QEMU 免费 / 参考 Uinxed-Kernel），详见阶段 8.19。

### 阶段 8.23 收尾 — 启动链修复 + qithon 提速（✅ 2026-10-31）
**状态**：VM 实测 PASS（锁屏稳定监听 / 金丝雀五点全稳 / 零异常 / FAT16 自测 PASS）。8.23c~r 系列（UAC 提权/大开始菜单/用户管理/锁屏上滑/RTC 时钟/GC/键盘卡修复）见 git log `1acbea4..c4e445e`，此前未入 ROADMAP，本节补档。

**10-31 修复（上次用户测试串口日志实锤定位）**：
- [x] **开机锁屏.jky 第 50 行英文 `let`（应为"让"）——"启动直接进登录"的根因**：静置循环后监听循环第一轮即 q_fail『未定义的变量 let』→ 进程退出 → idle_hook 拉登录 → 用户看到锁屏一闪而过直接登录界面；最小化登录窗口看到的"锁屏"实为安全模式无窗口态壁纸（无手势逻辑，故拉不开/按键无效）。一行修复。
- [x] **登录进程静默退出循环**（pid2/3"就绪→安全模式开→秒退"无任何日志）：NWSHOW 的 ev==-4 路径原为静默 q_exit(0)，加观测打印 `poll=-4 本进程已无可见窗口`——下轮复现串口直接可见。
- [x] **user_init 字段分割越界写**：行内第 4 个冒号时 `f[fi][fpos]=0` 写 `f[4][0]`（栈上数组外 1 字节 0）——**10-17 遗留"金丝雀被踩"疑案真凶**（修复后五个金丝雀检查点全稳；上一版 proc_create 前 A=09F3 被踩实锤消失）。原嫌疑 FAT16 静态缓冲审查无越界（fat16.c/ps2.c/ide.c/wallpaper.c 逐文件排除）。
- [x] **构建防线**：宿主自测 13（开机锁屏，`timeout||true` 豁免型）输出 grep『运行错误|语法错误|加载错误』命中即 FAIL——let bug 曾被 `|| true` 吞掉非零退出码直通实机，防线必须查输出内容不能只看退出码。
- [x] **锁屏全版本打包**：开发版不再移除开机锁屏.qbc（用户 10-31 明确要求锁屏为标准启动流程；10-16"开发版跳过锁屏"设计废弃，内核回退登录兜底保留防文件损坏）。

**10-31 qithon 解释器提速（语义零改变，12 项宿主自测输出与旧版逐行一致实证）**：
- [x] **native/函数名双哈希**：eval_call 原线性扫 NAT_COUNT=73 项（每次函数调用 O(73) 次 strlen+memcmp，解释器最大热点）+ 函数表 O(F) 线性扫 → 64 桶哈希 O(1)（公式与 g_glob 桶同源 `len*131+首字节 & 63`）；函数查找统一 `fn_find`，点击/窗口事件/检测回调/q_execute 主函数 5 处分发点全部切换；名字长度预存（g_nat_len/g_fn_len），桶内候选比较零 strlen
- [x] **qvar.nl 存名字字节数**：scope_find 局部帧/全局桶/scope_set_str 候选比较原为每候选 q_strlen（隐藏双重成本）→ 直接比 nl；新建 qvar 三入口（call_user_func/scope_set/scope_set_str）同步填 nl
- [x] **0-99 小整数字符串缓存**：q_fmt_i 命中直接返回（时钟/计数/循环下标高频），免池分配+GC 压力；缓存串入 gc_collect 根集保活
- [x] qithon.bin 63226B（+304B）

**10-31 第二轮（用户复测反馈修复：手势没按住判定/壁纸态困死/隐形窗口/三键无日志）**：
- [x] **手势根本缺陷：注释写"按住上滑"，实现只看位移没查按键**——鼠标随手向上一动 60px 即秒解锁（串口实锤走"上滑"路径），用户真手势/按键反而没机会用。修复：`SYS_mouse_pos` 返回值高 8 位打包按键位（bit24=左键，低 24 位坐标语义不变、现有拆包不受影响）；脚本必须"按住左键 + 向上累计 120px"，未按住/向下/松开一律清零（Windows/手机手势同款）；静置定基阶段同时 drain 键盘残留（防引导期按键秒"按键解锁"）。**VM 实测实证：无真实按住拖动不再误触发**（未按住时上滑量被清零，物理上不可能解锁）。
- [x] **hit_win 不排除 minimized**：壁纸态下隐形的最小化窗口仍可被点击命中/拖动/触发三键（用户实报"锁屏窗口能拖不能点"的诡异根源），命中判定统一加 `!minimized`。
- [x] **壁纸态困死**：登录窗口最小化后安全模式隐藏任务栏 → 无任何还原入口。修复：锁屏态点击任意处 = 还原属主最小化窗口（"点击继续"语义；真锁屏进程无窗口不受影响）。VM 实测最小化↔还原往返 3 次全链通过。
- [x] **三键诊断日志**：wm_close_window/wm_minimize 执行必打串口（用户实报"点三键没反应"曾无任何日志可查）。
- [x] host 桩 q_yield/q_key_poll 静音（锁屏自测循环曾把构建日志刷出 751 万行）。

**10-31 第三轮（用户复测反馈修复：锁屏鼠标超卡 / 点击一下就开 / 手势方向钦点反转）**：
- [x] **锁屏态渲染 30 tick(~3.3Hz) → 2 tick(50Hz)**——用户实报"刚开机鼠标超级卡，过锁屏就不卡"：光标跟着 3 帧/秒刷新完全不可用，且 300ms 刷新下屏幕坐标与实际坐标脱节，用户点击时 VMware grab 跳变被误判成手势（"摁一下就开"）。锁屏进程独占 CPU，渲染不挤别人；10-17 担心的登录应用双渲染互踩早已被 wm_secure_owner_windowless() 排除。
- [x] **手势方向反转：按住向下拖**——用户钦点"按住往下滑才开"（Windows 10 PC 锁屏同款语义，此前实现反了）。
- [x] **按下边沿重置**：按住 0→1 瞬间清零且起算点=按下点——VMware 抓取/点击瞬间的坐标跳变不再被当成手势位移（"摁一下就开"的另一半根因）。
- [x] 瞬移过滤 256px → 100px（50Hz 下 20ms 人类拖动极限远低于 100px，大跳变=坐标同步噪声）。
- [x] **按键解锁链路实测正名**：第三轮 VM 实测真实按键触发"[开机锁屏] 按键解锁" ✓——上轮用户按键无反应实为 **VMware 键盘抓取时机**（点进 VM 窗口前键盘输入归 Windows 宿主，事件根本没进 guest）。测试指引：**先点一下 VM 窗口再按任意键**。

**踩坑**：qithon 词法器把英文 `let` 当合法 ASCII 标识符——编译期（.qbc 生成）不报错，运行期求值才炸『未定义变量』；超时型自测的 `|| true` 会把崩溃退出码吞掉。**防线要查输出内容，不能只信退出码/编译通过。**

### 阶段 8.22 — 开机动画：GRND 老启动界面删除 + bootloader JPEG 解码器 + 发布/开发版开关（✅ 2026-10-14）
**状态**：远程构建双版本 PASS（开发版/发布版）+ VMware 实测双 PASS + JPEG 解码器宿主对拍 PSNR 44~55dB。**用户规划落地：113 帧动画直接替代老启动画面，播完才进内核；开发版不打包秒进。**

- [x] **`bootloader/jpeg.c/h` baseline JPEG 解码器（freestanding，约 470 行）**：支持 baseline sequential(SOF0/1) + 3 分量 YCbCr + 采样 h/v∈{1,2}（含 420）+ 标准 huffman + DRI/RSTn + 8-bit 量化表。纯整型运算：ZAG 之字序表 + Q12 余弦表（Python 生成，规范 64 项核对一致，**纯 DC 校验 V=64→136 精确命中**）；两 pass 分离 IDCT（pass1 s64 累加 >>12、pass2 >>14，防最坏 26 万级系数溢出）；huffman 规范码逐位匹配（jpeg-6b 同构 maxcode/mincode/valptr）；位读取器处理 FF00 填充/RSTn（清 DC 预测）/EOI。输出三采样平面（Y 全分辨率 + Cb/Cr 按采样率），blit 时按 w/h 裁剪。
- [x] **`bootloader/anim.c/h` 播放器**：`loader_read_file_inplace()` 原地读 `\boot\anim.tar`（枚举所有启动卷，单次 Read 到 0x2000000 临时缓冲，与 kernel/initramfs 顺序复用无冲突）→ USTAR tar 顺序遍历（512B 头 + 八进制尺寸 + typeflag '0' + .jpg 名校验，帧名字典序=播放序，无索引开销）→ 每帧 jpeg_decode → 居中 blit GOP（帧 1024×576 居中于 1024×768，offx=(fbw-w)/2）→ 逐像素 YCbCr→RGB（BT.601 Q12 整型）+ 最近邻上采样 + BGR 字节序适配 → `gBS->Stall(30000µs)` ~30fps 节拍。采样平面静态 BSS 预留（Y 576KB + Cb/Cr 各 144KB）。
- [x] **boot_main.c 删三块共 1325 行**（PowerShell 按行操作 + 13 锚点验证）：旧 boot_animation 文字缩放动画（538-627）、shell 全家桶 str_eq/path_*/draw_prompt/cmd_* ×17 个命令（1016-1835）、BOOT_SPLASH 倒计时块（1883-1903）、kmain 菜单循环（2455-2856）。text_mode 回退保留（GOP 不可用固件）。kmain 尾部：`anim_play(g_fb,...)` → `boot_kernel_action()` → `text_mode_path:`。
- [x] **build_all.py 发布/开发版开关**：`--release` 打包动画（`pack_anim_tar()` USTAR 113 帧 5.15MB 上传），远程 STEP 3 `if [ -f anim.tar ]` 条件 mcopy 进 efi.img /boot/；**开发版 python 侧主动删远程残留 anim.tar**（零代码 if：bootloader 打不开文件即秒过）。开发版 55.98MB / 发布版 61.13MB。
- [x] **验收**：
  - **解码器**：远程 gcc -O2 宿主编译跑 3 帧（首/中/尾）→ PIL 对拍 **PSNR 53.9/44.0/55.5 dB**（44dB 最复杂帧，差异全来自最近邻 vs libjpeg fancy 上采样合法差别）+ 目视无马赛克/鬼影/色块；`parse_dht vals 误 const` 编译错误现场抓获修复。
  - **开发版**：VMware PASS——`[rf] Open '\boot\anim.tar' st=NOT_FOUND` ×2（两卷路径都试）→ `[anim] no anim.tar (dev build), skip` → 秒进内核，全链路零异常。
  - **发布版**：VMware PASS——`[anim] anim.tar: 5150720 B` → **`[anim] done: 113 frames`（零 err）** → `Boot: loading NDNUTO kernel...` 播完才加载 → 内核全链路照常（M1+桌面739+FAT16）。
  - **用户目视**：VMware GUI 播放验收（动画 6-10 秒后进桌面）。

**踩坑记录（8.22）**：
1. **mingw 栈探测 `___chkstk_ms`**：>4KB 局部结构体（jd_t 约 4.2KB）触发 mingw 栈探测符号，bootloader `-nostdlib` 无 libgcc → 链接失败。**修复：大状态结构全局 static 化（单线程单帧无重入）+ 编译全体加 `-mno-stack-arg-probe` 双保险**。
2. **STEP 0 清理坑**：`rm -f anim.tar` 放在远程构建脚本 STEP 0 会把刚上传的动画删掉（脚本在上传后执行）——**资源生命周期由 python 侧按构建模式管理**，远程脚本只做存在性判断。
3. **build_all.py 函数内 `import subprocess, sys`（原有雷）**：函数内 import 把 sys 局部化，在其前引用 sys.argv 即 UnboundLocalError——函数内局部大状态 + 延迟 import 是 Python 作用域陷阱，统一移到文件顶。
4. **JPEG 素材先探格式再写解码器**：`compress_start1.py` 产物全部 SOF0 baseline + 420 + 8bit——解码器范围一次锁定（不需要 progressive/算术/灰度），省掉 3 倍工作量。

### 阶段 8.21 — virtio-gpu 第五批：硬件光标（cursorq + UPDATE/MOVE_CURSOR）+ 新版 .jui 配套适配 + UI 编辑器拖拽修复（✅ 2026-10-13）
**状态**：远程构建 PASS + VMware 回归 PASS（软件光标路径零变化）+ QEMU 串口验证据光标链路全绿（cursorq size=16/notify_off=1、双 64×64 B8G8R8A8 资源、UPDATE_CURSOR 首发）、GTK 窗口目视验收。virtio-gpu 五批计划全部完成。
**⏸ 2026-10-13 GPU 线暂停归档**：代码全部保留在生产树（VMware/GOP 路径零影响，构建照常），仅停用 QEMU 验收腿——GTK 前端非整数缩放的鼠标抓取换算 bug（指针弹飞/挂角，用户实报；guest 侧 IRQ12 链路已实测畅通排除嫌疑）。完整问题清单/已试方案/恢复指引见 **`docs/GPU-VIRTIO.md`**。

- [x] **virtqueue 参数化重构** `struct vg_queue`（num/desc/avail/used/avail_idx/last_used/notify_off/ok）+ ctrl/cur 两实例；`vg_setup_queue(q,qidx)`/`vg_xfer_q(q,qidx,…)` 全部改结构体参数，`vg_xfer` 降为 controlq 快揷宏 —— 后续 virtio 块/网卡可直接复用。
- [x] **cursorq 配置**（÷4.1.5.1 与 controlq 同法，须在 DRIVER_OK 前）：QEMU 实测 size=**16**（ctrl 是 64）、notify_off=1（mult=0 时共基址 / mult≠0 时按规范公式 off×mult，两种都自动正确）。
- [x] **光标命令权威结构（Linux UAPI include/uapi/linux/virtio_gpu.h 逐字段交叉验证）**：UPDATE(0x0300)/MOVE(0x0301) **共用 56B 结构** `{hdr24 + pos{scanout_id,x,y,pad}16 + resource_id + hot_x + hot_y + pad}` —— scanout_id 在 **pos** 里（不在 hdr.ctx_id）；**cursor 命令无响应**（fire-and-forget）。
- [x] **fire-and-forget 发送 `vg_cursor_send()`**：单 out desc（无 NEXT/WRITE）+ 非阻塞收割旧 used 条目 + in-flight 上限保护（满则丢弃本条 —— 光标丢帧无害，下轮 poll 自然补上；防 avail 环写穿）。
- [x] **双光标资源**：arrow(res2)/nwse(res3) 各 64×64 **B8G8R8A8(格式1, 带 alpha)**；QEMU 强制 64×64。形状与软件光标同源（8 方向黑描边 + 白主体，其余 alpha=0），像素页映射在渲染窗口尾部（fb 768 页之后）+ CREATE_2D/ATTACH(4 entries)/TRANSFER 全走 controlq。内核直接画 ARGB 画布（u32 = A<<24|R<<16|G<<8|B）。
- [x] **wm.c 零侵入分支**：`hw_cur = virtio_gpu_hw_cursor_active()` —— 激活时双路径四调用点跳过软件 save/restore/draw，改发 `virtio_gpu_cursor_update(mx,my,grip)`（位置/形状去重：同形 MOVE / 形变 UPDATE带资源+热点）；**VMware/GOP 恒 0 ⇒ 与原逻辑逐行为一致，零变化**（VMware 回归实锤）。热点 (0,0) = 位图左上角 = 屏幕坐标语义一致。硬件光标性能红利：纯移动帧 0 次 TRANSFER、免软件三步直写。
- [x] **验收**：VMware PASS（零变化）；QEMU 串口 `队列 1 已配置 desc@7000 avail@8000 used@9000 notify_off=1` + `光标资源就绪 arrow res2/nwse res3` + `硬件光标已启用 (首次 512,384)`，276 行零异常；桌面 739 节点照常。

**顺手适配：新版 .jui（2026-10-09 用户重导出）与配套 .jky 失配修复**：
- 背景：用户 10-09 在 JUI 编辑器重设计并重新导出 4 个 .jui（FM/记事本/任务管理器/设置），但 .jky 停在 10-04 → 构建宿主自测拦下（`变量『路径标签』不是控件句柄`）。用户拍板「按新界面改 .jky」。
- FM 17 处（路径标签 1 + 状态标签 16）：删显示行，操作逻辑全保留；「共 N 项」改串口丢出；启动失败提示补串口。
- 记事本 6 处（状态栏）：保存结果 if 块删（丢出已有）；打开逻辑改写为「长度>0 且非失败才载入」等价嵌套（避免空分支）；清空提示删。
- 设置 1 处（关于四）：改为串口丢出运行进程数（新界面无此控件）。
- 词法检查全过（块深度 0）+ 构建自测+ .qbc 编译 9/9 全过（FM.jky 15323→14299B）。

**两个新发现的 .jui 工具链问题（8.21 处理）**：
1. **UI 编辑器拖拽锚点 bug 已修**：八个缩放手柄全走「改宽高」（右下角语义），拖左上/右上/左下角时视觉上是右下角在动（用户实报）；改 `startDrag(ev,i,resize,hidx)` 按 hx/hy 分边：hx=0 拖左边 x 跟随宽反向、最小 8px 时对齐对侧边，边中柄只动一条。
2. **编辑器丢 layer 字段（数据已修，编辑器功能待做）**：编辑器不识别 .jui 的 `layer=` 字段——载入时丢弃、导出不写；用户 10-09 从编辑器导出的设置界面.jui 三个板块层全部丢失（设置 app 靠 创建图层 按层加载，layer 丢失 = 板块切换拿到空层）。**数据修复（2026-10-13）**：解码新版 .jui（jui_dump.py）→ 按控件名语义分组（外观导航/关于导航→导航；小中大特大按钮+现字号标签→外观；关于一/二/三/五→关于）→ 重写 tools/ui/设置界面.juit（保留用户新版布局：关于一移右上、删字号提示/关于四）→ make_jui.py 编译（826B→969B，回读校验 OK）。**编辑器层功能（待做）**：每控件 layer 下拉 + 图层显隐对准 + 导出 layer= 字段；现状编辑器一次只能编辑一个 .jui、全部控件平铺无层概念（用户问「新建图层会存两个 .jui 吗」——不会，当前不支持；补图层的正确形态是单文件内 layer 字段，qithon 端 创建图层 已支持按层加载）。

### 阶段 8.20 — virtio-gpu 第四批：fb 双路径集成 + 渲染接管（✅ 2026-10-06 双腿验收）
**状态**：远程构建 PASS + VMware 回归 PASS（GOP 路径零变化）+ QEMU 串口/视觉双验收（screendump：virtio console = 完整 NDNUTO 桌面）。**NDNUTO 在 QEMU 上内核/桌面渲染完全脱离 GOP，经 virtio 2D 资源管线上屏；wm.c 零改动。**

- [x] **virtio_gpu_init_render()**（替代第三批四象限实验）：768 页 pmm 分散分配（1024×768×4=3MB，与内核 offscreen 双缓冲同尺寸，fb_flip 直拷 offscreen→窗口）→ CREATE_2D(id=1, 1024×768 B8G8R8X8) → ATTACH_BACKING(768 scatter entries) → SET_SCANOUT(scanout0←res1；**QEMU 窗口随 rect 从 1280×800 缩到 1024×768**) → 窗口填桌面底色 → 首帧 TRANSFER+FLUSH → fb 接管 + present 钩子注册。
- [x] **高半区渲染窗口 0xFFFFFFFF40000000**（PML4[511]→PDPT[509]）：768 分散物理页逐页 `vmm_map_page(read_cr3(),…)`，walk 自动新建 PD/PT——与内核区 PDPT[510] 2MB 大页链天然隔开（大页条目绝不能被 walk 当表指针）。内核 PML4[511] 被 `vmm_alloc_user_pml4` 复用 → **用户 CR3 下 syscall 画窗口同样可见**（qithon GUI 全链路零改动）。scatter entry 用真物理页 `g_vgfb_pages[i]`，与窗口虚拟地址无关。
- [x] **fb.c present 钩子 + 直写脏盒**（无钩子时全短路，GOP/VMware 路径行为零变化）：
  - `fb_switch_to_virtio()`：g_fb→窗口；fmt=1（B8G8R8X8 字节序 [B][G][R][X] 与 GOP BGRResv8Bit 同序，pack_rgb 复用）；1024×768≤offscreen → fb_can_flip=1；fb_phys/span 清零（proc.c 用户态映射守卫自动跳过弃用的 GOP fb）。
  - 直写类绘制（put_pixel/clear/draw_rect/restore_rect 在 target==0 时）累积**脏盒**；**fb_flip 尾部全屏 present**（wm dirty 帧：offscreen 重绘→flip→TRANSFER+FLUSH）；**光标绘制尾部 present 脏盒**（wm 纯移动帧不走 flip，只 save/restore+画箭头——光标直写完即上屏，TRANSFER 只送 ~34×34 脏盒不送整屏）。
  - `fb_present()` 显式上屏点：main.c 启动桌面后、proc.c kernel_suicide 红屏横幅后（顺手补，virtio 下死亡横幅也可见）。
  - TRANSFER_TO_HOST_2D 的 offset = y×4096+x×4（backing 线性偏移，scatter 页由设备侧展开）。
- [x] **main.c 探测提前**：svga_probe + virtio_gpu_probe 移到 wm_init/首绘之前——virtio 成功时接管 fb，桌面首绘直接画进 virtio 窗口；`wm_draw_desktop()` 后加 `fb_present()`。
- [x] **验收**：VMware 回归 PASS（`[vgpu] 未发现` 干净跳过）；QEMU 三次独立完整启动串口 272 行逐字一致、15 行验收链全过、**零异常**；**screendump 视觉验收**：virtio console = 完整 NDNUTO 桌面（7 应用图标中文标注 + 任务栏 NDNUTO 蓝标 + 计时 **00:00:38** + 中央白色箭头光标，无花屏无乱码）——**时钟走秒 = g_dirty→重绘→flip→TRANSFER+FLUSH 每秒循环连跑 38 秒稳定**；stdvga console = 引导日志定格（接管后不再画 GOP fb，符合预期）。
- [x] **test_qemu.py 判定升级**：PASS 条件加 `渲染接管完成`；QEMU 启动参数改纯 ASCII 相对路径（见踩坑 1）。
- [x] **硬件光标（8.21 完成）**：cursorq + 64×64 双资源 + UPDATE/MOVE_CURSOR + wm 零侵入分支，见 8.21 节。

**踩坑记录（8.20）**：
1. **QEMU(Windows) 文件参数必须纯 ASCII**：pflash/serial 路径含中文（`E:\我自制的软件。\…`）时，QEMU 把 Unicode 路径转 UTF-8 字节后交给 ANSI(GBK) 文件 API → 路径乱码（`我自制的软件。`→`鎴戣嚜鍒剁殑杞欢銆?`）→ "Could not open: 系统找不到指定的路径" → **QEMU 秒退且串口文件不生成**（极易误判为"QEMU 没起来/ISO 被锁"）。修复：QEMU 所有文件参数用相对 ASCII 路径（cwd=项目根或 .temp，`.temp/xxx` 即可；ISO/OVMF 路径本来就 ASCII）；test_qemu.py 已改 `file:qemu_serial.log`+`qemu_vars.fd`（Popen cwd=.temp）。
2. **multiedit 大段替换"报成功但只吃了一半"再现**：替换 virtio_gpu_2d_test 旧函数体后残留 78 行孤儿代码（旧步骤 1 printk 起到旧结尾），靠 grep `p[poff]|四象限|4MB DMA` 抓回删除，避免一轮构建浪费。**大段替换后必 grep 验证两头：新代码在 + 旧标识符没了。**
3. **长跑工具调用被中断会留孤儿 QEMU**（Popen 子进程存活且握着串口文件 → 下次 test_qemu.py `os.remove` 报 WinError 32）：启动前先查残留 `qemu-system-x86_64` 进程；串口文件被锁 = 有孤儿在跑，先读它的串口（往往已是完整启动材料）再杀。

**下一步（用户规划）——开机动画**：GRND 老启动画面整个删除，113 帧 JPG（4.8MB，`start ico\start1_压缩`）新动画直接替代，**播完才开机**；发布版全播、开发版不打包秒进（build_all.py 开关控制 initramfs/ISO 是否含动画文件，bootloader 找不到即跳过，零代码 if）；bootloader 需写 baseline JPEG 解码器（可先宿主机 mingw 编译验证再进 bootloader）。

### 阶段 8.19 — virtio-gpu 第一批：QEMU 环境 + 设备探测 + pmm 页0 真 bug 修复（✅ 2026-10-06）
**背景**：8.18 确认 SVGA II 此路不通后转 virtio-gpu。装 QEMU 11.0.92 于 `E:\qemu`（OVMF 固件 `share/edk2-x86_64-code.fd`），4 批计划：①探测 ②virtqueue ③2D 管线 ④fb 集成+光标。**①②③④已全部完成（2026-10-06），第四批渲染接管后 virtio console 显示完整 NDNUTO 桌面（软件光标随帧），硬件光标后置。**

- [x] **NDNUTO ISO 在 QEMU/OVMF 完整启动**（现有 UEFI bootloader/GOP 零改动跑通；GOP 来自 QEMU 默认 stdvga 1234:1111 的 BAR@0x80000000；`-machine q35` 无传统 IDE 只有 AHCI，用 `-machine pc`（PIIX3 IDE 被现有驱动认出）。
- [x] **顺手修真 bug：pmm 物理页 0 分配**——OVMF 把物理页 0 (0x0-0xFFF) 标为 EfiConventionalMemory，`pmm_alloc_frame()` 第一帧返回 0x0，调用方（`vmm_alloc_user_pml4` 等）把 0 当失败 → **QEMU 上桌面进程永远静默失败起不来**（VMware 固件页 0 是保留从未触发，藏了 8 个阶段的雷）。修复：`pmm.c` 统计前 `bm_set(0)` 永久保留页 0（页 0 是实模式 IVT 区本就不该分配）。定位手段：proc_create 三个静默 return -1 点加 DBG 打印一轮锁定。VMware 回归零影响（PML4 仍 0x2000），QEMU 桌面完整跑通（.qbc 739 节点 23 函数与 VMware 一致）。
- [x] **virtio-gpu 探测驱动** `kernel/drivers/virtio_gpu.c/h`（~250 行）：PCI 全扫找 1AF4:1050（不用 pci_find_class：它只回第一个 display 设备会被 stdvga 抢先）→ CMD 使能 → BAR 解析（**64-bit BAR 拼接**：QEMU modern caps 在 BAR4 64-bit prefetchable @ **0xC000000000 = 768GB**）→ capability 链遍历（common/notify/ISR/device 全解析，cfg_type 1-5）→ **超出 4GB 的 MMIO 动态补映射**（`vmm_map_page` 逐页身份映射到内核 CR3，否则访问 768GB 必 #PF）→ §3.1 八步初始化走到 FEATURES_OK（只协商 VIRTIO_F_VERSION_1）→ 读 GPU device config。
- [x] **build_all.py 清单**加 virtio_gpu.c/h（上传 + 远程编译两处）。
- [x] **QEMU 实测 PASS**：串口 `[vgpu] host features: 30000002 00000101`（EDID=1、VERSION_1=1、VIRGL=0、RING_RESET）+ `feature 协商完成 (status=0B)`（ACK|DRIVER|FEATURES_OK）+ `num_scanouts=1 num_capsets=0` + `[vgpu] 探测成功`，桌面照常跑零副作用。**VMware 回归 PASS**：`[vgpu] 未发现 virtio-gpu` 干净跳过。
- [x] **test_qemu.py 测试腿**：`scripts/test_qemu.py`（与 test_vm.py 并列；pc 机型 + virtio-gpu + -serial file UTF-8 判定；TCG 模式等 55 秒；--show 开窗口；--iso/--wait 可配）。

**关键发现**：
1. **QEMU pc 机型 64-bit PCI 窗口在 0xC000000000**（BAR4 raw=0x0000000C → bit2:1=10 是 64-bit BAR 标志，BAR4+BAR5 拼基址）。内核页表只身份映射 0-4GB，设备驱动必须对超界 MMIO 动态补映射——`map_mmio_range()` 通用方案已就位（后续 virtio 块/网设备同样适用）。
2. **printk 的 %x 只打 32 位**，64 位地址拆 `%08x_%08x` 高低打印。
3. virtio-gpu-pci 与 stdvga 并存时 stdvga 先被 OVMF GOP 用（0x80000000），virtio-gpu-pci 是纯 modern 设备无 VGA 兼容（要 VGA 兼容用 virtio-vga 设备）。
4. OVMF 与 VMware UEFI 对物理页 0 的内存类型标注不同——**平台差异暴露隐含假设**，pmm 修复是普适的（任何"地址 0 当失败"的分配器都有这个坑）。

**后续（第二批）**：split virtqueue 基础设施（desc/avail/used 三区 + 提交/收割 + mfence 屏障）+ 发第一条命令 GET_DISPLAY_INFO（响应 OK_DISPLAY_INFO 0x1101 读出 scanout 分辨率）。规范细节已提取存档（结构体/命令码/初始化序列全表见 virtio 1.3 §2.7/§5.7）。

**第二批（8.19-②，✅ 2026-10-06）— split virtqueue + 第一条命令收发**：
- [x] `vg_setup_queue()`：queue_select=0 → QEMU 给 size=64 → pmm 分配三区（desc@0x4000 1KB / avail@0x5000 / used@0x6000，物理页身份映射直访问）→ 写 common_cfg queue_desc/driver/device → queue_enable=1；notify_off 读回存好
- [x] `vg_xfer()` 同步收发（无中断轮询驱动）：desc[0]=命令(NEXT) desc[1]=响应(WRITE) → avail 写链头 → mfence → idx 推进 → mfence → notify（16 位队列号写 notify 地址，QEMU mult=0 时共用基址）→ 自旋等 used idx 前进（上限 1 亿防死锁）
- [x] `kvirt_to_phys()`：BSS 高半区地址 → 物理地址（DMA 用），desc.addr 全走它
- [x] **DRIVER_OK (status=0x0F)**：完整 8 步初始化序列收官
- [x] `virtio_gpu_get_display_info()`：GET_DISPLAY_INFO (0x0100) → 响应 OK_DISPLAY_INFO (0x1101) → **QEMU 报 scanout0=1280×800 enabled=1**——第一条命令完整往返成功
- [x] VM 实测：QEMU 全链路 PASS + 桌面零副作用；VMware 回归"未发现"跳过 PASS

**第三批（8.19-③，✅ 2026-10-06 screendump 视觉验收）— 2D 资源管线**：
- [x] `virtio_gpu_2d_test()` 全管线：**RESOURCE_CREATE_2D**(0x0101, id=1, 1280×800 B8G8R8X8_UNORM=2) → **ATTACH_BACKING**(0x0106, 1000 个 scatter entry 每页一绑定——pmm 分散物理页无需连续) → 写全屏四象限（B8G8R8X8 字节序 [B][G][R][X]，红=0x00FF0000，与 GOP fmt=1 同序）→ **TRANSFER_TO_HOST_2D**(0x0105, 4MB DMA) → **SET_SCANOUT**(0x0103, 从 VGA 兼容切原生 virtio 模式) → **RESOURCE_FLUSH**(0x0104)
- [x] ATTACH 命令缓冲 16KB 静态 BSS（hdr24+res4+nr4+1000×16B entries），单 desc 大块下发
- [x] **视觉验收方法：QEMU HMP monitor `-monitor telnet:4444` + `screendump 文件.ppm 设备id`**——多显卡时逐设备截屏自验（用户看 GTK 窗口只看到第一个 console 的桌面，第二块卡输出在 View 菜单另一页）。screendump 结果：virtio-gpu console = **完美四象限**（纯红/纯绿/纯蓝/纯黄），stdvga console = NDNUTO 桌面（7 应用图标+任务栏+鼠标）。**NDNUTO 第一次通过 virtio 协议把像素送上屏幕（非 GOP 直写）。**
- [x] VM 实测：六条命令全响应 OK_NODATA 无超时；VMware 回归 PASS

**第四批（8.20，✅ 2026-10-06 screendump 视觉验收）— fb.c 双路径渲染接管（virtio-gpu 模式）**：
- [x] **virtio_gpu.c `virtio_gpu_init_render()`**（替代 8.19-③ 的四象限实验，`virtio_gpu_2d_test` 已移除）：768 页分散分配（1024×768×4B，与内核 offscreen 双缓冲同尺寸）→ CREATE_2D(id=1, 1024×768, B8G8R8X8) → ATTACH_BACKING(768 scatter) → **高半区窗口映射 0xFFFFFFFF40000000**（PML4[511]→PDPT[509] 全新表链，vmm walk 自动新建 PD/PT；与内核区 PDPT[510] 2MB 大页链隔开互不干扰；PML4[511] 被 vmm_alloc_user_pml4 复用 → 用户 CR3 下 syscall 画窗口同样可见）→ SET_SCANOUT（QEMU 窗口随之缩到 1024×768）→ 窗口填桌面底色 + 首帧 TRANSFER+FLUSH → `fb_switch_to_virtio()` + `fb_set_present_hook(vg_present_rect)`
- [x] **fb.c 呈现钩子 + 直写脏盒**：`fb_set_present_hook(fn)` 注册驱动上屏函数；直写类绘制（光标 save/restore/draw、启动桌面、红屏横幅）经 `fb_dirty()` 累积脏盒；**fb_flip 尾部全屏上屏**（dirty 帧路径）+ **光标绘制尾部脏盒上屏**（纯移动帧唯一上屏点）+ `fb_present()`（一次性直绘后调用）。**wm.c 零改动**：GOP 路径（VMware 无钩子）行为零变化，virtio 路径 flip/光标自动上屏
- [x] **fb.c `fb_switch_to_virtio()`**：g_fb → 窗口、1024×768、fmt=1（B8G8R8X8 与 BGRResv8Bit 字节序同序，pack_rgb 复用）、can_flip=1（双缓冲启用）、fb_phys/span 清零（用户 PML4 不再映射旧 GOP fb）
- [x] **`vg_present_rect()`**：TRANSFER_TO_HOST_2D（offset=y*4096+x*4 backing 线性偏移）+ RESOURCE_FLUSH，支持局部矩形（纯移动帧只传光标小盒）
- [x] **main.c**：svga/virtio 探测提前到 wm_init 之前（virtio 接管后桌面首绘直接画进窗口）+ wm_draw_desktop 后 `fb_present()`；**proc.c kernel_suicide**：红屏横幅画完 `fb_present()`（virtio 下死亡画面也真上屏）
- [x] **test_qemu.py 判定升级**：PASS = M1 bootstrap + qbc 装载 + vgpu 探测 + **渲染接管完成** 四项
- [x] **验收全绿**：构建 PASS（kernel.elf 386KB，宿主自测 8 项全过）；**VMware 回归 PASS**（`[vgpu] 未发现` 干净跳过，GOP 路径零变化）；**QEMU 串口 272 行四项判定全过 + 零异常**；**screendump 视觉验收：virtio console = 完整 NDNUTO 桌面**（7 应用图标中文标注清晰 + 底部任务栏 NDNUTO 标 + 运行时钟 + 中央白色箭头光标，无花屏无乱码——**任务栏时钟走到 00:00:38 = 38 轮 g_dirty→fb_flip→TRANSFER+FLUSH 连续稳定**），stdvga console = bootloader 日志定格（GOP 帧缓冲接管后弃用，预期行为）

**关键坑（8.20）**：
1. **QEMU(Windows) 中文路径乱码**——QEMU 把命令行文件参数交给 ANSI(GBK) 文件 API：`E:\我自制的软件。\ndnuto\...` 变 `E:\鎴戣嚜鍒剁殑...`（UTF-8 字节当 GBK 解）→ 文件明明存在却打不开 → QEMU 秒退（serial 未生成）。**修复：QEMU 的所有文件参数必须纯 ASCII**（相对路径 + 继承项目根 cwd；中文 cwd 下 ASCII 相对名由系统按 Unicode cwd 正确解析，实测可用）。test_qemu.py 已改（vars/serial 相对化，Popen cwd=.temp）；手动/后台 QEMU 同理。
2. **multiedit 大块替换残留**——替换 `virtio_gpu_2d_test` 时旧函数体残尾留下（孤儿 `}` + 78 行死代码），靠 grep 复扫旧代码特征串（`p[poff]`/`四象限`）抓回。**教训升级：大段替换后必须 grep 旧代码特征确认删干净，"编辑成功"≠"替换完整"。**
3. **光标不上屏的隐蔽设计问题**——wm 纯移动帧只直写 fb 不 flip，只在 flip 尾挂上屏会让光标像素永远停在窗口里不显示；直写脏盒 + 光标绘制尾部上屏才闭环（fb.c 自洽，wm 零感知）。

**待做**：cursorq(队列1) + UPDATE_CURSOR(0x0300)/MOVE_CURSOR(0x0301) 硬件光标（64×64 资源，wm 跳过软件 save/restore/draw）；present 性能优化（拖动帧 flip+光标两次上屏合并到 poll 尾单次）。**之后按用户规划做开机动画**：113 帧 JPG（4.8MB，`start ico\start1_压缩`）进 initramfs，**GRND bootloader 老启动界面（画 UI+3 秒倒计时）整个删除，新动画直接替代，播完才进内核**；bootloader 实现 baseline JPEG 解码 + GOP 逐帧 BitBlit 播放；build_all.py 加发布/开发版开关（开发版不打动画秒进，发布版全播——找不到动画文件即跳过，零代码 if），用户点名"发布版和开发版必须不一样，不然浪费时间"。

### 阶段 8.18 — GPU SVGA S2+S3：使能 SVGA 模式 + VRAM 全屏测试图（✅ 2026-10-05 验收通过）
**状态**：远程构建 PASS + VM 实测 PASS + 用户目视验收通过（屏幕四象限色块确认 SVGA 接管显示）。GPU 4 批计划的第一批，打通 SVGA 显示链路。**核心结论：BAR1(0xF0000000) 是 SVGA 显示区（与 GOP 帧缓冲同地址），CPU 直写即可显示，不需要重新设模式、不需要 FIFO/UPDATE 命令。**

- [x] **S1 探测**（8.7 已完成）：PCI 找 SVGA II → 读 BAR0/BAR1/BAR2 → 读 ID=0x90000002 → CAPS=0x1000(只有 GMR) → FIFO=16320KB → FB_START=0xFB800000 → FIFO_START=0x40000
- [x] **S2 使能 SVGA 模式** `svga_enable(w,h,bpp)`：实现完整（设 WIDTH/HEIGHT/BPP + FIFO 初始化 + ENABLE=1），但**实测发现不需要调用**——UEFI 早就设好了 ENABLE=1 1024x768 32bpp，重新设反而导致设备重置花屏。`svga_enable` 保留备用（实体机/未使能环境可能需要）。
- [x] **S3 VRAM 全屏测试图** `svga_fb_test()`：往 **BAR1(0xF0000000)** 写全屏四象限色块（左上红/右上绿/左下蓝/右下黄）。VM 用户目视验收：**屏幕出现四象限色块**，确认 BAR1 是 SVGA 显示区。
- [x] **FIFO 初始化** `svga_fifo_init()`：映射 FIFO 内存(0xFB840000) + 写 NEXT=0。实现完整但**实测 UPDATE 命令未被设备消费**（FIFO_STOP 一直 0）——可能需要额外初始化步骤或命令格式不同；S4 RECT_FILL 实测时再查。
- [x] **用户目视验收**：死循环版（停住不让桌面覆盖）→ 屏幕四象限色块确认 BAR1 显示链路通。验收后去掉死循环，恢复正常桌面流程。

**关键发现**（影响后续 S4-S8）：
1. **BAR1(0xF0000000) = SVGA 显示区 = GOP 帧缓冲同地址** —— SVGA 模式下 CPU 直写 BAR1 就能显示，和 GOP 路径完全一样。BAR2(0xFB800000)/FB_START 是 GMR/命令区，不是显示区。**这意味着 fb.c 双路径集成(S8)很简单：g_fb 已经是 BAR1，SVGA 模式下继续写 g_fb 即可，不需要改 fb.c 显示路径。**
2. **不需要重新设模式** —— UEFI ExitBootServices 前 SVGA ENABLE 已=1、模式已 1024x768 32bpp。`svga_enable` 重新写 WIDTH/HEIGHT/BPP 导致设备重置 → 花屏。**教训：探测到寄存器已是正确值时不要重写"以防万一"，设备状态可能被重置。**
3. **像素格式 0xRRGGBB 直存** —— 写 0xFF0000 读回 0x00FF0000 一致，与 GOP 的 BGR(fmt=1) 不同。但 BAR1 = GOP 帧缓冲 = 同一块内存，GOP fmt=1(BGR) 和 SVGA 直存 0xRRGGBB 矛盾？实际是 GOP 的 PixelFormat=1 表示字节序 BGR，但 SVGA 模式下设备以 RGB 解读同一块内存——S8 集成时需确认哪种解读生效（实测四象限颜色对了 = 当前按 RGB 直存正确）。
4. **FIFO 命令未消费**（UPDATE stop=0 不动）—— 可能原因：①FIFO 需要额外初始化（如 FIFO_RESERVED/GMR 配置）②VMware 此版本不支持 UPDATE 命令（CAPS 只有 GMR）③命令格式/偏移不对。S4 RECT_FILL 实测时定位。
5. **FIFO 不是显示前提** —— BAR1 直写就显示，FIFO 是加速命令队列（RECT_FILL/COPY 硬件 blit），S4/S5 才需要。即使 FIFO 不工作，CPU 直写 BAR1 也能正常显示（和 GOP 软渲染等价）。

**下一步 S4+S5 方向调整**：
- 原 S4 = FIFO + RECT_FILL 全屏填色；S5 = RECT_COPY 区域拷贝
- **S4 三组实验最终结论（2026-10-05）：此 VMware Workstation 版本的 SVGA II 不处理传统 FIFO 命令**：
  1. FIFO 基址 FB_START(BAR2)+offset(0xFB840000)：写入不花屏（不在显示区）但 **STOP=0 不动**（设备不消费命令）
  2. FIFO 基址 BAR1+offset(0xF0040000)：**写入花屏**（FIFO 在显示区 256KB 处，显示区前 3MB，重叠确认写入生效）但 **STOP=0 不动**——命令确实进了内存，设备就是不处理
  3. VMX 硬件版本 22→19：CAPS 一样 0x1000，能力位由 Workstation 软件版本决定非 VMX 版本
- **根因**：VMX 配置显示 sm5/gl43/sm41（Shader Model 5.0/OpenGL 4.3），此版本 SVGA II 走 **SVGA3D 命令集**（3D 着色器做 2D 操作，Linux vmwgfx 同款路径），传统 2D FIFO 命令（UPDATE/RECT_FILL/RECT_COPY）已废弃，只保留 GMR 位。
- **S4/S5（传统 2D FIFO 加速）在此环境不可行**。GMR blit 命令也走 FIFO，同样不可用。
- **最终格局**：SVGA 模式 = CPU 直写 BAR1(0xF0000000) = 与 GOP 软渲染完全等价。GPU 2D 加速在此 VMware 版本无收益，但显示链路本身验证通过（BAR1 直写显示正常）。
- **后续可选**：①SVGA3D 路径（工程量×3：3D 上下文+着色器，不推荐自研内核做）②换旧版 VMware Workstation（12/14 可能支持传统 2D FIFO，需用户侧安装验证）③软件渲染优化（SIMD/脏区域，比 GPU 更实际）④GPU 暂停。

**顺手修的 8.16 遗留 bug**：
- **记事本界面.jui 过时版本**：`tools/ui/记事本界面.juit`（8.16 源，三按钮：保存按钮/打开按钮/擦除按钮 + 编辑区 + 状态栏）与 `initramfs/apps/记事本界面.jui`（实际产物，旧版：853×664 单"文件"按钮 + image 控件）**不匹配** —— 8.16 编译时未覆盖到 initramfs 的 .jui。记事本.jky 绑定 `保存按钮` 等 id 在旧 .jui 不存在 → 宿主自测报"未定义的变量『保存按钮』"。修复：`make_jui.py 记事本界面.juit 记事本界面.jui` 重新编译覆盖，回读校验 OK，自测通过。**教训**：JUI 化后必须确认 initramfs/.jui 是最新编译产物。

### 阶段 8.17 — JUI 编辑器手柄可见 + 窗口可拉伸属性 + 缩放双向箭头光标（✅ 2026-10-04）
**状态**：远程构建 PASS + VM 实测 PASS + 设置图层仿真全通（resizable=0 生效）。用户两条需求："编辑器控件可以自己用鼠标拉（每次输数字麻烦死）"+"窗口可以设置是否能拉动，不能拉的没最大化键、边边不变双向箭头"。

- [x] **JUI 编辑器拖拽手柄修好**（根因）：`tools/ui-editor.html` 的 startDrag + 8 手柄（四角+四边中点）代码**本来就在**，但 `.handle` **没有 CSS 定义** —— 手柄 div 是 0×0 的透明块，看不见点不着，所以只能每次在属性面板输 x/y/w/h 数字。补 `.handle` 样式（9×9 白底蓝边方块 + hover 反色），手柄的 cursor 已在 JS 里按方位设好（nwse/ns/nesw/ew）。顺手修了 scroll 控件 className 链漏掉 `.scrl`（落到 `.img`）的 bug。
- [x] **窗口可拉伸属性**（WM + qithon + .jui 三层）：
  - **WM**：`wm_window_t` 加 `resizable`（默认 1）；`wm_create_window` 初始化 1；`wm_set_resizable` setter（禁拉时已最大化的窗口自动还原）；缩放命中分支 + `wm_maximize` 加 `!resizable` 守卫；三键绘制/命中：`btn_min_x` 按 resizable 变（不可拉时最小化键贴右、无最大化键），绘制循环 `nbtn = resizable ? 3 : 2` 跳过最大化键；右键系统菜单 `sysmenu_n(w) = resizable ? 3 : 2`、`sysmenu_label/pick` 不可拉时项序变（0=最小化 1=关闭，无"最大化/还原"）；`SYSMENU_N` 宏改成函数（菜单高度/点击区随目标窗口变）。
  - **qithon**：新语法 `设置 X 的窗口拉伸等于 值`（K_WRES"的窗口拉伸等于"21B，与"的窗口大小等于"同长，KWS 表按长度降序插对位置）；`.jui` win 行 `resizable=0` 字段解析（kv 短路匹配 `kl==9`）→ `q_gui_resizable(win, r)`；SYS_win_resizable(59) + 桥 + host 桩。
  - **JUI 编辑器**：setWin 加"窗口可拉伸？"confirm 对话框；winCfg 加 resizable 字段；导出 win 行 `|resizable=0/1`；载入兼容（缺字段默认 1）。
- [x] **缩放双向箭头光标**（新光标形状）：`fb_draw_cursor_nwse` —— 18×18 两端实心三角 + 中间 2px 斜线 + 8 方向黑描边（同箭头风格）；`wm_mouse_on_grip` 判断鼠标在可拉伸窗口右下角 18×18 → `wm_sys_poll` 画光标时 `nwse` vs `arrow` 分流。不可拉伸窗口/无窗口位置仍画普通箭头。
- [x] **设置界面示范**：`设置界面.juit` win 行加 `|resizable=0`（设置窗口内容固定，不需要最大化）→ 用户打开设置应用就能看到两键标题栏 + 不可拉效果。
- [x] 词法自检 9 个 .jky 全过；check_lex.py / make_jui.py KWS 同步"的窗口拉伸等于"；设置.jky 仿真输出"窗口拉伸: win1 关"验证 .jui 字段解析生效（每次创建图层都正确重设）。

**踩坑记录**：
1. **.handle 没 CSS 是"功能存在但不可用"的经典** —— 拖拽代码 8.8 就写了，但手柄 div 没样式 = 0×0 看不见，用户根本不知道有这功能，只能输数字。"代码写了"≠"用户能用"，UI 功能要**实际点一遍**才算交付。
2. **`resizable` 是 9 字节不是 8** —— kv 提取 `kl == 8` 写错，字段永远不解析（仿真没打印"窗口拉伸"暴露了）。`title`(5)/`vmax`(4)/`resizable`(9) 字段名长度都要数对。改完仿真立刻看到"窗口拉伸: win1 关"确认生效。
3. **wm.h 字段又没落盘**（8.15 同款第 3 次）—— multiedit 报告成功但字段没进文件，靠构建错误 `has no member named 'resizable'` 抓回。**教训升级**：wm.h 用 PowerShell 按行插入最稳；edit/multiedit 对 LF+多行中文注释块匹配不稳，改完必 grep 校验。



### 阶段 8.16 — 内置应用 UI 全部 JUI 化 + make_jui 编译器（✅ 2026-10-04）
**状态**：远程构建 PASS + VM 实测 PASS + 设置图层链路仿真全通。用户："内置应用为什么还是 jky 代码硬编出来的？全部转成 jui 形式，方便我到时候改 UI"。6 个内置应用全部改造完成，UI 归 .jui、代码只管逻辑。

- [x] **tools/make_jui.py**（.jui 编译器）：纯文本 UI 描述（`tools/ui/*.juit`）→ .jui 二进制，格式与 ui-editor.html 导出**完全一致**（反解现有演示界面.jui 验证 100% 兼容）→ **生成的 .jui 可直接用 JUI 编辑器打开继续改**；`--dump` 反解、`--selftest` 自检、编译后自动回读校验；行级校验（id 必填/重复/xy 必备）+ **id/layer 名关键字前缀检查**（见踩坑 1）。
- [x] **六应用改造**（UI 静态骨架进 .jui，代码删掉全部硬编 UI 语句）：
  - **文件管理器**：返回按钮/路径标签/状态标签/滚动条静态化；动态列表从 .jui 控件下方自动堆叠（见 next_y 补丁）；重建列表 = 重新加载 + 动态枚举
  - **文件查看器**：三操作按钮横排顶部 + 路径/内容标签静态化
  - **记事本**：**完全静态化**（按钮行/编辑区/状态栏全进 .jui，代码只剩逻辑）—— UI 改起来最省事的样板
  - **终端**：标题标签静态化；10 行输出 + 输入行动态
  - **任务管理器**：列表标签 + 结束/刷新按钮静态化；进程行动态
  - **设置**：**图层模式样板**——导航层 + 外观层 + 关于层三图层共存一个 .jui，板块切换 = 清除屏幕() + 创建图层（8.14 图层语法的第一个生产用户）
  - 桌面.jky 不转（图标网格/右键菜单全动态，无静态骨架可拆）
- [x] **qithon 补丁 ×2**：
  - `q_load_ui_layer` 结束后**推进 next_y**（流式控件 button/label 的最大底边+2）—— 连接界面后动态列表才能从静态区下方开始堆叠；此前 next_y 不动（保持 0），动态控件会和静态控件重叠
  - win 行同步 `q->w/h`（动态按钮自适应满宽用 q->w，不同步则满宽按钮还是旧窗口宽 400）
- [x] **顺手修的历史 bug ×2**：`.jui` 的 `title=` 字段**自 8.8 起从未被解析**（恒显示默认"NDNUTO 应用"）—— kv 提取加 title 分支；`wm_resize` 不幂等 —— .jui win 行每次重载都重设尺寸，用户拖动窗口后一刷新就跳回居中，加同尺寸直返。
- [x] 词法自检 9 个 .jky 全过零碰撞；设置/终端/文件管理器宿主自测全链路通过（含 .jui 加载、滚动条 y=69 正确落位）。

**踩坑记录**：
1. **.jui id 会进 qithon 词法器，是标识符** —— 代码里 `绑定控件事件(id, ...)` 时 id 被词法化。本轮踩了**三个**：`结束按钮`撞`结束`、`返回按钮`撞`返回`、`清空按钮`撞`清空`（历史第 5/6/7 次关键字前缀坑），靠 check_lex 块配平异常抓出（"结束"被切走导致 结束 多于块开启）。改名 上级按钮/终止按钮/擦除按钮，且 **make_jui.py 现在编译时就拦**（内置全量关键字前缀检查）—— .jui 侧的坑从此在编译期暴露，不用等 .jky 自测。
2. **"连接界面后画动态控件"是 8.16 才有的新场景** —— 8.13/8.14 的演示应用全是纯静态 .jui，next_y 不推进从没暴露过。新场景上线前把"它依赖的老行为"逐条推演一遍（next_y/q->w/绑定去重/窗口重摆），本轮 4 个连锁补丁全是这么推出来的。
3. **工具部分应用的老问题又现**（任务管理器 multiedit 三个 edit 落了两个）—— 再次验证 8.15 立的规矩：**多 edit 后必须 grep 校验**，本轮词法自检当场抓出残留。

### 阶段 8.15 — 用户验收九连修：桌面右键/全屏三键/终端滚序/徽标开始菜单/文字光标阴影/滚动条（✅ 2026-10-04）
**状态**：远程构建 PASS（宿主机自测 8 脚本 + .qbc 全过）+ VM 实测 PASS（桌面 739 节点正常装载，25s 零异常）。用户实机验收后一口气反馈 9 个问题，本轮全部落地。

- [x] **终端输出顺序反了**（用户："按回车显示的在上边，输入的在下边，又正又反够离谱"）：`追加输出` 原来把新行塞进行一（渲染在最顶）——回车后命令回显蹦到输出区顶部、离输入行老远。反转链式赋值：新行进 行十（最底贴输入行），旧行上移滚出，Linux/Windows 终端习惯。
- [x] **桌面右键无反应 + 图标无法右键**（根因）：图标层（layer 2）是全屏窗口，右键回退先查 layer 2 再查 layer 1 —— 桌面空白/图标上的右键全被图标层**截胡**，但桌面.jky 只给壁纸窗口绑了右键事件 → 事件发给没绑定的窗口 → 无反应。修复：图标层也绑右键/空白事件（同一处理函数），函数内**反算图标网格序**（x=16+列×120, y=40+行×110, 命中区 48×74）三态分流。
- [x] **右键菜单三态分离**（用户："右键任务栏打开任务管理器，不是打开桌面的菜单"）：图标上右键 → 选中+弹"打开/属性"菜单（4 项）；任务栏右键 → 任务栏菜单（任务管理器/刷新桌面，2 项）；桌面空白右键 → 桌面菜单（打开终端/更改壁纸颜色/刷新桌面，3 项，"打开终端"从任务栏菜单挪过来）。
- [x] **全屏后无法还原/关闭**（严重）：三键命中判定被包在 `!win->maximized` 里 —— 窗口一最大化整个分支跳过，还原/最小化/关闭全失灵。设计意图只是"全屏不可拖动"，却把三键也埋了。修复：三键判定移出限制，只留拖动在 `!maximized` 内。
- [x] **任务栏 NDNUTO 徽标点不了**：原来只是画的装饰矩形，无命中判定。新增**内核开始菜单**：点击徽标开/关（`hit_taskbar` 最优先处理），左下角弹出 6 项应用列表（文件管理器/文件查看器/记事本/终端/任务管理器/设置），点项 `proc_spawn_app` 内核态安全 spawn（暂切内核 CR3 创建再切回，同 SYS_spawn 模式；进程名取脚本 basename）；徽标打开时高亮反馈；渲染在 sysmenu 之上、点外部/右键关闭。
- [x] **白色文字四周加阴影**（用户："不加个阴影看不见"）：`font_draw_text_shadow` —— 8 方向偏移画深色再原位画前景（字形 alpha 自然过渡）；桌面图标文字 + 任务栏时钟两处白字换用阴影版。
- [x] **光标加阴影**：原 fb_draw_cursor_arrow 只向 (1,1) 单方向偏移描边 —— 左上方向无边，亮背景上白箭头糊成一团。改 8 方向完整描边。
- [x] **滚动条全家桶**（用户："文件条目太多，加个滚动条"）：
  - WM：`WM_CTRL_VSCROLL` 控件（宽 16、x 自动贴窗口右缘、value/vmax 字段）+ 渲染（轨道/上下箭头块/比例滑块）+ 点击处理（上箭头 -1/下箭头 +1/滑块上方 -3/下方 +3）+ `wm_vscroll_get/set/pos` API；syscall 55/56/57/58（创建/读值/设最大/设当前值）
  - qithon：新语法 `在 窗口 里边绘制滚动条 (纵 Y, 高度 H) [绑定点击事件 F] [命名为 V]`（横坐标内核自动）+ native `取滚动值/设滚动最大/设滚动位置` + `.jui` scroll 行（vmax= 字段）+ host 桩
  - 文件管理器.jky：列表区右侧滚动条（纵 34 高 272 = 8 行按钮区），条目带滚动偏移渲染、点滚动条回调重读值重绘、进目录/返回时位置归零、重建后恢复滚动位置；状态栏提示"共 N 项，右侧滚动条浏览"
  - JUI 编辑器：工具栏加"滚动条"控件 + 画布样式 + 属性面板"最大值" + 导出 `vmax=` 字段
- [x] 词法自检：`check_lex.py` KWS 同步"里边绘制滚动条"，9 个 .jky 全过零碰撞。

**踩坑记录**：
1. **全屏三键失灵的教训**：给"最大化"加行为限制（不可拖动）时，把整个标题栏命中分支（含三键）都包进 guard —— **限制要贴着被限制的行为写**，别顺手包一大片。同类：图标层截胡右键 —— 图标层当初只是为了"图标永远在应用之上"，全屏无框+回退顺序让它在右键路由里变成第一嫌疑人。
2. **滚动方向一秒定位**：终端"新行在哪"只看渲染顺序和链式赋值方向两个点——旧行下移（新进顶）= 倒序，旧行上移（新进底）= 正序。设计"滚动缓冲"时先想清楚"哪头是屏幕底部"。
3. **编辑工具的 multiedit 在本仓库出现部分应用**（wm.h 三处只落了一处声明），且 LF 行尾文件用 edit 匹配失败 —— 修内核头文件时 **edit 后必须 grep 校验落盘**（本次靠构建错误抓回）。凡多 edit 同一文件，改完 Select-String 验一遍关键行再提交构建。

### 阶段 8.14 — 检测按钮/创建图层/清除屏幕/重新加载 四语法 + 参数页错位修复（✅ 2026-10-04）
**状态**：远程构建 PASS（宿主机自测 8 脚本 + .qbc 编译全过）+ VM 实测 PASS（25s 零异常）。用户口述四件套语法全部落地；过程中挖出并修复**参数页错位 32 页**的严重 bug（桌面曾因此全跑成 demo.jky 崩溃循环）。8.13 的构建+VM 验证本轮一并补跑通过。

- [x] **四条新语法** `apps/qithon.c`（用户口述原话 → 实现）：
  - `清除屏幕()` → `NCLRSCREEN`：清空当前窗口全部控件（换界面第一步）
  - `重新加载(路径)` → `NRELOADUI`：等价 `为 X 连接界面(路径)` 但**复用当前窗口**（窗口句柄不变，只换控件组）
  - `创建图层 变量(路径, 层名)` → `NCREATELAYER`：`.jui` 里按 `layer=` 标签筛选，只加载指定层的控件到新窗口（界面文件一存多页/多皮肤）；`q_load_ui_layer(path, win, layer)`，layer=0 走全量旧路径
  - `检测按钮 xxx 鼠标是否点击了它/鼠标是否悬停在上边 + 执行 函数()` → `NDETECT`：注册到检测规则表 `g_detects[32]`（控件按**名字**存），`NWSHOW` 事件循环**每轮求值**——悬停走内核 `SYS_ctrl_hover`(54) 查鼠标坐标在控件内；点击比对上轮 poll 的点击控件号（一次性触发后清零）；控件号每轮从变量重读，重新加载/创建图层后自动跟随新控件
- [x] **内核配套** `wm.c`：`wm_ctrl_hover`（查 WM 控件矩形含鼠标坐标，走 `SYS_ctrl_hover` 系统调用 54）；`proc.h` syscall 表 +1
- [x] **样板应用**：`演示应用.jky` 全量演示（为/创建图层/检测按钮×2/清除屏幕/重新加载 + `.jui` 分层文件）
- [x] **词法碰撞顺手修**：终端.jky 函数 `执行命令` 撞新关键字 `执行`（标识符以关键字开头 = 老坑第 N 次）→ 改名 `运行命令`；`tools/check_lex.py` KWS 表同步 8.14 七个新关键字，9 个 .jky 全过零碰撞
- [x] **USER_CODE_PAGES 128→192**（768KB）：8.13/8.14 新语法把 qithon BSS 顶爆 128 页代码区（启动即 #PF@0x480000）——`proc.h` 扩 64 页给解释器留增长空间（商店等大应用）；qithon.bin 55226B（上限 786432）
- [x] **参数页挪出代码区 + 错位修复（本轮最大坑）**：参数页从"代码区最后一页 0x47F000"（qithon BSS 一涨就踩掉参数）挪到**代码区末尾的下一页**；但落笔时 qithon.c 硬编码写成了 `0x4A0000`（160 页处），而 proc.h 宏 `USER_ARG_PAGE = 0x400000+192×4096 = 0x4C0000`（192 页处）——**两处错位 32 页**。qithon 读 0x4A0000 读到的是刚清零的空白代码页 → 首字节 0 → 误判"无参数" → 桌面/文件管理器等**全跑成 demo.jky**，桌面进程崩溃→自愈重启循环→pid 涨到 1000+ 内存耗尽 #GP。修复：qithon.c 改公式 `(0x400000ULL + 192*4096)` 并注释"proc.h 改页数必须同步"；VM 复测串口 `[qithon] .qbc 装载完成: 节点 635 个, 函数 20 个` = 桌面.qbc 正常装载（此前 demo.jky 只有 114 节点/2 函数），参数页修复实证通过。

**踩坑记录**：
1. **硬编码与宏"各自演化"是错位 bug 的温床** —— proc.h 的 `USER_ARG_PAGE` 是公式（页数一改自动跟随），qithon.c 的 `argp` 是裸字面量（不动）。中途把页数从 160 调到 192 时宏悄悄变了、硬编码没变。**跨用户态/内核态共享的地址契约，要么写成同一公式并互相注释引用，要么放进共享头文件**；本次两处都补了"改我必须同步另一处"的显眼注释。
2. **调试数据要算完再下结论** —— 串口 dump 出 `PTE@0x4A0000=0x1D85007 want=0x1DA5000`，一度怀疑"PTE 指错帧、远程编译机 proc.h 是旧版"；实际算差：0x1DA5000−0x1D85000=0x20000=**恰好 32 帧 = 192−160**——PTE 完全正确，是**读的人站错了页**。页号差值与宏差值对上号的瞬间根因自明。
3. **qithon 标识符禁以关键字开头（第 4 次）** —— `执行命令` 撞新关键字 `执行`；新关键字进 KWS 前必须全量 .jky 扫一遍（check_lex.py 已固化此流程）。

### 阶段 8.13 — 自然语序语法 + Windows 本地仿真器（✅ 2026-10-04，构建+VM 验证已补跑通过）
**状态**：远程构建 PASS（宿主机自测含演示应用.jky 新语法 + .qbc 编译全过）+ VM 实测 PASS（桌面正常进 ring3，详见 8.14 记录）。用户提案"为 商店窗口 连接界面(...)"取代别扭的"让结果等于载入界面(路径,窗口)"两步走。

- [x] **新语法 `为 X 连接界面(路径)`** `apps/qithon.c`：
  - 新关键字 `为`(3B) + `连接界面`(12B) 进 KWS 表（最长优先匹配，`连接` native 不受影响）
  - 新节点 `NWEILINK`：parse_stmt `case K_WEI` → expect_ident(窗口变量) → `连接界面` → `(路径)`；eval 调 `q_load_ui(path, win, line)`，失败直接 `q_fail`（无需先接结果再判）
  - 等价旧 `载入界面(路径, 窗口)` native（保留向后兼容，演示应用已切新语法作样板）
- [x] **词法自检器固化** `tools/check_lex.py`（从 `.temp/` 提升到 `tools/`）：复刻 C 词法器，按 UTF-8 字节工作；KWS 表与 qithon.c 同步（已加 `为/连接界面`）；抓块配平/字符串闭合/裸逻辑词（`或/和` 运行时陷阱）。改关键字时两处一起改。
- [x] **Windows 本地仿真器** `tools/sim_host.py` + `tools/sim.bat`：
  - 上传 `qithon.c` + 目标 `.jky` + 全部 `.jui` → 远程同源 host 模式编译 (`gcc -DQITHON_HOST_TEST -O2`) → 跑脚本 → `[gui]` + `丢出` 输出流回 Windows 控制台
  - **与 VM 实机同源**（同一份 qithon.c 编出的解释器），零行为漂移
  - `qtest_host` 按 `qithon.c` 的 md5 缓存，源码没变复跑 ~1s
  - 仿真前自动跑本地 `check_lex.py` 预检（语法错本地拦，不浪费远程时间）
  - 用法：`sim.bat`（全量）/ `sim.bat 终端.jky`（单个）/ 拖入 .jky 文件
- [x] **ui-editor.html 提示更新**：属性面板 + 空状态都加了"代码模板: 为 窗口 连接界面(...)"，照着抄就行

**待验证**（机子开机后）：远程构建（宿主机自测含演示应用.jky 新语法 + .qbc 编译）+ VM 实测。本地词法预检已确认 9 个 .jky 全过、`为`/`连接界面` 零标识符碰撞。

**踩坑记录**：
1. **`连接` 是 native（字符串拼接），`连接界面` 是新关键字** — 词法器最长优先匹配，`连接(` 撞不上 `连接界面`(12B)，两者和平共处。加关键字前扫了全量 .jky 确认无标识符以 `为`/`连接界面` 开头。
2. **"中文编程语言翻译得很怪"的根因是语序** — `载入界面(路径, 窗口)` 把宾语(窗口)塞参数末尾，读着别扭；`为 窗口 连接界面(路径)` 是主-谓-宾自然语序。语法糖原则：常用操作走自然语序，老 native 保留兼容。

### 阶段 8.12 — 回车死键修复 + 性能三连提速（✅ 2026-10-03）
**状态**：VM 实测 PASS（25s 零异常）。用户反馈"终端回车按不了" + "还是太卡"，两者同轮修复。

- [x] **回车/Esc 死键根因（严重）**：`ps2.c` 阶段 8.5 把 Enter 映射成 `0x5A`、Esc 映射成 `0x76` —— 这俩是 **Set 2** 扫描码，但本机 8042 翻译模式输出 **Set 1**（文件头注释自己写明，2026-09-30 断码修复时已确认），Set 1 的 Enter=`0x1C`/Esc=`0x01` 落进字符表查无 → **事件直接丢弃，回车从来没工作过**（记事本"回车=保存"同病）。修复：`0x1C→ENTER`、`0x01→ESC`，Set2 码保留兼容；顺手补 `E0 1C` 小键盘回车。
- [x] **提速 1：调度器前台加权**（卡的主根因）：`pick_next` 前 3/4 片优先选 **z 序最顶窗口属主**（`wm_key_focus_pid`），前台不存在/是自己时维持原环形轮转。原 5 进程平分 20ms 片时，一次拖动渲染之间要等后台把片转一圈（~100ms+）才轮到下一次渲染 → 观感"卡"；加权后前台渲染背靠背，后台 1/4 片不饿死。
- [x] **提速 2：内核 -O1 → -O2**（+`-fno-strict-aliasing`）：`fb_flip` 整屏 u32 拷贝循环自动向量化（SSE，预计 2-4×）、字体/WM/qithon 全链路提速；qithon.bin 42288→50842B（上限 520192）。bootloader 维持 -O0。XMM 安全性分析：XMM 全 caller-saved，syscall=调用约定天然允许内核clobber；IRQ 路径纯整数无 SSE。
- [x] **提速 3：壁纸铺满时免清屏**：`wallpaper_covers_screen()` 检查 layer1 全屏壁纸在场就跳过 `fb_clear`（每次全屏渲染省 3MB 冗余 memset，壁纸反正马上整屏覆盖）。

**踩坑记录**：
1. **Set1/Set2 扫描码混表是"按键时灵时不灵"的经典根因** — 同一份表里 F5 用了 Set1 码（0x3F ✓）、Enter/Esc 却用 Set2 码（0x5A/0x76 ✗），翻译模式一开后者全灭。**加键先确认控制器翻译模式**，两种码都留兜底最稳。
2. **"卡"的第一嫌疑人不是渲染成本而是调度间隔** — 渲染本身 ~10ms，但多进程平分时间片时渲染之间隔着 (N-1)×片长；前台加权比"优化渲染"见效快得多。

### 阶段 8.11 — 全局右键 + 白色三键 + 终端 + 杀内核（✅ 2026-10-03）
**状态**：VM 实测 PASS（25s 零异常，221 行串口无 EXCEPTION/panic/运行错误）；用户鼠标目视验收待做。用户 2026-10-03 口述需求（`2026.10.3提示词.txt`）四件套全部落地。

- [x] **全局右键**：
  - 窗口右键：内核系统菜单 `wm.c` —— 任意普通窗口**标题栏右键**弹"最大化/还原/最小化/关闭"（`sysmenu_open/close/pick/draw`，渲染最顶层，点外部吞一次点击关闭，目标窗口关闭/最小化时菜单联动消亡）；不依赖应用自己绑右键，未绑右键的应用右键也有响应。客户区右键仍归应用。
  - 任务栏右键：`wm_handle_mouse` 右键分支**最先**检查任务栏带（y ≥ 屏高-40）→ 强制路由壁纸属主（桌面 shell），修复"应用窗口拖下来盖住任务栏后任务栏右键失灵"；桌面.jky 任务栏菜单 3 项：**打开终端 / 任务管理器 / 刷新桌面**。
  - 任务管理器右键：`设置 X 的右键事件等于 F` + 菜单（结束选中进程/刷新列表）+ 空白点击关菜单（先点行选中再右键，Windows 习惯）。
- [x] **经典三键改白色**（用户嫌红黄绿丑）：白底 (0xFFFFFF) + 浅灰描边 (0xB8C4CE) + 深灰符号 (0x404040)；**符号弃字符改矢量绘制**（—横线/□方框/还原双方框/✕像素级斜叉），回应"为什么用字符"——等用户 PS 画好图片可再换成贴图。
- [x] **终端 v1** `initramfs/apps/终端.jky` + `终端.jkl`（命令照抄 Linux）：`help ls cd(含 .. /) pwd cat echo clear date whoami uname ps kill df touch`；10 行滚动输出区 + `root@ndnuto:路径$ ` 提示符；`cat` 支持 ramfs + `/disk/` FAT16 双路由；`kill 0` = 杀内核。
- [x] **杀内核**（用户钦点"管他呢，想看看会怎么样"）：`SYS_ps` 首行加内核伪进程 pid=0 "NDNUTO内核"（任务管理器/终端 ps 可见可选）；`SYS_kill(0)` → `kernel_suicide()`：切内核 CR3 + `cli` 冻结一切 → 红屏横幅直写真实帧缓冲（"内核已被任务管理器结束/整机死住请断电重启"）+ 串口遗言 → **故意内核态空指针写触发 #PF** → isr 转储完整现场 → 死机。结果即"杀内核 = 整机崩溃定格"，只能断电重启。
- [x] **键盘焦点路由**（终端地基）：`SYS_key_poll` 按 z 序最顶窗口属主过滤（`wm_key_focus_pid`）—— 终端/记事本并存时谁置顶谁拿键，不再谁轮询快谁抢走；无窗口时维持旧行为。
- [x] **顺手修的潜在 bug**：`记事本.jky:19` 裸 `或`（词法切成 IDENT，实际是死代码陷阱——条件为真时会"未定义变量"崩溃）→ `或者`；同款问题终端.jky 2 处一并修正。
- [x] **词法自检器固化** `.temp/check_lex.py`（Python 复刻 lex()，按 UTF-8 字节工作）：全 .jky 扫标识符/块配平/裸逻辑词；本轮抓出并修复 `空格位`（撞`空`关键字，改名`间隔位`）/裸`或`×3。

**踩坑记录**：
1. **裸 `或` 是语法合法的运行时陷阱** — `A 或 B` 解析成 `if A: {表达式(或); 表达式(B)}`：或 成了未定义变量，A 为假时永远不炸、A 为真时崩溃——记事本 v1 已带病上线多日（读磁盘恰好总失败才掩盖）。**逻辑词必须写全 `或者`/`和`。**
2. **`空格位` 撞 `空` 关键字**（第 N 次同款坑）——中文标识符禁以关键字开头的老规矩，`空/显/清/设/当/在/和/加…` 全是雷区；改 `间隔位`。词法自检器进构建前流程可永绝此患。
3. **内核自杀要先切内核 CR3 再画字** — 字体数据（initramfs 物理直访）在用户 CR3 下未映射；`cli` 必须在画红屏**之前**（否则桌面/任务管理器下一帧 poll 就把红屏刷掉）；空指针写用 `volatile` 防 -O1 优化。
4. **test_vm.py 的 vmrun 缺 `-T ws`**（且指向 `D:\vmwaee\vmrun.exe`）—— 已修：改用 `D:\VMware Workstation\vmrun.exe` + `-T ws`（与记忆约定一致）。



| 决策 | 选择 | 理由 |
|------|------|------|
| 应用语言 | qithon 字节码 VM（非 Java/Avian） | 用户自制语言、实现可控、虚拟机大法简单 |
| 代码生成 | 虚拟机大法（解释字节码，不 JIT/AOT） | 避免写机器码编译器，跨平台与实现难度低 |
| 初始根文件系统 | initramfs（tar） | 避免先写磁盘驱动 |
| 输入设备 | 先 PS/2，后 USB | PS/2 驱动简单、实体机/虚拟器普遍支持 |
| 图形 | GOP 帧缓冲直写 + 自研窗口管理器 | 不依赖第三方图形栈 |
| 文字渲染（阶段 7 起） | 内核自研 TTF 引擎 + 微软雅黑 | 点阵字库字符少、不抗锯齿；矢量字体任意字号、Unicode 全覆盖、观感好 |
| 文本编码（阶段 7 起） | UTF-8 全链路 | 与 qithon 脚本/源码字面量同编码，删 GB2312 双向转换表 |
| 桌面/系统应用 | 全部 qithon 写（.jky） | 单一应用栈、内核面小、验收统一 |

---

## 6. 风险

- **C VM 工作量**：qithon 解析器/解释器需手写，建议先实现最小子集（赋值/条件/循环/print），再扩展 GUI。
- **内核接管闭环**：阶段 1 的 initramfs + 用户进程是"第一步"最大不确定点，需先打通。
- **中文输入法**：阶段 7 复杂，放到最后，前期应用内中文以硬编码/资源文件方式提供。

---

*路线图随实现推进更新；每个阶段完成后在对应复选框打勾并补充验收记录。*

> AI生成