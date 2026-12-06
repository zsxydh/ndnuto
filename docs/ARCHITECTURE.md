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

```markdown
# GRND OS 架构设计文档 (v2)

> ⚠️ **方案转向（2026-09-27）**：本文档第 5 节「Avian 集成 / Java 应用」方案**已废弃**。
> 上层应用语言改为 **qithon 字节码虚拟机**（用户自制语言，见 [`QITHON-LANG.md`](./QITHON-LANG.md)），
> 不再使用 Java / Avian JVM。整体实施路线见 [`ROADMAP.md`](./ROADMAP.md)。
> 本文档的底层架构（Bootloader、内核、GOP、VFS、syscall）仍然有效，仅"应用层语言"部分以新文档为准。

## 1. 总体架构

```
┌──────────────────────────────────────────────┐
│  Java 应用 (文件管理器/编辑器/2D 小游戏)       │  ring3
├──────────────────────────────────────────────┤
│  Avian JVM (用户进程, 多线程)                  │  ring3
├──────────────────────────────────────────────┤
│  系统调用层 (syscall 指令)                     │
├──────────────────────────────────────────────┤
│  GRND Kernel                                  │  ring0
│   ├─ 进程管理 (调度/上下文切换/clone/exec)     │
│   ├─ 虚拟内存 (4 级页表/物理帧分配/缺页)       │
│   ├─ VFS (虚拟文件系统 + Ramfs + 初始内容注入) │
│   ├─ 系统调用处理 (含 futex)                   │
│   ├─ 图形子系统 (GOP 帧缓冲, 可选双缓冲)       │
│   └─ 中断/异常处理 (IDT/APIC Timer/syscall入口)│
├──────────────────────────────────────────────┤
│  GRND Bootloader (UEFI 应用)                  │  UEFI BS
│   ├─ 加载内核 ELF → 获取 GOP/内存映射          │
│   ├─ 加载 initramfs.tar 到内存                │
│   └─ ExitBootServices → 跳转内核              │
├──────────────────────────────────────────────┤
│  UEFI 固件 (硬件检测已完成)                    │
└──────────────────────────────────────────────┘
```

**关键原则**
- Bootloader 保留现有 UEFI 应用形态，新增“加载内核 + initramfs”功能。
- UEFI 已完成的硬件检测不重做，通过内存映射传给内核。
- 内核进入 long mode，自己建 GDT/IDT/页表。
- Avian 作为多线程用户进程，通过系统调用（含 clone/futex）访问内核。
- Java 绘图路径：Java → JNI → syscall → 内核 GOP（直接写帧缓冲，初期无 flush）。

---

## 2. 目录结构

```
grnd/
├── bootloader/              # GRND Bootloader (现有 UEFI 应用)
│   ├── efi_boot.asm         # 汇编入口
│   ├── boot_main.c          # 主逻辑 (GOP/菜单/加载内核)
│   ├── loader.c             # 读取内核 ELF + initramfs 到内存
│   ├── handoff.c            # 收集信息, 填充 handoff_t, 跳转
│   └── boot.ld              # PE 链接脚本
│
├── kernel/                  # 新内核 (ring0)
│   ├── arch/x86_64/
│   │   ├── gdt.c/.h         # GDT/TSS (每 CPU 一个 TSS)
│   │   ├── idt.c/.h         # IDT
│   │   ├── isr.c/.h         # 中断服务程序
│   │   ├── irq.c/.h         # LAPIC Timer / IOAPIC
│   │   ├── timer.c/.h       # 时钟中断 (调度心跳)
│   │   ├── syscall.c/.h     # syscall 入口, MSR 初始化
│   │   ├── paging.c/.h      # 4 级页表
│   │   └── switch.S         # 上下文切换 (汇编)
│   ├── proc/
│   │   ├── process.c/.h     # 进程/线程结构, clone 实现
│   │   ├── scheduler.c/.h   # 调度器 (轮转)
│   │   ├── thread.c/.h      # 线程管理
│   │   └── elf.c/.h         # ELF 加载器 (exec)
│   ├── mm/
│   │   ├── pmm.c/.h         # 物理帧分配器 (bitmap, 内存类型过滤)
│   │   ├── vmm.c/.h         # 虚拟内存管理
│   │   ├── region.c/.h      # 进程地址空间区域 (VMA)
│   │   └── kheap.c/.h       # 内核堆 (kmalloc/kfree)
│   ├── fs/
│   │   ├── vfs.c/.h         # VFS 抽象层
│   │   ├── ramfs.c/.h       # 内存文件系统 (从 initramfs 初始化)
│   │   ├── fd.c/.h          # 文件描述符表
│   │   └── inode.c/.h       # inode 结构
│   ├── gfx/
│   │   ├── gop.c/.h         # 封装 GOP 帧缓冲 (直接映射)
│   │   ├── font.c/.h        # 字库 (复用 hzk16)
│   │   └── draw.c/.h        # 绘图系统调用实现
│   ├── syscall/
│   │   ├── table.c/.h       # 系统调用表
│   │   └── numbers.h        # 系统调用号
│   ├── lib/
│   │   ├── string.c/.h
│   │   ├── print.c/.h       # 内核 printk (串口+屏幕)
│   │   └── bitmap.c/.h
│   ├── main.c               # 内核入口 (kmain)
│   └── kernel.ld            # ELF 链接脚本
│
├── avian/                   # Avian JVM (源码或子模块)
│   └── platform/grnd/       # GRND 平台适配 (syscall 桥接等)
│
├── apps/                    # Java 应用程序
│   ├── FileManager.java
│   ├── TextEditor.java
│   └── Game2D.java
│
├── initramfs/               # 初始根文件系统内容 (被打包成 tar)
│   ├── boot/
│   │   ├── avian            # Avian 可执行文件
│   │   └── classes/         # Java 标准库 class 文件
│   ├── apps/                # 用户 class 文件
│   └── etc/                 # 配置 (可选)
│
├── include/                 # 公共头文件
│   └── handoff.h            # Bootloader → 内核 传递结构
│
├── build/
│   ├── grnd.iso             # 最终 ISO
│   ├── kernel.elf
│   └── initramfs.tar
│
├── scripts/
│   ├── build_bootloader.py
│   ├── build_kernel.py
│   └── build_iso.py
│
└── docs/
    └── ARCHITECTURE.md
```

---

## 3. Bootloader → 内核 传递接口

```c
// include/handoff.h
#pragma pack(push, 1)
typedef struct {
    u64 magic;              // 'GRND'
    u64 mem_map_addr;       // UEFI 内存映射地址
    u64 mem_map_size;
    u64 mem_map_desc_size;
    u64 mem_map_desc_ver;

    // GOP 信息
    u64 fb_phys;
    u64 fb_size;
    u32 fb_width;
    u32 fb_height;
    u32 fb_pitch;
    u32 fb_pixel_format;    // 0=RGB, 1=BGR

    // 内核镜像
    u64 kernel_phys_start;
    u64 kernel_phys_end;
    u64 kernel_virt_start;  // 高半区虚拟地址
    u64 kernel_entry;

    // initramfs
    u64 initramfs_phys;     // tar 包物理地址
    u64 initramfs_size;

    // Runtime Services
    u64 rs_addr;

    u64 boot_time_ns;
} handoff_t;
#pragma pack(pop)
```

**跳转流程**
1. Bootloader 读取 `kernel.elf` 到 1MB 处，解析并加载段。
2. 读取 `initramfs.tar` 到连续物理内存，记录地址和大小。
3. 收集 GOP/内存映射，填充 `handoff_t`。
4. 调用 `ExitBootServices`，设置临时页表（身份映射低 4GB + 高半区）。
5. `jmp` 到内核入口，RDI = `&handoff_t`。

---

## 4. 模块接口

### 4.1 进程与线程管理

```c
// process.h
typedef u32 pid_t;
typedef enum { RUNNING, READY, BLOCKED, ZOMBIE } state_t;

typedef struct task {
    pid_t tid;               // 线程 ID (主线程 tid == pid)
    u64 state;
    pml4_t *pml4;            // 进程页表 (线程共享)
    u64 rsp_kernel;          // 内核栈指针
    u64 rsp_user;            // 用户栈指针
    struct fd_table *fds;    // 共享或独立 (clone 时决定)
    struct task *parent;
    struct list children;
    u64 quantum;
    // ... 其他字段
} task_t;

// 系统调用封装
pid_t sys_fork(void);                         // 传统 fork
pid_t sys_clone(u64 flags, void *stack, ...); // 线程创建
int  sys_exec(const char *path, char **argv);
void sys_exit(int code);
```

```c
// scheduler.h
void scheduler_init(void);
void scheduler_tick(void);
void scheduler_yield(void);
void context_switch(task_t *next);
```

**上下文切换关键点**
- 每个 CPU 核一个 TSS，切换任务时更新 TSS 的 `RSP0` 为目标任务的内核栈。
- `switch.S` 中保存/恢复所有 callee-saved 寄存器，切换页表（`mov cr3`）。

### 4.2 虚拟内存

```c
// pmm.h
#define PAGE_SIZE 4096
void pmm_init(u64 mmap_addr, u64 mmap_size, u64 desc_size, u64 desc_ver);
u64 pmm_alloc_frame(void);
void pmm_free_frame(u64 phys);
// pmm_init 内部只回收 EfiConventionalMemory 和 EfiBootServicesCode/Data
// 保留 ACPI NVS, Runtime 区域等。

// vmm.h
void *vmm_map_page(u64 virt, u64 phys, u64 flags);
void vmm_unmap_page(u64 virt);
void vmm_switch_pml4(pml4_t *pml4);

// kheap.h
void *kmalloc(u64 size);
void kfree(void *ptr);
```

### 4.3 VFS

```c
// vfs.h
typedef struct inode { ... } inode_t;
typedef struct file { ... } file_t;
typedef struct fs { ... } fs_t;

int vfs_init(void);
int vfs_mount(const char *path, fs_t *fs, void *data);
int vfs_open(const char *path, int flags, file_t **out);
int vfs_read(file_t *f, void *buf, u64 len);
int vfs_write(file_t *f, const void *buf, u64 len);
int vfs_close(file_t *f);
```

**Ramfs 初始化**
内核启动时解析 `handoff_t->initramfs_phys` 指向的 tar 包，递归创建目录和文件节点，填充 Ramfs。这样 Avian 和 Java 类文件立即可用。

### 4.4 系统调用

`syscall/numbers.h`:
```c
#define SYS_read     0
#define SYS_write    1
#define SYS_open     2
#define SYS_close    3
#define SYS_exit     4
#define SYS_fork     5
#define SYS_exec     6
#define SYS_getpid   7
#define SYS_yield    8
#define SYS_brk      9
#define SYS_mmap     10
#define SYS_munmap   11
#define SYS_clone    12   // 线程创建
#define SYS_futex    13   // 快速用户空间锁

// 图形相关
#define SYS_gop_set_pixel  100
#define SYS_gop_fill_rect  101
#define SYS_gop_draw_text  102
// 注意：初期无 flush，直接写帧缓冲
```

**调用约定** (Linux x86-64 兼容)
- RAX = 系统调用号
- RDI, RSI, RDX, R10, R8, R9 = 参数
- 返回: RAX (负数为 errno)

**syscall 初始化** (内核 M1 完成)
- 写 MSR `LSTAR` 为 `syscall_entry` 地址。
- 配置 `STAR` (用户代码/数据段选择子)。
- 设置 `FMASK` 屏蔽中断标志。

### 4.5 图形子系统

- GOP 帧缓冲通过 `vmm_map_page` 映射到内核虚拟地址空间（写穿/无缓存）。
- 绘图系统调用直接写入该映射，立即显示（无双缓冲）。
- 若后续需要防撕裂，可扩展为双缓冲模式：内核分配后台缓冲，`SYS_gop_flush` 触发拷贝。

---

## 5. Avian 集成方案

### 启动流程
1. 内核 init 进程启动后，`exec("/boot/avian")`。
2. Avian 的 GRND 平台适配层通过 `syscall` 实现内存映射、线程创建（`clone`）、同步（`futex`）、文件 I/O。
3. JIT 编译需要可执行内存：`mmap` 支持 `PROT_EXEC`，`mprotect` 改变页权限。
4. Java 类加载器从 Ramfs 读取 `/boot/classes/` 下的标准库和 `/apps/` 下的应用类。

### Java → 内核绘图桥
```java
public class Graphics {
    public static native void setPixel(int x, int y, int color);
    public static native void fillRect(int x, int y, int w, int h, int color);
    public static native void drawText(int x, int y, String text, int color);
}
```
```c
// Avian native
JNIEXPORT void Java_Graphics_setPixel(jint x, jint y, jint color) {
    syscall(SYS_gop_set_pixel, x, y, color);
}
```

### Avian 移植工作量
- 需要新建 `avian/platform/grnd/`，实现底层系统调用封装。
- 提前分析 Avian 需要的确切系统调用列表，确保内核支持（尤其 `mmap`/`mprotect`/`clone`/`futex`）。

---

## 6. 里程碑

### M1 - 内核引导与基础 (2-3 周)
- [ ] Bootloader 加载内核 ELF + initramfs.tar
- [ ] `handoff_t` 传递
- [ ] ExitBootServices + 临时页表
- [ ] 内核 GDT/TSS/IDT 设置
- [ ] `syscall` MSR 初始化
- [ ] 中断处理框架 (异常 + 时钟)
- [ ] printk (串口)
- [ ] 内核堆 (kmalloc/kfree)

**验收**: 串口输出 "GRND Kernel OK"，正确处理异常。

### M2 - 进程与线程 (3-4 周)
- [ ] 任务结构体 (task_t)
- [ ] 内核线程创建
- [ ] 上下文切换 (switch.S)，每核 TSS 更新
- [ ] 时钟中断 + 轮转调度
- [ ] 用户态切换 (ring3, TSS.RSP0)
- [ ] `fork` / `clone` 基础实现
- [ ] `exec` 加载用户 ELF
- [ ] init 进程 (PID 1)

**验收**: 创建两个用户线程，交替输出，共享地址空间验证 `clone`。

### M3 - 虚拟内存 (3 周)
- [ ] 物理帧分配器（内存类型过滤）
- [ ] 4 级页表管理
- [ ] 进程独立地址空间
- [ ] 缺页处理
- [ ] `brk` / `mmap` (含 PROT_EXEC)

**验收**: 两进程写同一虚拟地址互不干扰。

### M4 - 系统调用完善 (2 周)
- [ ] syscall 表填充
- [ ] 文件 I/O 系统调用骨架 (后期对接 VFS)
- [ ] `futex` 基础 (仅 WAKE/WAIT)
- [ ] errno 机制

**验收**: 用户程序通过 `write` 向串口输出 "hello world"。

### M5 - VFS + Initramfs (3 周)
- [ ] VFS 抽象层
- [ ] Ramfs 实现
- [ ] 从 initramfs.tar 初始化根文件系统
- [ ] 文件描述符表 (per-task)
- [ ] `/dev/console` 设备

**验收**: 用户程序 `open("/apps/HelloWorld.class")` 成功，并可读取内容。

### M6 - Avian 集成 (4-6 周)
- [ ] 构建 Avian GRND 目标
- [ ] 实现平台适配层 (syscall 桥接)
- [ ] Avian 进程启动并加载类
- [ ] 验证 JIT 和基本线程工作

**验收**: `java HelloWorld` 输出正常。

### M7 - Java 应用 (4-6 周)
- [ ] 图形系统调用实现
- [ ] Java Graphics 类
- [ ] 文件管理器
- [ ] 文本编辑器
- [ ] 2D 小游戏

**验收**: 在 GRND 上运行 Java 文件管理器，可使用鼠标操作。

---

## 7. 编译与打包

- **Bootloader**: `x86_64-w64-mingw32-gcc` → PE (`BOOTX64.EFI`)
- **内核**: `x86_64-elf-gcc` → ELF (`kernel.elf`)，链接到 `0xFFFFFFFF80100000`
- **Avian**: 同样用 `x86_64-elf-gcc`
- **Initramfs**: 将 `initramfs/` 目录用脚本打成 tar 包
- **ISO**: 使用 `mkisofs` 生成，目录结构：
  ```
  /EFI/BOOT/BOOTX64.EFI
  /boot/kernel.elf
  /boot/initramfs.tar
  ```

---

## 8. 技术决策记录

| 决策 | 选择 | 理由 |
|------|------|------|
| 线程模型 | `clone` + 共享地址空间 | 满足 JVM 多线程需求 |
| 初始根文件系统 | Initramfs (tar) | 避免写 ISO9660 驱动 |
| 图形输出 | 直接写帧缓冲，无 flush | 初期简单，性能足够 |
| 同步原语 | `futex` 基础 | 用户态锁必需 |
| TSS 管理 | 每 CPU 一个，切换时更新 RSP0 | 实现内核栈自动切换 |
| 物理内存回收 | 只回收 Conventional + BS Code/Data | 避免破坏硬件保留区域 |

---

## 9. 当前状态与下一步

**当前**: GRND 是单文件 UEFI 应用，有 GOP 图形 + 中文字库 + 菜单。

**立即开始**:
1. 重构目录结构。
2. 编写 `handoff.h`。
3. 写最小内核 `kmain` 打印 "OK"。
4. 扩展 Bootloader 加载内核和 initramfs 并跳转。
5. 验证跳转成功，串口输出。
```