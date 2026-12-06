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

# 用户与权限管理设计（阶段 9，先文档后实现）

> 本文是阶段 9 的实施依据。用户明确要求**先写文档再动代码**。目标：**用户表 + 登录会话 + 权限位；登录界面与用户管理应用用 qithon 写，系统应用全部基于 qithon。**

---

## 1. 现状与约束

- **initramfs 只读**：所有文件来自启动镜像 tar，运行时不可写。**无磁盘驱动、无可写 VFS** → 用户数据无法持久化到"文件"
- 内核 `proc_t` **无 uid 字段**；任何进程能做任何 syscall（SYS_exec/SYS_spawn 不受限）
- 无登录概念：开机直接进文件管理器（阶段 8 起进桌面）
- qithon 已有 `取时间/读整个文件/运行文件/退出程序` 等 native，无用户/权限相关

**核心约束 → 分阶段**：
- **9a（本期）**：用户表存**内存**（boot 时从 `/etc/用户.jky` 种子加载，运行时可改但**重启丢失**）；权限作用于 **syscall/进程动作**，不作用于文件（无可写 FS）
- **9b（后续，依赖磁盘驱动/可写 VFS）**：用户数据持久化 + 文件属主/权限位（Unix 风格 mode bits）

## 2. 目标与范围

| 9a 在范围 | 9b 留待 |
|----|----|
| 用户表（内存）、登录会话、uid 随进程继承 | 用户数据持久化到磁盘 |
| 管理员/普通两类、可运行应用清单 | 文件属主/组/权限位 |
| 登录界面（qithon `登录.jky`） | 多用户并发会话切换 |
| 用户管理应用（qithon `用户管理.jky`，增删用户） | 密码哈希强度/盐（v1 明文或简单校验） |
| 受限 syscall 检查（spawn/exec/关机/用户管理） | 细粒度能力（capabilities） |

## 3. 用户与会话模型

### 3.1 uid
- `uid 0` = **管理员**（root，可管理用户、运行一切、关机）
- `uid > 0` = **普通用户**（受可运行应用清单限制）
- `proc_t` 增加 `int uid;`；`proc_create` / `SYS_spawn` / `SYS_exec` **继承父进程 uid**（不提权）
- 首进程 `登录.jky` 以 uid 0 启动；登录成功后 `SYS_setuid(name)` 设当前进程 uid，再 exec `桌面.jky`（exec 保 pid → uid 延续）→ 桌面及其 spawn 的应用全继承该 uid

### 3.2 登录流程
```
开机 → kmain → proc_create_from_file_arg("qithon.bin", "/apps/登录.jky")  # uid 0
登录.jky:
  显示用户列表(读 /etc/用户.jky 或 SYS_user_list)
  用户选中 + (可选)输入口令
  若 SYS_login(name, pass) 成功:
      SYS_setuid(name)          # 设当前进程 uid = 该用户
      运行文件("/apps/桌面.jky")  # exec 替换为桌面, uid 延续
  否则: 提示错误, 重试
桌面.jky (uid = 登录用户):
  正常桌面流程; 启动应用继承 uid
```

### 3.3 切换用户
- `用户管理.jky` 或桌面"注销"按钮 → `SYS_exit` 退出桌面 → idle hook 重启 `登录.jky`（uid 0）→ 重新登录
- v1 不做"不注销切换用户"（需会话隔离，留 9b）

## 4. 权限模型

### 4.1 两类用户
| 能力 | 管理员(uid 0) | 普通用户 |
|----|----|----|
| 运行任意 `/apps/*.jky` | ✓ | 受"可运行应用清单"限制 |
| 用户管理（增删用户） | ✓ | ✗ |
| 关机 | ✓ | ✗ |
| 文件浏览 | ✓ | ✓（只读，initramfs 全可读） |

### 4.2 可运行应用清单
- `/etc/用户.jky` 中每个用户带 `可运行` 列表（应用 .jky 路径）；缺省 = 空（普通用户啥也跑不了，需显式授权）
- 管理员无清单限制（全放行）
- `SYS_spawn` / `SYS_exec` 内核检查：`uid==0` 放行；否则查当前用户可运行清单是否含目标 path，不含 → 返回 -1（拒绝），串口打 `[perm] deny spawn uid=X path=Y`
- 应用从桌面启动 → 桌面调 spawn → 内核按桌面 uid 检查 → 普通用户点未授权图标直接拒，桌面提示"无权限"

### 4.3 受限 syscall
| syscall | 限制 |
|----|----|
| `SYS_spawn` / `SYS_exec` | 普通用户须目标在可运行清单 |
| `SYS_user_add` / `SYS_user_del`（新） | 仅 uid 0 |
| `SYS_shutdown`（新，可选） | 仅 uid 0 |
| 其余（read/open/win_*/time/yield/exit） | 全部放行 |

## 5. 数据：`/etc/用户.jky` 与内存表

### 5.1 文件格式（简单行式，内核启动时解析）
```
# uid:用户名:口令:可运行应用(逗号分隔)
0:管理员::*
1:张三:123:/apps/文件管理器.jky,/apps/设置.jky
2:李四::/apps/文件管理器.jky
```
- `口令` 空 = 无口令（v1 登录免输，9a 简化）；`*` 可运行 = 全部
- 放 `initramfs/etc/用户.jky`；内核 `user_init()` 在 ramfs_mount 后读取解析（用 ramfs_read/lookup）
- 解析进内核 `g_users[N]`：`{uid, name[32], pass[32], allowed_apps[8][64], allowed_count}`

### 5.2 内存表（内核 BSS）
- `g_users[]`、`g_user_count`；boot 种子来自 `/etc/用户.jky`
- `SYS_user_add/del` 改内存表（管理员）→ **重启丢失**（9a 限制，文档明示）
- 9b：`SYS_user_sync` 写回磁盘文件（需可写 VFS）

## 6. 内核改动

### 6.1 `proc_t` 加 `int uid;`
- `proc_create` 增 `uid` 参数（继承调用者）；`SYS_spawn`/`SYS_exec` 传 `g_cur->uid`
- `proc_create_from_file_arg` 增 uid 参数或默认 0（首启登录.jky 用 0）

### 6.2 新 syscall
| 号 | 名 | 语义 |
|----|----|----|
| 31 | `SYS_login(name, pass)` | 校验 name/pass 对 g_users；成功返回 uid，失败 -1 |
| 32 | `SYS_setuid(name)` | 设当前进程 uid = name 对应 uid（仅登录流程用，uid 0 起步） |
| 33 | `SYS_user_add(name, pass)` | 仅 uid 0；加用户到内存表；成功 0 失败 -1 |
| 34 | `SYS_user_del(name)` | 仅 uid 0；删用户；成功 0 失败 -1 |
| 35 | `SYS_user_list(buf, len)` | 列用户名到 buf；返回数 |
| 36 | `SYS_whoami(buf, len)` | 写当前用户名到 buf |
| 37 | `SYS_shutdown`（可选） | 仅 uid 0；关机（cli+hlt 或回 bootloader） |

### 6.3 受限检查点
- `SYS_spawn`/`SYS_exec` dispatch：`perm_check_spawn(g_cur->uid, path)` → 拒绝返 -1
- `SYS_user_add/del`：`g_cur->uid != 0` → 返 -1
- 拒绝一律串口日志，便于调试

## 7. qithon 侧

### 7.1 新 native
| native | syscall |
|----|----|
| `登录(用户名, 口令)` | SYS_login |
| `设为用户(用户名)` | SYS_setuid |
| `当前用户()` | SYS_whoami |
| `取用户列表()` | SYS_user_list |
| `添加用户(名, 口令)` | SYS_user_add |
| `删除用户(名)` | SYS_user_del |
| `关机()` | SYS_shutdown |

### 7.2 `登录.jky`
- 读 `/etc/用户.jky`（或 `取用户列表`）显示用户名列表（标签/按钮）
- 选中 → （有口令则）显示输入框收口令 → `登录(name, pass)`
- 成功 → `设为用户(name)` → `运行文件("/apps/桌面.jky")`（exec 替换为桌面，uid 延续）
- 失败 → 提示，重试

### 7.3 `用户管理.jky`（管理员应用，桌面图标启动）
- 列当前用户（`取用户列表`）
- 添加用户（输入名/口令 → `添加用户`）
- 删除用户（选中 → `删除用户`）
- 进入需 uid 0（桌面以管理员登录时图标可见；普通用户图标灰或点拒）——图标可见性由桌面按 `当前用户()==管理员` 判断

### 7.4 桌面集成
- 桌面图标按当前用户可运行清单显示（管理员显示全部；普通用户只显示清单内）
- 任务栏显示 `当前用户()` 名
- "注销"按钮 → `退出程序`（桌面退出 → idle hook 重启登录.jky）

## 8. 分阶段

| 子阶段 | 内容 |
|----|----|
| 9a-1 | `proc_t.uid` + 继承；`/etc/用户.jky` 解析；`SYS_login/setuid/whoami/user_list` |
| 9a-2 | `登录.jky` + 桌面接登录；桌面按可运行清单显示图标 |
| 9a-3 | `SYS_spawn/exec` 受限检查；`SYS_user_add/del` + `用户管理.jky` |
| 9a-4 | 验收（见 §9） |
| 9b | 磁盘驱动 + 可写 VFS → 用户持久化 + 文件权限位（依赖未规划阶段） |

## 9. 验收（9a）

- [ ] 开机进登录界面（不直接进桌面）
- [ ] 选管理员登录 → 进桌面，全部图标可见，能开"用户管理"
- [ ] 在用户管理加"张三"，可运行清单只含文件管理器 → 注销
- [ ] 选张三登录 → 进桌面，只文件管理器图标可见/可开；点"用户管理"图标（若误显）被拒
- [ ] 张三尝试 spawn 未授权应用 → 串口有 `[perm] deny`，桌面提示
- [ ] **重启后张三丢失**（9a 已知限制，验收时确认并记录为 9b 待办）

## 10. 风险

- **重启丢用户**（9a 固有，initramfs 只读）——文档明示，9b 补持久化；验收必须确认这一点不被当 bug
- **口令明文**（v1）——9a 简化，9b 加哈希；登录.jky 输入框回显处理（显示占位符）
- **提权风险**：`SYS_setuid` 仅登录流程（uid 0 起步）可调；内核 dispatch 检查"调用者 uid==0 才能 setuid 到任意，否则只能 setuid 自己"——避免普通用户提权。文档强调此检查
- **可运行清单绕过**：普通用户能否自己写 .jky 调 `运行文件`？能调但内核 spawn/exec 仍检查清单 → 无法绕过。`运行文件`=exec 也检查。闭环
- **9b 依赖磁盘驱动**：未规划，阶段 9a 不阻塞

---

*阶段 9 在阶段 8（桌面）落地后实施；登录.jky 与用户管理.jky 是桌面之上的应用。*

> AI生成