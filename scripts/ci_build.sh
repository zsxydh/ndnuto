#!/bin/bash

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

# ci_build.sh - GitHub Actions (ubuntu-latest) 构建链
# 2026-11-08: 从 build_all.py 的远程三段脚本提炼 (本地构建机退役)。
# 与本地构建链完全同源: bootloader(mingw) + 内核(gcc) + 应用(gcc) +
# 宿主自测 13 项(含开机锁屏输出防线) + qbc 编译 + initramfs 重打包 + ISO。
# 用法: bash scripts/ci_build.sh [--release]
#   --release: 打包开机动画 anim.tar (需仓库根存在该文件; 开发版省略)
set -e
trap 'echo "ERROR at line $LINENO: $BASH_COMMAND" >&2' ERR
cd "$(dirname "$0")/.."     # 仓库根
RELEASE=0
if [ "$1" = "--release" ]; then RELEASE=1; fi

echo "================================"
echo " STEP 0: 清理旧构建残留 (保留 .o 供增量编译)"
echo "================================"
rm -rf iso_contents
mkdir -p iso_contents/EFI/BOOT iso_contents/boot
rm -f efi.img grnd.iso grnd2.iso
# 不删 .o —— CI 缓存恢复后增量编译, 只编改过的文件
rm -f bootloader/BOOTX64.EFI bootloader/BOOTX64_fixed.efi
rm -f kernel/kernel.elf kernel/kernel_fixed.elf
echo "  清理完成 (.o 保留供增量)"

echo "================================"
echo " STEP 1: Build GRND Bootloader (PE, mingw)"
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
cp BOOTX64.EFI ../iso_contents/EFI/BOOT/BOOTX64.EFI
cd ..

echo ""
echo "================================"
echo " STEP 2: Build GRND Kernel (ELF64)"
echo "================================"
cd kernel

# 优先用系统 x86_64-linux-gnu-gcc (Ubuntu), 否则 x86_64-elf-gcc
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
  # 12-13 删增量跳过: CI 的 .o 缓存恢复后 mtime 早于新 checkout 的源文件
  # → 永远判断"up to date"跳过重编 → 改动静默丢失 (实锤: #48 的 proc.c
  # 修改未进 ISO, [sk] 字符串 NOT IN ISO)。本地构建机缓存已退役,
  # CI 每次全新 checkout + 清理, 全量编译才正确 (~40s 可接受)。
  # 10-16: 内核全程不保存/恢复 FPU (x87/SSE) 上下文 —— 踩坏用户态 xmm 的隐患。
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
compile proc/kthread.c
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
# 12-12: VM 崩溃在 kmain+0x33 (#UD) —— 直接把 kmain 入口反汇编打进日志比对
echo ""
echo "  ---- kmain disasm (crash at entry+0x33) ----"
echo "  gcc: $($CC --version | head -1)"
$OBJDUMP -d kernel.elf 2>/dev/null | grep -A 30 '<kmain>:' | head -35
echo "  ---- end kmain disasm ----"
cp kernel.elf ../iso_contents/boot/kernel.elf
cd ..

echo ""
echo "================================"
echo " STEP 3: Build user apps + host 自测 + qbc 编译"
echo "================================"
cd apps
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

# 产物回填 initramfs/ (ISO 打包源)
cp qithon.bin ../initramfs/apps/qithon.bin
cp prog_a.bin prog_b.bin ../initramfs/apps/

echo "-- host 自测: 同一份解释器源码在宿主机直接跑脚本"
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
# 10-31 防线: 超时豁免保留 (正常路径无限轮询), 但输出内容必查 ——
# let bug 曾被 '|| true' 吞掉非零退出码直通实机。
qout13=$(timeout 3 ./qtest_host "../initramfs/apps/开机锁屏.jky" 2>&1) || true
echo "$qout13"
if echo "$qout13" | grep -q "运行错误\|语法错误\|加载错误"; then
  echo "BUILD FAIL: 开机锁屏.jky 宿主自测输出含错误 (10-31 防线拦截)"
  exit 1
fi
echo "===== [宿主机自测 13 结束] ====="
echo "===== [宿主机自测 4/4 结束] ====="

echo ""
echo "================================"
echo " STEP 4: 编译 .jky -> .qbc (AST 字节码, 不可读)"
echo "================================"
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
cd ..

echo ""
echo "================================"
echo " STEP 5: 重打包 initramfs.tar (含新 .qbc/.bin)"
echo "================================"
python3 scripts/build_initramfs.py initramfs.tar

echo ""
echo "================================"
echo " STEP 6: Make FAT16 + ISO"
echo "================================"
# 6.1 拷贝 kernel.elf 进 EFI 根 (供 SimpleFileSystemProtocol 打开)
cp iso_contents/boot/kernel.elf iso_contents/EFI/BOOT/kernel.elf

# 6.2 创建 FAT16 (32MB: 放 BOOTX64 + kernel.elf + initramfs 含 ~18MB 字体)
dd if=/dev/zero of=efi.img bs=512 count=65536 2>/dev/null
mkfs.fat -F 16 -n "GRND" -i 0x12345678 efi.img 2>&1 || true

# 6.3 填充 efi.img
mmd -i efi.img ::/EFI  2>/dev/null || true
mmd -i efi.img ::/EFI/BOOT 2>/dev/null || true
mmd -i efi.img ::/boot 2>/dev/null || true
mcopy -i efi.img iso_contents/EFI/BOOT/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
mcopy -i efi.img iso_contents/EFI/BOOT/kernel.elf  ::/EFI/BOOT/kernel.elf
mcopy -i efi.img iso_contents/boot/kernel.elf           ::/boot/kernel.elf
mdir  -i efi.img -s :: || true

# 6.3.5 initramfs.tar 进 efi.img (bootloader 从 \boot\initramfs.tar 读取)
mcopy -i efi.img initramfs.tar ::/boot/initramfs.tar
cp initramfs.tar iso_contents/boot/initramfs.tar
echo "  efi.img /boot 内容:"; mdir -i efi.img ::/boot 2>/dev/null || true

# 6.3.7 开机动画 anim.tar (仅 --release; 开发版不存在则自动跳过)
if [ "$RELEASE" = "1" ] && [ -f anim.tar ]; then
  mcopy -i efi.img anim.tar ::/boot/anim.tar
  cp anim.tar iso_contents/boot/anim.tar
  echo "  anim.tar -> efi.img /boot/ (发布版, 开机动画已打包)"
elif [ "$RELEASE" = "1" ]; then
  echo "WARN: --release 但 anim.tar 不存在, 开机动画跳过"
else
  echo "  开发版: 开机动画跳过"
fi

# 6.3.6 efi.img 放进 iso_contents (xorriso -b 需要它作为 El Torito 启动镜像)
cp efi.img iso_contents/efi.img
ls -la iso_contents/

# 6.4 生成 ISO
xorriso -as mkisofs \
  -iso-level 3 \
  -full-iso9660-filenames \
  -volid "GRND_BOOT" \
  -eltorito-platform efi \
  -b efi.img \
  -no-emul-boot \
  -o grnd2.iso \
  iso_contents 2>&1

echo "  ISO image produced: $(stat -c%s grnd2.iso) bytes"
echo ""
echo "================================"
echo " CI BUILD DONE: grnd2.iso + kernel.elf"
echo "================================"
