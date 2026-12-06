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

"""build_all.py - 一键编译: Bootloader(PE) + Kernel(ELF64) + ISO
在远程 Linux (192.168.2.100) 上执行，下载 grnd2.iso 和 kernel.elf
"""
import paramiko, os, sys, shutil, subprocess

LINUX_HOST = '192.168.101.150'  # 2026-11-08: 宿主 LAN 换到 192.168.101.x, 构建机 ens33 加了该网段别名 (原 192.168.2.100 已不可达)
LINUX_USER = 'zhangky'
LINUX_PASS = '123123'
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REMOTE_DIR = '/home/zhangky/grnd_build'

# ---------- 需要上传到远程的源文件 ----------
BOOTLOADER_FILES = [
    'bootloader/efi_boot.asm',
    'bootloader/boot_main.c',
    'bootloader/loader.c',
    'bootloader/handoff.c',
    'bootloader/handoff_asm.asm',
    'bootloader/bootloader.h',       # 原名 kernel.h
    'bootloader/bootloader_internal.h',
    'bootloader/hzk16.h',
    'bootloader/cursor_data.h',
    'bootloader/font_data.h',
    'bootloader/jpeg.c',             # 8.22: baseline JPEG 解码器 (开机动画)
    'bootloader/jpeg.h',
    'bootloader/anim.c',             # 8.22: 开机动画播放器
    'bootloader/anim.h',
]
KERNEL_FILES = [
    'kernel/main.c',
    'kernel/kernel.ld',
    'kernel/lib/string.c',
    'kernel/lib/string.h',
    'kernel/lib/print.c',
    'kernel/lib/print.h',
    'kernel/arch/x86_64/gdt.c',
    'kernel/arch/x86_64/gdt.h',
    'kernel/arch/x86_64/idt.c',
    'kernel/arch/x86_64/idt.h',
    'kernel/arch/x86_64/isr.c',
    'kernel/arch/x86_64/isr.h',
    'kernel/arch/x86_64/isr_stub.S',
    'kernel/arch/x86_64/paging.c',
    'kernel/arch/x86_64/paging.h',
    'kernel/fb/fb.c',
    'kernel/fb/fb.h',
    'kernel/fb/font.c',
    'kernel/fb/font.h',
    'kernel/fb/hzk16.h',
    'kernel/fb/jpeg.c',             # 10-16: baseline JPEG 解码器 (锁屏壁纸, 从 bootloader 移植)
    'kernel/fb/jpeg.h',
    'kernel/fb/wallpaper.c',        # 10-16: 锁屏壁纸 (解码 + 贴图 + 时钟)
    'kernel/fb/wallpaper.h',
    'kernel/drivers/rtc.c',         # 10-16: CMOS RTC (锁屏时钟)
    'kernel/drivers/rtc.h',
    'kernel/fb/beam_data.h',
    'kernel/drivers/ps2.c',
    'kernel/drivers/ps2.h',
    'kernel/drivers/ide.c',
    'kernel/drivers/ide.h',
    'kernel/drivers/pci.c',
    'kernel/drivers/pci.h',
    'kernel/drivers/svga.c',
    'kernel/drivers/svga.h',
    'kernel/drivers/virtio_gpu.c',   # 8.19: virtio-gpu 驱动 (QEMU)
    'kernel/drivers/virtio_gpu.h',
    'kernel/mm/kheap.c',
    'kernel/mm/kheap.h',
    'kernel/mm/pmm.c',
    'kernel/mm/pmm.h',
    'kernel/mm/vmm.c',
    'kernel/mm/vmm.h',
    'kernel/proc/proc.c',
    'kernel/proc/proc.h',
    'kernel/proc/syscall_entry.S',
    'kernel/wm/wm.c',
    'kernel/wm/wm.h',
    'kernel/fs/ramfs.c',
    'kernel/fs/ramfs.h',
    'kernel/fs/fat16.c',
    'kernel/fs/fat16.h',
]
APPS_FILES = [
    'apps/prog_a.c',
    'apps/prog_b.c',
    'apps/qithon.c',
    'apps/user.ld',
    'initramfs/apps/demo.jky',           # qithon 演示脚本 (宿主机自测也要用)
    'initramfs/apps/文件管理器.jky',     # 阶段 6: 文件管理器 (宿主机自测也要用)
    'initramfs/apps/文件查看器.jky',     # 阶段 8: 文件查看器
    'initramfs/apps/UAC.jky',              # 9a (8.23 续): UAC 安全界面 (提权)
    'initramfs/apps/开机锁屏.jky',
    'initramfs/apps/桌面.jky',           # 阶段 8 桌面 (安全模式下拉起链需要)
    'initramfs/apps/登录.jky',            # 9a (8.23): 开机登录界面
    'initramfs/apps/锁屏.jky',            # 9a (8.23): 锁屏
    'initramfs/apps/用户管理.jky',         # 9a (8.23): 管理员用户管理
    'initramfs/apps/UAC.jky',              # 9a (8.23 续): UAC 安全界面 (提权)
    'initramfs/etc/用户.jky',             # 9a (8.23): 用户表种子
    'initramfs/apps/记事本.jky',           # 阶段 8.7: 记事本 (宿主机自测也要用)
    'initramfs/apps/演示应用.jky',           # 阶段 8.8: .jui 加载演示
    'initramfs/apps/演示界面.jui',           # 阶段 8.8: .jui 界面文件 (加密容器)
    'initramfs/apps/文件管理器界面.jui',     # 8.16: 内置应用 UI 全部 JUI 化 (tools/ui/*.juit 源文本)
    'initramfs/apps/文件查看器界面.jui',
    'initramfs/apps/记事本界面.jui',
    'initramfs/apps/终端界面.jui',
    'initramfs/apps/设置界面.jui',
    'initramfs/apps/任务管理器界面.jui',
    'initramfs/apps/登录界面.jui',          # 9a (8.23): 登录/锁屏/用户管理界面
    'initramfs/apps/锁屏界面.jui',
    'initramfs/apps/用户管理界面.jui',
    'initramfs/apps/UAC界面.jui',            # 9a 续: UAC 安全界面
    'initramfs/apps/设置.jky',               # 阶段 8.8: 设置应用
    'initramfs/apps/任务管理器.jky',           # 阶段 8.9: 任务管理器
    'initramfs/apps/终端.jky',               # 阶段 8.11: Linux 风格终端
    'initramfs/apps/文件管理器.jkl',     # 阶段 8: 桌面快捷方式 (一行=目标 .qbc 路径)
    'initramfs/apps/文件查看器.jkl',     # 阶段 8: 桌面快捷方式
    'initramfs/apps/记事本.jkl',         # 阶段 8.7: 记事本快捷方式
    'initramfs/apps/演示应用.jkl',       # 阶段 8.8: 演示应用快捷方式
    'initramfs/apps/设置.jkl',           # 阶段 8.8: 设置快捷方式
    'initramfs/apps/任务管理器.jkl',       # 阶段 8.9: 任务管理器快捷方式
    'initramfs/apps/终端.jkl',           # 阶段 8.11: 终端快捷方式
]
COMMON_FILES = [
    'include/handoff.h',
]
ROOT_FILES = [
    'initramfs.tar',      # 由 scripts/build_initramfs.py 生成为仓库根目录 initramfs.tar
]

# ---------- 远程构建脚本: 用户程序 (flat binary @0x400000, 多页) ----------
BUILD_APPS_SH = r'''#!/bin/bash
set -e
cd ''' + REMOTE_DIR + r'''/apps
CC=x86_64-linux-gnu-gcc
UFLAGS="-ffreestanding -fno-pie -no-pie -fno-stack-protector -fno-builtin -nostdlib -mno-red-zone -fno-asynchronous-unwind-tables -O2 -fno-strict-aliasing"
for P in a b; do
  echo "-- build apps/prog_$P.c"
  $CC $UFLAGS -T user.ld prog_$P.c -o prog_$P.elf
  x86_64-linux-gnu-objcopy -O binary prog_$P.elf prog_$P.bin
  SZ=$(stat -c%s prog_$P.bin)
  echo "  prog_$P.bin: $SZ bytes"
done

echo "-- build apps/qithon.c (qithon 运行时, 多页大程序)"
$CC $UFLAGS -T user.ld qithon.c -o qithon.elf
x86_64-linux-gnu-objcopy -O binary qithon.elf qithon.bin
SZ=$(stat -c%s qithon.bin)
echo "  qithon.bin: $SZ bytes (代码区文件尺寸上限 786432)"
if [ "$SZ" -gt 786432 ]; then
  echo "ERROR: qithon.bin too big ($SZ > 786432)"
  exit 1
fi

echo "-- host 自测: 同一份解释器源码在宿主机直接跑脚本 (输出供与实机串口对照)"
gcc -DQITHON_HOST_TEST -O1 -Wall qithon.c -o qtest_host
echo "===== [qithon 宿主机自测 1/4: demo.jky] ====="
./qtest_host ../initramfs/apps/demo.jky
echo "===== [宿主机自测 1/4 结束] ====="
echo "===== [qithon 宿主机自测 2/4: 文件管理器.jky] ====="
./qtest_host "../initramfs/apps/文件管理器.jky"
echo "===== [宿主机自测 2/4 结束] ====="
echo "===== [qithon 宿主机自测 3/4: 文件查看器.jky] ====="
./qtest_host "../initramfs/apps/文件查看器.jky"
echo "===== [宿主机自测 3/4 结束] ====="
echo "===== [qithon 宿主机自测 4/4: 桌面.jky] ====="
./qtest_host "../initramfs/apps/桌面.jky"
echo "===== [宿主机自测 4 结束] ====="
echo "===== [qithon 宿主机自测 5/5: 记事本.jky] ====="
./qtest_host "../initramfs/apps/记事本.jky"
echo "===== [宿主机自测 5 结束] ====="
echo "===== [qithon 宿主机自测 6: 演示应用.jky (.jui 解析链)] ====="
./qtest_host "../initramfs/apps/演示应用.jky"
echo "===== [宿主机自测 6 结束] ====="
echo "===== [qithon 宿主机自测 7: 终端.jky] ====="
./qtest_host "../initramfs/apps/终端.jky"
echo "===== [宿主机自测 7 结束] ====="
echo "===== [qithon 宿主机自测 8: 任务管理器.jky] ====="
./qtest_host "../initramfs/apps/任务管理器.jky"
echo "===== [宿主机自测 8 结束] ====="
echo "===== [qithon 宿主机自测 9 (9a): 登录.jky] ====="
./qtest_host "../initramfs/apps/登录.jky"
echo "===== [宿主机自测 9 结束] ====="
echo "===== [qithon 宿主机自测 10 (9a): 锁屏.jky] ====="
./qtest_host "../initramfs/apps/锁屏.jky"
echo "===== [宿主机自测 10 结束] ====="
echo "===== [qithon 宿主机自测 11 (9a): 用户管理.jky] ====="
./qtest_host "../initramfs/apps/用户管理.jky"
echo "===== [宿主机自测 11 结束] ====="
echo "===== [qithon 宿主机自测 12 (9a): UAC.jky] ====="
./qtest_host "../initramfs/apps/UAC.jky"
echo "===== [宿主机自测 12 结束] ====="
echo "===== [qithon 宿主机自测 13 (8.23d): 开机锁屏.jky (锁屏轮询不退出属预期, 3s 超时) ====="
# 10-31 防线: 原 'timeout 3 ... || true' 曾掩盖运行错误 (let 未定义变量
# 直接过构建进实机 -> 开机锁屏秒崩 -> idle_hook 拉登录, 用户看到"直接
# 进登录/锁屏拉不开")。超时豁免保留 (正常路径无限轮询), 但输出内容必查。
qout13=$(timeout 3 ./qtest_host "../initramfs/apps/开机锁屏.jky" 2>&1) || true
echo "$qout13"
if echo "$qout13" | grep -q "运行错误\|语法错误\|加载错误"; then
  echo "BUILD FAIL: 开机锁屏.jky 宿主自测输出含错误 (10-31 防线拦截)"
  exit 1
fi
echo "===== [宿主机自测 13 结束] ====="
echo "===== [宿主机自测 4/4 结束] ====="

echo "-- 阶段 8: 编译 .jky -> .qbc (AST 字节码, 不可读)"
./qtest_host ../initramfs/apps/demo.jky --compile ../initramfs/apps/demo.qbc
./qtest_host "../initramfs/apps/文件管理器.jky" --compile "../initramfs/apps/文件管理器.qbc"
./qtest_host "../initramfs/apps/文件查看器.jky" --compile "../initramfs/apps/文件查看器.qbc"
./qtest_host "../initramfs/apps/桌面.jky" --compile "../initramfs/apps/桌面.qbc"
./qtest_host "../initramfs/apps/记事本.jky" --compile "../initramfs/apps/记事本.qbc"
./qtest_host "../initramfs/apps/演示应用.jky" --compile "../initramfs/apps/演示应用.qbc"
./qtest_host "../initramfs/apps/设置.jky" --compile "../initramfs/apps/设置.qbc"
./qtest_host "../initramfs/apps/任务管理器.jky" --compile "../initramfs/apps/任务管理器.qbc"
./qtest_host "../initramfs/apps/终端.jky" --compile "../initramfs/apps/终端.qbc"
./qtest_host "../initramfs/apps/登录.jky" --compile "../initramfs/apps/登录.qbc"
./qtest_host "../initramfs/apps/锁屏.jky" --compile "../initramfs/apps/锁屏.qbc"
./qtest_host "../initramfs/apps/用户管理.jky" --compile "../initramfs/apps/用户管理.qbc"
./qtest_host "../initramfs/apps/UAC.jky" --compile "../initramfs/apps/UAC.qbc"
./qtest_host "../initramfs/apps/开机锁屏.jky" --compile "../initramfs/apps/开机锁屏.qbc"

echo APPS_BUILD_DONE
'''

# ---------- 远程构建脚本 ----------
BUILD_SH = r"""#!/bin/bash
set -e
cd """ + REMOTE_DIR + r"""

echo "================================"
echo " STEP 0: 清理旧构建残留 (旧 .o/旧 ELF 防止混入新产物)"
echo "================================"
rm -rf iso_contents
mkdir -p iso_contents/EFI/BOOT iso_contents/boot
rm -f efi.img grnd.iso
find bootloader kernel -name '*.o' -delete
rm -f bootloader/BOOTX64.EFI bootloader/BOOTX64_fixed.efi
rm -f kernel/kernel.elf kernel/kernel_fixed.elf
echo "  清理完成 (残留 .o 数: $(find bootloader kernel -name '*.o' | wc -l))"

echo "================================"
echo " STEP 1: Build GRND Bootloader (PE)"
echo "================================"

cd bootloader
echo "-- 1a: nasm efi_boot.asm -> efi_boot.o"
nasm -f win64 efi_boot.asm -o efi_boot.o

echo "-- 1b: gcc boot_main.c (mingw)"
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c boot_main.c -o boot_main.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include \
  2>&1 | grep -v "^$" || true

echo "-- 1b2: gcc jpeg.c + anim.c (开机动画, -O2)"
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c jpeg.c -o jpeg.o -O2 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include \
  2>&1 | grep -v "^$" || true
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c anim.c -o anim.o -O2 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include \
  2>&1 | grep -v "^$" || true

echo "-- 1c: gcc loader.c"
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c loader.c -o loader.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include \
  2>&1 | grep -v "^$" || true

echo "-- 1d: gcc handoff.c"
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c handoff.c -o handoff.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include \
  2>&1 | grep -v "^$" || true

echo "-- 1e: ld BOOTX64.EFI"
x86_64-w64-mingw32-ld -m i386pep \
  --image-base 0x10000 \
  --subsystem 10:10 \
  --entry efi_main \
  -o BOOTX64.EFI \
  efi_boot.o boot_main.o jpeg.o anim.o loader.o handoff.o 2>&1

x86_64-w64-mingw32-objcopy --set-section-flags .bss=alloc,load,data,contents \
  BOOTX64.EFI BOOTX64_fixed.efi 2>&1 && mv BOOTX64_fixed.efi BOOTX64.EFI
echo "  BOOTX64.EFI: $(stat -c%s BOOTX64.EFI) 字节"
cp BOOTX64.EFI """ + REMOTE_DIR + r"""/iso_contents/EFI/BOOT/BOOTX64.EFI
cd ..

echo ""
echo "================================"
echo " STEP 2: Build GRND Kernel (ELF64)"
echo "================================"
cd kernel

# 优先用系统 x86_64-linux-gnu-gcc (Ubuntu)，否则 x86_64-elf-gcc
if command -v x86_64-linux-gnu-gcc >/dev/null 2>&1; then
  CC=x86_64-linux-gnu-gcc
  LD=x86_64-linux-gnu-ld
  OBJCOPY=x86_64-linux-gnu-objcopy
  OBJDUMP=x86_64-linux-gnu-objdump
elif command -v x86_64-elf-gcc >/dev/null 2>&1; then
  CC=x86_64-elf-gcc
  LD=x86_64-elf-ld
  OBJCOPY=x86_64-elf-objcopy
  OBJDUMP=x86_64-elf-objdump
else
  echo "ERROR: no x86_64 cross-compiler found (need x86_64-linux-gnu-gcc or x86_64-elf-gcc)"
  exit 1
fi
echo "  using CC=$CC  LD=$LD"

CFLAGS="-ffreestanding -fno-pie -fno-stack-protector -fno-builtin \
-nostdlib -O2 -fno-strict-aliasing -Wall -fno-asynchronous-unwind-tables -mcmodel=large \
-mno-red-zone -fno-pic -I ../include"

OBJS=""
compile() {
  local src="$1"
  local obj="${src%.*}.o"
  local extra=""
  # 10-16: 内核全程不保存/恢复 FPU (x87/SSE) 上下文 —— 踩坏用户态 xmm 的隐患。
  # (实测既有内核 font.o=263 / isr.o=96 / wm.o=40 ... 已含大量 SSE, 属存量问题;
  #  这里至少保证本次新增的解码/壁纸代码不新增 SSE。)
  # jpeg.c / wallpaper.c 在 -O2 下会被 gcc 自动向量化出 pxor/movaps/movups/paddb,
  # 故这两个文件单独禁向量寄存器 (实测加后 SSE 数 11->0 / 4->0, 产物字节一致)。
  if [[ "$src" == "fb/jpeg.c" || "$src" == "fb/wallpaper.c" ]]; then
    extra="-mgeneral-regs-only"
  fi
  if [[ "$src" == *.S ]] || [[ "$src" == *.s ]]; then
    echo "-- nasm $src -> $obj"
    nasm -f elf64 "$src" -o "$obj"
  else
    echo "-- $CC $src -> $obj"
    $CC $CFLAGS $extra -c "$src" -o "$obj"
  fi
  OBJS="$OBJS $obj"
}

compile main.c
compile lib/string.c
compile lib/print.c
compile arch/x86_64/gdt.c
compile arch/x86_64/idt.c
compile arch/x86_64/isr.c
compile arch/x86_64/isr_stub.S
compile arch/x86_64/paging.c
compile fb/fb.c
compile fb/font.c
compile fb/jpeg.c         # 10-16: JPEG 解码器 (锁屏壁纸)
compile fb/wallpaper.c    # 10-16: 锁屏壁纸 + 时钟
compile drivers/ps2.c
compile drivers/rtc.c     # 10-16: CMOS RTC (锁屏时钟)
compile drivers/ide.c
compile drivers/pci.c
compile drivers/svga.c
compile drivers/virtio_gpu.c
compile mm/kheap.c
compile mm/pmm.c
compile mm/vmm.c
compile proc/proc.c
compile proc/syscall_entry.S
compile wm/wm.c
compile fs/ramfs.c
compile fs/fat16.c

echo "-- ld kernel.elf (link at 0xFFFFFFFF80100000)"
$LD -n -T kernel.ld -o kernel.elf $OBJS

echo "  kernel.elf: $(stat -c%s kernel.elf) 字节"
echo ""
file kernel.elf
echo ""
echo "  Sections:"
$OBJCOPY -O binary --only-section=.text kernel.elf /dev/null 2>&1 || true
$OBJDUMP -h kernel.elf 2>&1 | head -20 || true
cp kernel.elf """ + REMOTE_DIR + r"""/iso_contents/boot/kernel.elf
cd ..

echo ""
echo "================================"
echo " STEP 3: Make FAT16 + ISO"
echo "================================"

# 3.1 拷贝 kernel.elf 进 EFI 根 (供 SimpleFileSystemProtocol 打开)
cp iso_contents/boot/kernel.elf iso_contents/EFI/BOOT/kernel.elf

# 3.2 创建 FAT16 (32MB: 放 BOOTX64 + kernel.elf + initramfs 含 ~18MB 字体)
dd if=/dev/zero of=efi.img bs=512 count=65536 2>/dev/null
mkfs.fat -F 16 -n "GRND" -i 0x12345678 efi.img 2>&1 || true

# 3.3 填充 efi.img: /EFI/BOOT/BOOTX64.EFI + /EFI/BOOT/kernel.elf
mmd -i efi.img ::/EFI  2>/dev/null || true
mmd -i efi.img ::/EFI/BOOT 2>/dev/null || true
mmd -i efi.img ::/boot 2>/dev/null || true
mcopy -i efi.img iso_contents/EFI/BOOT/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
mcopy -i efi.img iso_contents/EFI/BOOT/kernel.elf  ::/EFI/BOOT/kernel.elf
mcopy -i efi.img iso_contents/boot/kernel.elf           ::/boot/kernel.elf
mdir  -i efi.img -s :: || true

# 3.3.5 把 initramfs.tar 打进 efi.img (bootloader 从 \boot\initramfs.tar 读取)
mcopy -i efi.img initramfs.tar ::/boot/initramfs.tar
cp initramfs.tar iso_contents/boot/initramfs.tar
echo "  efi.img /boot 内容:"; mdir -i efi.img ::/boot 2>/dev/null || true

# 3.3.7 开机动画 anim.tar (8.22: 仅 --release 上传; 开发版不存在则自动跳过,
#      bootloader 打不开 \boot\anim.tar 即秒进内核 —— 零代码 if)
if [ -f anim.tar ]; then
  mcopy -i efi.img anim.tar ::/boot/anim.tar
  cp anim.tar iso_contents/boot/anim.tar
  echo "  anim.tar -> efi.img /boot/ (发布版, 开机动画已打包)"
else
  echo "  anim.tar 不存在, 开机动画跳过 (开发版)"
fi

# 3.3.6 把 efi.img 放进 iso_contents (xorriso -b 需要它作为 El Torito 启动镜像)
cp efi.img iso_contents/efi.img
ls -la iso_contents/

# 3.4 生成 ISO
xorriso -as mkisofs \
  -iso-level 3 \
  -full-iso9660-filenames \
  -volid "GRND_BOOT" \
  -eltorito-platform efi \
  -b efi.img \
  -no-emul-boot \
  -o grnd.iso \
  iso_contents/ 2>&1

echo ""
echo "================ BUILD DONE ================"
ls -la grnd.iso kernel/kernel.elf bootloader/BOOTX64.EFI
echo ""
echo "ISO 结构 (内置文件):"
xorriso -indev grnd.iso -ls 2>&1 | head -30 || true
"""

def pack_anim_tar():
    """8.22: 发布版开机动画打包: 113 帧 baseline JPEG (字典序=播放序) -> USTAR tar"""
    import tarfile
    src = os.path.join(ROOT, 'start ico', 'start1_压缩')
    out = os.path.join(ROOT, '.temp', 'anim.tar')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    files = sorted(f for f in os.listdir(src) if f.lower().endswith('.jpg'))
    if len(files) < 100:
        print(f'  [WARN] 动画帧仅 {len(files)} 张, 素材目录异常?')
    with tarfile.open(out, 'w', format=tarfile.USTAR_FORMAT) as tf:
        for f in files:
            tf.add(os.path.join(src, f), arcname=f)
    print(f'  [anim] {len(files)} 帧 -> {out} ({os.path.getsize(out)} B)')
    return out


def main():
    release = '--release' in sys.argv
    ssh = paramiko.SSHClient()
    ssh.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    print(f"连接 {LINUX_HOST}..." + ("（发布版：含开机动画）" if release else "（开发版）"))
    ssh.connect(LINUX_HOST, username=LINUX_USER, password=LINUX_PASS, timeout=15)

    # 创建远程目录
    for d in [REMOTE_DIR,
              f'{REMOTE_DIR}/bootloader',
              f'{REMOTE_DIR}/kernel',
              f'{REMOTE_DIR}/kernel/lib',
              f'{REMOTE_DIR}/kernel/arch',
              f'{REMOTE_DIR}/kernel/arch/x86_64',
              f'{REMOTE_DIR}/kernel/fb',
              f'{REMOTE_DIR}/kernel/drivers',
              f'{REMOTE_DIR}/kernel/mm',
              f'{REMOTE_DIR}/kernel/proc',
              f'{REMOTE_DIR}/kernel/wm',
              f'{REMOTE_DIR}/kernel/fs',
              f'{REMOTE_DIR}/apps',
              f'{REMOTE_DIR}/include',
              f'{REMOTE_DIR}/initramfs',
              f'{REMOTE_DIR}/initramfs/apps',
              f'{REMOTE_DIR}/iso_contents',
              f'{REMOTE_DIR}/iso_contents/EFI',
              f'{REMOTE_DIR}/iso_contents/EFI/BOOT',
              f'{REMOTE_DIR}/iso_contents/boot']:
        ssh.exec_command(f'mkdir -p {d}')[1].read()

    # 上传文件 (initramfs.tar 稍后单独传: 需先编译用户程序并重打包)
    print("\n上传源文件...")
    sftp = ssh.open_sftp()
    all_files = list(BOOTLOADER_FILES) + list(KERNEL_FILES) + \
                list(COMMON_FILES) + list(APPS_FILES)
    for f in all_files:
        local = os.path.join(ROOT, f)
        remote = f'{REMOTE_DIR}/{f}'
        if os.path.exists(local):
            # 确保父目录
            try: sftp.mkdir(os.path.dirname(remote))
            except: pass
            sftp.put(local, remote)
            print(f"  {f} ({os.path.getsize(local)} B)")
        else:
            print(f"  [SKIP] {f} 不存在")
    # anim.tar 生命周期由本次构建模式决定: 开发版清远程残留防误打包,
    # 发布版上传覆盖 (远程脚本不清理 —— STEP 0 若 rm 会把刚上传的删掉)
    if release:
        anim_local = pack_anim_tar()
        sftp.put(anim_local, f'{REMOTE_DIR}/anim.tar')
        print(f"  anim.tar -> {REMOTE_DIR}/anim.tar (发布版开机动画)")
    else:
        sftp.close()
        ssh.exec_command(f'rm -f {REMOTE_DIR}/anim.tar')[1].read()
        print(f"  anim.tar: 开发版, 清除远程残留")
        sftp = ssh.open_sftp()
    sftp.close()

    # ---- 阶段 A: 远程编译用户程序 -> flat binary ----
    print("\n====== 阶段 A: 编译用户程序 ======")
    apps_sh = os.path.join(ROOT, 'scripts', '_apps_gen.sh')
    with open(apps_sh, 'w', newline='\n') as f:
        f.write(BUILD_APPS_SH)
    sftp = ssh.open_sftp()
    sftp.put(apps_sh, f'{REMOTE_DIR}/build_apps.sh')
    sftp.chmod(f'{REMOTE_DIR}/build_apps.sh', 0o755)
    sftp.close()
    try: os.remove(apps_sh)
    except: pass

    stdin, stdout, stderr = ssh.exec_command(
        f'cd {REMOTE_DIR} && bash build_apps.sh 2>&1', timeout=300)
    apps_out = stdout.read().decode('utf-8', errors='replace')
    print(apps_out)
    if 'APPS_BUILD_DONE' not in apps_out:
        print("用户程序编译失败, 中止")
        ssh.close()
        return 1

    # 下载用户程序 -> 本地 build/ + initramfs/apps/ (供 initramfs 重打包)
    sftp = ssh.open_sftp()
    for p in ['a', 'b']:
        rbin = f'{REMOTE_DIR}/apps/prog_{p}.bin'
        lbin = os.path.join(ROOT, 'build', f'prog_{p}.bin')
        try: os.remove(lbin)
        except: pass
        sftp.get(rbin, lbin)
        dst = os.path.join(ROOT, 'initramfs', 'apps', f'prog_{p}.bin')
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(lbin, 'rb') as fi, open(dst, 'wb') as fo:
            fo.write(fi.read())
        print(f"  prog_{p}.bin -> build/ + initramfs/apps/ ({os.path.getsize(lbin)} B)")
    # qithon 运行时 (大程序, 打进 initramfs 供内核启动)
    rbin = f'{REMOTE_DIR}/apps/qithon.bin'
    lbin = os.path.join(ROOT, 'build', 'qithon.bin')
    try: os.remove(lbin)
    except: pass
    sftp.get(rbin, lbin)
    dst = os.path.join(ROOT, 'initramfs', 'apps', 'qithon.bin')
    with open(lbin, 'rb') as fi, open(dst, 'wb') as fo:
        fo.write(fi.read())
    print(f"  qithon.bin -> build/ + initramfs/apps/ ({os.path.getsize(lbin)} B)")

    # 阶段 8: 下载 .qbc 字节码 (远程编译生成)
    for qbc in ['demo.qbc', '文件管理器.qbc', '文件查看器.qbc', '桌面.qbc', '记事本.qbc', '演示应用.qbc', '设置.qbc', '任务管理器.qbc', '终端.qbc', '登录.qbc', '锁屏.qbc', '用户管理.qbc', 'UAC.qbc', '开机锁屏.qbc']:
        rb = f'{REMOTE_DIR}/initramfs/apps/{qbc}'
        lb = os.path.join(ROOT, 'initramfs', 'apps', qbc)
        try:
            sftp.get(rb, lb)
            print(f"  {qbc} -> initramfs/apps/ ({os.path.getsize(lb)} B)")
        except Exception as e:
            print(f"  [WARN] {qbc} 下载失败: {e}")
    sftp.close()

    # ---- 10-31: 锁屏全版本保留 (用户要求"启动默认开锁屏") ----
    # 10-16 原设计: 开发版删 开机锁屏.qbc 跳过锁屏直接登录 (照抄 anim.tar
    # "存在即启用" 哲学)。10-31 用户明确要求锁屏是标准启动流程 (let 崩溃
    # bug 修复后锁屏体验恢复), 开发版不再移除; 内核侧仍保留创建失败回退
    # 登录的兜底 (防 initramfs 损坏)。
    if release:
        print("  发布版: 保留 开机锁屏.qbc (含开机动画)")
    else:
        print("  开发版: 保留 开机锁屏.qbc (10-31 起锁屏为标准启动流程)")

    # ---- 阶段 7: 拷字体进 initramfs/boot/font.ttf (优先雅黑 msyh.ttc, 回退黑体 simhei.ttf)
    print("\n====== 阶段 7: 字体准备 ======")
    font_dst = os.path.join(ROOT, 'initramfs', 'boot', 'font.ttf')
    os.makedirs(os.path.dirname(font_dst), exist_ok=True)
    font_src = None
    for cand in [r'C:\Windows\Fonts\msyh.ttc', r'C:\Windows\Fonts\simhei.ttf']:
        if os.path.exists(cand):
            font_src = cand; break
    if font_src:
        shutil.copy2(font_src, font_dst)
        print(f"  字体: {font_src} -> initramfs/boot/font.ttf ({os.path.getsize(font_dst)} B)")
    else:
        print("  [WARN] 未找到字体 (msyh.ttc/simhei.ttf), font 引擎将回落 hzk16")
        try: os.remove(font_dst)
        except: pass

    # ---- 阶段 B: 本地重打包 initramfs (含用户程序 + 字体) 并上传 ----
    print("\n====== 阶段 B: 重打包 initramfs ======")
    r = subprocess.run([sys.executable,
                        os.path.join(ROOT, 'scripts', 'build_initramfs.py')],
                       capture_output=True, text=True)
    print(r.stdout)
    if r.returncode != 0:
        print("initramfs 打包失败:", r.stderr)
        ssh.close()
        return 1

    sftp = ssh.open_sftp()
    sftp.put(os.path.join(ROOT, 'initramfs.tar'), f'{REMOTE_DIR}/initramfs.tar')
    print(f"  initramfs.tar 已上传 ({os.path.getsize(os.path.join(ROOT, 'initramfs.tar'))} B)")
    sftp.close()

    # ---- 阶段 C: 远程主构建 ----
    # 上传构建脚本
    print("\n====== 阶段 C: 远程主构建 ======")
    script_path = os.path.join(ROOT, 'scripts', '_build_gen.sh')
    with open(script_path, 'w', newline='\n') as f:
        f.write(BUILD_SH)
    sftp = ssh.open_sftp()
    sftp.put(script_path, f'{REMOTE_DIR}/build.sh')
    sftp.chmod(f'{REMOTE_DIR}/build.sh', 0o755)
    sftp.close()
    try: os.remove(script_path)
    except: pass

    # 执行构建
    stdin, stdout, stderr = ssh.exec_command(
        f'cd {REMOTE_DIR} && bash build.sh 2>&1',
        timeout=600)
    for line in iter(stdout.readline, ''):
        safe = line.encode('utf-8', errors='replace').decode('utf-8', errors='replace')
        print(safe, end='')
    err = stderr.read().decode('utf-8', errors='replace')
    if err:
        print(f"\n--- STDERR ---\n{err}")

    # 下载产物
    print("\n下载产物...")
    os.makedirs(os.path.join(ROOT, 'build'), exist_ok=True)
    sftp = ssh.open_sftp()
    downloads = [
        (f'{REMOTE_DIR}/grnd.iso',         os.path.join(ROOT, 'build', 'grnd2.iso')),
        (f'{REMOTE_DIR}/kernel/kernel.elf', os.path.join(ROOT, 'build', 'kernel.elf')),
        (f'{REMOTE_DIR}/bootloader/BOOTX64.EFI',
                                           os.path.join(ROOT, 'build', 'BOOTX64.EFI')),
    ]
    for remote_file, local_file in downloads:
        try:
            if os.path.exists(local_file):
                try: os.remove(local_file)
                except PermissionError: local_file = local_file + '.new'
            sftp.get(remote_file, local_file)
            sz = os.path.getsize(local_file)
            print(f"  OK {os.path.basename(local_file)}: {sz} B")
        except Exception as e:
            print(f"  FAIL {remote_file}: {e}")
    sftp.close()

    # 同步到桌面(覆盖, 不备份) — 用户约定: 编译完的产物统一扔桌面方便管理
    # 用 USERPROFILE 环境变量定位真实用户目录(本机用户目录不在 C 盘, 在 D:\Users\zhangky)
    try:
        user_profile = os.environ.get('USERPROFILE') or os.path.expanduser('~')
        desktop_iso = os.path.join(user_profile, 'Desktop', 'grnd2.iso')
        local_iso = os.path.join(ROOT, 'build', 'grnd2.iso')
        if os.path.exists(local_iso):
            shutil.copy2(local_iso, desktop_iso)
            print(f"  桌面镜像: {desktop_iso} ({os.path.getsize(desktop_iso)} B)")
        else:
            print("  [WARN] 未找到本地 grnd2.iso, 跳过桌面同步")
    except Exception as e:
        print(f"  [WARN] 复制到桌面失败: {e}")

    ssh.close()
    print("\n完成!")

if __name__ == '__main__':
    main()

