# /*
#  * Copyright (C) 2026 zsxydh
#  *
#  * This program is free software: you can redistribute it and/or modify
#  * it under the terms of the GNU General Public License as published by
#  * the Free Software Foundation, either version 3 of the License, or
#  * (at your option) any later version.
#  *
#  * This program is distributed in the hope that it will be useful,
#  * but WITHOUT ANY WARRANTY; without even the implied warranty of
#  * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  * GNU General Public License for more details.
#  *
#  * You should have received a copy of the GNU General Public License
#  * along with this program.  If not, see <https://www.gnu.org/licenses/>.
#  */

# NDNUTO 项目接管交接文档（2026-11-08）

> 交接对象：下一个接管 NDNUTO 项目的智能体。
> 本文档 = 用户长期记忆精华 + 项目档案 + 最近迭代全记录 + 未完成事项。
> 记忆目录原文位置见文末，接管后建议先读 ROADMAP 与本文档第 4 节。

---

## 1. 用户画像与协作偏好（必读）

- **沟通**：中文、口语化、直接；常用语音输入（**方向词/术语可能识别错，遇矛盾先确认再改**——本轮"往下滑解锁"实为"往上滑"的识别错误，教训在案）；一次列多个问题，期望逐条修。
- **做事**：先出方案确认再动手（大改动）；不确定的 API/机制先查证不臆造；迭代任务期望"修完即测、测完汇报"。
- **写文件**：只用 Edit/Write 工具，禁 PowerShell 写文件；多 agent 并行禁 git add -A。
- **习惯**：日常只 commit 不 push（"推代码备份"= push gitee main，需用户明示）；构建产物落桌面 grnd2.iso；VM 测试完拉起给用户亲手复测。
- **其他进行中项目**：Minecraft CodeBlock 插件（多窗口分屏，另有移交记录）、SaveWorlds 模组、金融招标商机管理系统（纯 HTML localStorage）、地图搬运脚本（zh.mapcraft.me → tudouai.cn）。

## 2. 项目档案

- **项目**：NDNUTO 自制操作系统（UEFI 启动 → x86-64 自研内核 → qithon 中文解释器 → 桌面环境）
- **代码**：`E:\我自制的软件。\ndnuto`（git main，远端 gitee.com/zsxydh/ndnuto）
- **进度权威**：`docs/ROADMAP.md`（章节倒序，最新在最上；8.23 收尾章节含 10-31 全部记录）
- **项目专属技能**：TeleAgent 的 `ndnuto-osdev`（含全部踩坑案例 references/pitfall-cases.md）
- **构建**：`D:\Users\zhangky\.workbuddy\binaries\python\envs\default\Scripts\python.exe scripts\build_all.py`
  - 构建机 = 本机 VMware Ubuntu 虚拟机 192.168.2.100（SSH zhangky/123123，见 build_all.py 头部；vmx：`E:\vm\Ubuntu 64 位\Ubuntu 64 位.vmx`，关机可由智能体直接 vmrun 拉起，开机到 SSH 就绪 1-2 分钟）
  - 产物：桌面 `D:\Users\zhangky\Desktop\grnd2.iso`（开发版 ~56MB 无开机动画；--release 61MB 含 113 帧动画）
- **测试**：`python scripts/test_vm.py`（自动断电重启吃新 ISO，25 秒窗口读串口判 PASS；**陷阱：PASS 只看 M1 bootstrap OK，必须人工扫全日志**）
  - grnd VM：`E:\vm\grnd\MS-DOS.vmx`，vmrun 用 `D:\VMware Workstation\vmrun.exe -T ws`
  - 串口日志：`E:\vm\grnd\serial.log`（**UTF-8，PowerShell 读要 -Encoding UTF8**）
- **用户实测环境坑**：VMware 键盘需先点一下 VM 窗口才抓取（按键"失灵"多半是这个）；鼠标按钮状态包与纯移动包分离发送（按住信号包级震荡，脚本侧已消抖）

## 3. 必守铁律（历史踩坑，违反即翻车）

1. **编辑落盘校验**：qithon.c/wm.c 等 LF+中文注释大文件，edit/multiedit 报成功但可能部分未落盘——**改完必须 Select-String 逐项校验**。
2. **qithon 词法**：标识符不能以关键字开头；裸逻辑词（或/和）是运行时陷阱必须写全"或者/和"；加关键字三处同步（qithon.c KWS + tools/check_lex.py + tools/make_jui.py）；**英文 let 会被当合法标识符，编译不报错运行期才炸**。
3. **qithon syscall 号表**：qithon.c 与 kernel/proc/proc.h 两边独立维护必须一致；**79=sleep_ms、80=disk_del 已占**，新号从 81 起。
4. **构建防线**：宿主自测超时型（锁屏）的 `|| true` 会吞退出码——build_all.py 已加"输出内容 grep 运行错误"防线，别拆。
5. **中断上下文不 printk**；printk 只支持 %x/%d/%s/%p（64 位地址拆两截打）。
6. **VMware SVGA**：显示区=BAR1 与 GOP 同址，不要重设模式；FIFO 2D 不可用，GPU 加速走 virtio-gpu（QEMU 腿，暂停归档中）。
7. **字符串池 32KB**：长循环内禁止打印大数字（q_fmt_i >99 会 strdup；诊断数字拆成 ≤99 两段走小整数缓存零分配——本轮踩过 30 秒爆池）。

## 4. 最近迭代全记录（2026-10-31 ~ 11-04，commit 96d2d04 → 99bd678）

| 轮次 | commit | 内容 |
|------|--------|------|
| 10-31a | 96d2d04 | 开机锁屏.jky 英文 `let` 崩溃修复（"启动直进登录"根因）；登录 NWSHOW -4 静默退出加观测点；qithon 提速（native/函数名双哈希 O(73)→O(1)、qvar.nl 消 strlen、0-99 小整数缓存，语义零改变）；user_init 字段越界修复（**金丝雀疑案真凶**）；锁屏全版本打包；构建防线 |
| 10-31b | 17a7b64 | .temp 移出版本库 + .gitignore 排除 |
| 10-31c | 93d5605 | 手势按住判定（SYS_mouse_pos 高 8 位打包按键 bit24=左键；按住+120px）；hit_win 排除 minimized（壁纸态隐形窗口可点/拖的根源）；壁纸态点击还原最小化窗口；三键诊断日志；host 桩静音 |
| 10-31d | 90893fa | 锁屏渲染 30→2 tick（50Hz，修"开机鼠标超级卡"+渲染断档坐标脱节）；手势方向误解为下滑（后修正）；瞬移过滤 256→100px |
| 10-31e | 7ef5226 | 手势改回**按住向上滑**（用户澄清语音识别误）；锁屏诊断打印（按下/松开/快照）；按键解锁链路实测正名 |
| 10-31f | 2f605c5 | **按住消抖**（VMware 按钮/移动包分离 → 原始按住信号包级震荡、单次拖动 81 次假边沿；改"最近 5000 轮见过按下才算按住中"） |
| 10-31g | 034ec10 | 壁纸态（登录最小化后的壁纸）按键=唤醒还原（wm_secure_restore_minimized 统一入口 + SYS_key_poll 拦截）；手势净位移语义（按住点直线距离，回拉不清零——修"要拖半屏才开"）；按住历封顶+快照数字拆段防池爆；池满前诊断打印 |
| 10-31h | 99bd678 | 壁纸态手势唤醒（用户嫌"一点就开"）：假锁屏按住上滑 ≥120px 才还原登录，与真锁屏交互统一；secure_hit_owner_win 统一命中检查（右键窗口外恢复吞语义） |
| **10-31i** | **未提交** | **光标归中**：新 native `设鼠标位置(横,纵)`（SYS_mouse_warp=81，NA_MWARP）；真锁屏解锁处归中（脚本调用）；假锁屏手势还原成功处内核归中；wm_mouse_warp 边界钳制。**已构建（桌面 grnd2.iso 56233984B）** |

## 5. 接手者待办（按序）

1. **VM 实测 10-31i 光标归中版**：`python scripts/test_vm.py`（上轮跑到一半被中断；构建已完成无需重构建）→ PASS 后 vmrun 拉起 grnd VM 给用户实测。
2. **用户实测清单**：①真锁屏按住上滑 → 解锁且光标归屏幕中央（惯性消除）；②键盘解锁（提醒先点 VM 窗口）；③登录后最小化 → 假锁屏点击无反应/按住上滑回登录/按键回登录；④确认无回归。
3. **实测通过后**：`git add -A ':!.temp'; git commit`（当前 9 个文件未提交：qithon.c、proc.c/h、wm.c/h、开机锁屏.jky/qbc、qithon.bin、initramfs.tar）。
4. **用户确认全套 OK 后**：撤开机锁屏.jky 的 `[锁屏诊]` 三段诊断打印（按下/松开/快照），重构建出干净版（撤后快照的零分配修复逻辑一并消失，注意保留按住历封顶 5000）。
5. **锁屏遗留小项**（用户未再提，视需求）：锁屏壁纸上的"上滑提示"文案可更新为当前语义；SYS_sleep_ms hlt 首睡不醒（8.23h 专项）仍未修。

## 6. 记忆目录（接管智能体的长期记忆来源）

- 根目录：`D:\Users\zhangky\.local\share\TeleAgent\users\v1_public_1903017589658812420\memory`
- `USER.md`：用户指定的长期记忆（构建机运维、地图搬运流程等）
- `MEMORY.md`：系统推断核心记忆（身份/项目/偏好）
- `daily-log\YYYY-MM-DD.md`：每日日志（2026-10-03 起；**2026-11-03/04/05/06/07 为近期重点**，含 NDNUTO 本轮迭代前的 QEMU virtio-gpu 工作与招标系统）
- `progress.json`：项目进度快照（10-31 20:17）
- `staging\`：内部缓存，无需接管

## 7. 用户最近的验收语气（供接手者把握火候）

- "倒没啥问题，但是你的那个惯性属实有点大" —— 功能认可，体验细节继续抠
- 用户对锁屏交互的要求：**真锁屏/假锁屏规矩一致（都要手势，一点就开=形同虚设）**；行程要短（净位移 120px 达标）；光标不能飞到屏角
- 用户会自己动手实测并精确描述现象，"虚拟机跑起来了等我测"是常态——**构建+拉起 VM 后把测试清单列清楚**是最佳协作节奏
