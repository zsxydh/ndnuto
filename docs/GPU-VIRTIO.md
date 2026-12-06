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

# GPU virtio-gpu 路线 — 状态归档（暂停 @ 2026-10-13）

> **状态：暂停。** 代码全部保留在生产树中（不回退、不删除），仅停用 QEMU 验收腿。
> NDNUTO 是双路径渲染架构：VMware/实体机上 virtio 探测不到干净跳过、fb 保持 GOP
> 模式，**主线构建/回归零影响**。恢复时无需重写，按文末「恢复指引」跑即可。

---

## 一、这条线已完成什么（五批全部实装+验证）

| 批次 | 内容 | 验证状态 |
|---|---|---|
| 8.19-① 探测 | PCI 找 1AF4:1050 → capability 链解析 → 64-bit BAR(0xC000000000) 动态补映射 → feature 协商到 FEATURES_OK | QEMU 串口全过 + VMware 干净跳过 |
| 8.19-② virtqueue | split queue 三区 + 同步收发 + GET_DISPLAY_INFO 读回 scanout 1280×800 | OK_DISPLAY_INFO 0x1101 往返成功 |
| 8.19-③ 2D 管线 | CREATE_2D→ATTACH_BACKING(768 scatter)→写帧→TRANSFER→SET_SCANOUT→FLUSH | screendump 四象限真实上屏 |
| 8.20 渲染接管 | 高半区窗口 0xFFFFFFFF40000000 + fb_switch_to_virtio + present 钩子 + 直写脏盒 | **virtio console 显示完整 NDNUTO 桌面**（图标/任务栏/时钟 38 秒连刷） |
| 8.21 硬件光标 | cursorq 队列1 + 双 64×64 B8G8R8A8 光标资源 + UPDATE/MOVE_CURSOR | QEMU 串口链路全绿（IRQ12 实测畅通） |

**架构沉淀（这些已经永久是 NDNUTO 的了）：**
- `kernel/drivers/virtio_gpu.c/h`（~38KB）：探测/队列/2D管线/渲染接管/硬件光标，virtqueue 已参数化（`struct vg_queue`），后续 virtio 块/网卡可直接复用
- `kernel/fb/fb.c`：present 钩子 + 直写脏盒 + `fb_switch_to_virtio()`——**fb.c 从此原生双路径**（GOP 直写 / virtio TRANSFER+FLUSH），wm.c 零感知
- `kernel/wm/wm.c`：硬件光标分支（hw_cur 激活时跳过软件 save/restore/draw）
- `scripts/test_qemu.py`（串口判定腿）+ `scripts/qemu_capture.py`（无头截图验收腿，自动杀进程）
- 视觉验收方法论：`-monitor telnet:4444` + `screendump 文件.ppm 设备id` 逐显卡取证

---

## 二、现存问题（恢复前要看）

### Q1. QEMU GTK 显示前端的鼠标抓取 bug（暂停的直接原因）
- **现象（用户实报）**：窗口内点一下鼠标 → 指针被锁定，动不了/被"弹飞"到远处；
  最大化时指针挂在**左上角**，普通窗口大小挂在**右下角**；松开后拉回再动又被弹开
- **实测排除项**：
  - ✅ QEMU→guest 鼠标链路畅通（HMP `mouse_move` 注入 22 次，IRQ12 计数 2482→2578）
  - ✅ 纯移动帧零重绘（fb 卷屏差 11×16px = 仅任务栏时钟变化，8.21 性能设计生效）
  - ✅ 光标不在 fb 里（硬件光标模式，走 QEMU 光标层）
  - ✅ 输入设备唯一（info mice 只有 QEMU PS/2 Mouse）
- **定位**：GTK 前端对 1024×768 客户区做**非整数缩放**（实测 526×474 窗口 → 内容发虚），
  抓取时的输入坐标换算与指针回位换算互相打架 → 弹飞/挂角。**属 QEMU Windows GTK
  前端问题，非 NDNUTO 问题**
- **已试方案**：
  - GTK `show-tabs=on`：标签页能看到桌面，但抓取 bug 依旧
  - SDL 前端 1:1 无缩放：理论可规避，**未完成验证**（被中断，恢复时先试这个）
  - usb-tablet(绝对坐标)：**不适用**——需 guest 侧 USB HID 驱动，NDNUTO 只有 PS/2
  - 无头+screendump：**可用**（gfx 验证不受鼠标影响，qemu_capture.py 已就绪）
- **候选方案（未试）**：①QEMU `-display sdl,gl=off` 固定 1:1 ②窗口尺寸恰好整数倍
  手动拖 ③换 QEMU 版本/自编译修掉 warp 换算 ④宿主 DPI 100% 测试 ⑤PS/2 包处理
  核对（NDNUTO 侧 ps2.c 的 overflow 位处理，快速甩鼠标时 9 位有符号溢出——
  QEMU 端注入正常不代表实机正常，反正写驱动规范要求）

### Q2. QEMU 主程序参数坑（Windows 特有）
- **中文路径必乱码**：QEMU 把命令行文件参数按 ANSI(GBK) 解释，`E:\我自制的软件。`
  → `鎴戣嚜鍒剁殑...` 打不开秒退。**所有文件参数必须纯 ASCII**（相对路径 + cwd）
- test_qemu.py / qemu_capture.py 已按此规范写好
- 长跑工具调用被中断会留孤QEMU 持串口文件锁 → 启动前 `find_pid()` 清残留（已做进脚本）

### Q3. 无头验收的时钟噪声
- screendump 截 fb 时任务栏时钟每秒 dirty→整屏 flip，两次截图内容必不同
  （差 11×16px 时钟区）——对比像素时注意排除，不是渲染 bug

### Q4. SDL 前端未验证
- `-display sdl` 启动成功过但被中断，桌面/光标渲染未截图确认。恢复时第一个试

---

## 三、恢复指引（以后捡起来照着做）

1. **先跑无头腿**：`python scripts/qemu_capture.py`（启动→串口就绪→screendump→
   30/150s 硬超时→自动杀。约 70s，全程无窗口无残留）
   - PASS 标准：串口含 `渲染接管完成` + `硬件光标已启用` + screendump 桌面完整
2. **再看 Q1**：SDL 窗口跑 `python scripts/qemu_capture.py --show`（30 秒自动关，
   人眼看窗口内鼠标是否还弹飞）
3. **视觉证据方法**（多显卡）：monitor 里 `info consoles` 列表，`screendump x.ppm 设备id`
   逐卡取证，PPM→PNG 后看图；宿主窗口截图会被 TeleAgent UI 遮挡，别用
4. **双腿回归**：改内核后 VMware 必跑 `scripts/test_vm.py`（VP 路径零变化是底线）
5. 若 Q1 打磨到可用：恢复 QEMU 验收腿进日常流程；长期看 virtio-gpu 是实体机/云
   GPU 卡的标准路径（VMware SVGA 已证死路），这批架构工作不白做

---

## 四、相关文件索引
- 驱动：`kernel/drivers/virtio_gpu.c` `virtio_gpu.h`
- fb 双路径：`kernel/fb/fb.c` `fb.h`
- wm 硬件光标：`kernel/wm/wm.c`（hw_cur 分支）
- 探测时序：`kernel/main.c`（svga_probe + virtio_gpu_probe 在 wm_init 之前）
- 测试腿：`scripts/test_qemu.py`（串口判定）`scripts/qemu_capture.py`（无头截图）
- ROADMAP 详情：`docs/ROADMAP.md` 8.19-8.21 三节
- 素材：`.temp/jui_dump.py`（.jui 解码器）`.temp/hmp_mouse_test.py`（HMP 鼠标链路诊断）
