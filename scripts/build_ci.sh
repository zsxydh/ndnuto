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

# ============================================================
# build_ci.sh - NDNUTO 云端流水线构建脚本 (Gitee Go, 2026-10-17)
#
# 与 scripts/build_all.py (本地 Linux 构建机腿) 产出完全一致:
# apps 编译 + qithon 宿主自测 + .qbc + initramfs.tar +
# bootloader(PE) + kernel(ELF) + efi.img + grnd.iso
#
# 差异适配 (CI 环境 vs Ubuntu 构建机):
#   1. 构建环境是 x86_64 Linux 容器: 内核直接本机 gcc 编,
#      通过 /tmp/cibin 符号链接把 x86_64-linux-gnu-* 系列命令
#      映射到本机 gcc/ld/objcopy —— build 命令与 Ubuntu 腿零差异。
#   2. 交叉依赖 (mingw/nasm/xorriso/mtools/python3) 幂等安装,
#      兼容 CentOS 8 (Gitee Go 基础镜像, EOL 需切 vault 源)
#      与 Ubuntu/Debian 两种环境。
#   3. 字体 initramfs/boot/font.ttf 已入 git (不再依赖 Windows 系统字体)。
#   4. RELEASE 环境变量: true=打包 anim.tar+保留开机锁屏 (发布版);
#      其他=开发版 (无动画无锁屏, 直接进登录)。
#
# 用法 (仓库根目录):
#   bash scripts/build_ci.sh                 # 开发版
#   RELEASE=true bash scripts/build_ci.sh    # 发布版
# 产物: dist/grnd2.iso + dist/kernel.elf + dist/BOOTX64.EFI
# ============================================================
set -e
cd "$(dirname "$0")/.."

echo "CI 构建环境:"
cat /etc/os-release 2>/dev/null | head -2 || true
gcc --version | head -1

# ---------- 0. 依赖 (幂等) ----------
NEED_PKGS=""
command -v nasm      >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS nasm"
command -v xorriso   >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS xorriso"
command -v mcopy     >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS mtools"
command -v mkfs.fat  >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS dosfstools"
command -v python3   >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS python3"
command -v make      >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS make"

if [ -n "$NEED_PKGS" ] || ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
  echo "安装缺失依赖:$NEED_PKGS (+ mingw 交叉编译器)"
  if grep -qE 'centos|CentOS' /etc/os-release 2>/dev/null; then
    # CentOS 8 EOL: mirrorlist 已死, 切 vault 存档源 (Gitee Go 基础镜像)
    sed -i -e 's|^mirrorlist=|#mirrorlist=|g' \
           -e 's|^#baseurl=http://mirror.centos.org|baseurl=http://vault.centos.org|g' \
           /etc/yum.repos.d/CentOS-*.repo 2>/dev/null || true
    # CentOS/EPEL 的 mingw 包名: mingw64-gcc (Ubuntu 是 gcc-mingw-w64-x86-64)
    YUM_PKGS="$NEED_PKGS mingw64-gcc"
    yum install -y -q $YUM_PKGS || {
      yum install -y -q epel-release 2>/dev/null || true
      yum install -y -q $YUM_PKGS
    }
  else
    # Ubuntu/Debian
    APT_PKGS="$NEED_PKGS gcc-mingw-w64-x86-64"
    apt-get update -qq && apt-get install -y -qq $APT_PKGS
  fi
fi

# ---------- 0.5 编译器前缀符号链接 (内核用本机 gcc) ----------
export PATH="/tmp/cibin:$PATH"
mkdir -p /tmp/cibin
for t in gcc ld objcopy objdump; do
  ln -sf "$(command -v $t)" "/tmp/cibin/x86_64-linux-gnu-$t"
done
echo "编译器映射: x86_64-linux-gnu-gcc -> $(command -v gcc)"

echo "================================"
echo " STEP A: 编译用户程序 + qithon 宿主自测 + .qbc"
echo "================================"
cd apps
UFLAGS="-ffreestanding -fno-pie -no-pie -fno-stack-protector -fno-builtin -nostdlib -mno-red-zone -fno-asynchronous-unwind-tables -O2 -fno-strict-aliasing"
for P in a b; do
  echo "-- build apps/prog_$P.c"
  x86_64-linux-gnu-gcc $UFLAGS -T user.ld prog_$P.c -o prog_$P.elf
  x86_64-linux-gnu-objcopy -O binary prog_$P.elf prog_$P.bin
  echo "  prog_$P.bin: $(stat -c%s prog_$P.bin) bytes"
done

echo "-- build apps/qithon.c (qithon 运行时, 多页大程序)"
x86_64-linux-gnu-gcc $UFLAGS -T user.ld qithon.c -o qithon.elf
x86_64-linux-gnu-objcopy -O binary qithon.elf qithon.bin
SZ=$(stat -c%s qithon.bin)
echo "  qithon.bin: $SZ bytes (代码区文件尺寸上限 786432)"
if [ "$SZ" -gt 786432 ]; then
  echo "ERROR: qithon.bin too big ($SZ > 786432)"
  exit 1
fi

echo "-- host 自测: 同一份解释器源码在宿主机直接跑脚本 (输出供与实机串口对照)"
gcc -DQITHON_HOST_TEST -O1 -Wall qithon.c -o qtest_host
for S in demo 文件管理器 文件查看器 桌面 记事本 演示应用 终端 任务管理器 登录 锁屏 用户管理 UAC; do
  echo "===== [qithon 宿主机自测: $S.jky] ====="
  ./qtest_host "../initramfs/apps/$S.jky"
done
echo "===== [qithon 宿主机自测: 开机锁屏.jky (轮询不退出属预期, 3s 超时)] ====="
timeout 3 ./qtest_host "../initramfs/apps/开机锁屏.jky" || true

echo "-- 编译 .jky -> .qbc (AST 字节码, 不可读)"
for S in demo 文件管理器 文件查看器 桌面 记事本 演示应用 设置 任务管理器 终端 登录 锁屏 用户管理 UAC 开机锁屏; do
  ./qtest_host "../initramfs/apps/$S.jky" --compile "../initramfs/apps/$S.qbc"
done
cp prog_a.bin prog_b.bin qithon.bin ../initramfs/apps/
cd ..

echo "================================"
echo " STEP B: anim.tar (发布版) / 开发版资源裁剪"
echo "================================"
if [ "$RELEASE" = "true" ]; then
  echo "发布版: 打包 113 帧开机动画"
  tar --format=ustar -cf anim.tar -C "start ico/start1_压缩" $(ls "start ico/start1_压缩" | sort)
  ls -la anim.tar
else
  echo "开发版: 无动画; 移除 开机锁屏.qbc (内核创建失败自动回退登录界面)"
  rm -f anim.tar initramfs/apps/开机锁屏.qbc
fi

echo "================================"
echo " STEP C: 打包 initramfs.tar"
echo "================================"
test -f initramfs/boot/font.ttf || { echo "FATAL: initramfs/boot/font.ttf 缺失 (应在 git 里)"; exit 1; }
python3 scripts/build_initramfs.py
ls -la initramfs.tar

echo "================================"
echo " STEP D: 清理旧构建残留"
echo "================================"
rm -rf iso_contents
mkdir -p iso_contents/EFI/BOOT iso_contents/boot
rm -f efi.img grnd.iso
find bootloader kernel -name '*.o' -delete
rm -f bootloader/BOOTX64.EFI bootloader/BOOTX64_fixed.efi
rm -f kernel/kernel.elf kernel/kernel_fixed.elf

echo "================================"
echo " STEP E: Build GRND Bootloader (PE)"
echo "================================"
cd bootloader
nasm -f win64 efi_boot.asm -o efi_boot.o
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c boot_main.c -o boot_main.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c loader.c -o loader.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c handoff.c -o handoff.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c jpeg.c -o jpeg.o -O2 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -mno-stack-arg-probe -c anim.c -o anim.o -O2 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include
x86_64-w64-mingw32-ld -m i386pep \
  --image-base 0x10000 \
  --subsystem 10:10 \
  --entry efi_main \
  -o BOOTX64.EFI \
  efi_boot.o boot_main.o jpeg.o anim.o loader.o handoff.o
x86_64-w64-mingw32-objcopy --set-section-flags .bss=alloc,load,data,contents \
  BOOTX64.EFI BOOTX64_fixed.efi && mv BOOTX64_fixed.efi BOOTX64.EFI
echo "  BOOTX64.EFI: $(stat -c%s BOOTX64.EFI) 字节"
cd ..

echo "================================"
echo " STEP F: Build GRND Kernel (ELF64)"
echo "================================"
cd kernel
CFLAGS="-ffreestanding -fno-pie -fno-stack-protector -fno-builtin \
-nostdlib -O2 -fno-strict-aliasing -Wall -fno-asynchronous-unwind-tables -mcmodel=large \
-mno-red-zone -fno-pic -I ../include"
OBJS=""
compile() {
  local src="$1"
  local obj="${src%.*}.o"
  local extra=""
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
    echo "-- gcc $src -> $obj"
    x86_64-linux-gnu-gcc $CFLAGS $extra -c "$src" -o "$obj"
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
x86_64-linux-gnu-ld -n -T kernel.ld -o kernel.elf $OBJS
echo "  kernel.elf: $(stat -c%s kernel.elf) 字节"
cd ..

echo "================================"
echo " STEP G: Make FAT16 + ISO"
echo "================================"
# 3.1 产物拷进 iso_contents (xorriso 从这个目录整树打包)
cp bootloader/BOOTX64.EFI iso_contents/EFI/BOOT/BOOTX64.EFI
cp kernel/kernel.elf iso_contents/boot/kernel.elf
cp iso_contents/boot/kernel.elf iso_contents/EFI/BOOT/kernel.elf

# 3.2 创建 FAT16 (32MB: 放 BOOTX64 + kernel.elf + initramfs 含 ~18MB 字体)
dd if=/dev/zero of=efi.img bs=512 count=65536 2>/dev/null
mkfs.fat -F 16 -n "GRND" -i 0x12345678 efi.img 2>&1 || true

# 3.3 填充 efi.img
mmd -i efi.img ::/EFI  2>/dev/null || true
mmd -i efi.img ::/EFI/BOOT 2>/dev/null || true
mmd -i efi.img ::/boot 2>/dev/null || true
mcopy -i efi.img iso_contents/EFI/BOOT/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
mcopy -i efi.img iso_contents/EFI/BOOT/kernel.elf  ::/EFI/BOOT/kernel.elf
mcopy -i efi.img iso_contents/boot/kernel.elf      ::/boot/kernel.elf
mdir  -i efi.img -s :: || true

# 3.3.5 initramfs.tar
mcopy -i efi.img initramfs.tar ::/boot/initramfs.tar
cp initramfs.tar iso_contents/boot/initramfs.tar
echo "  efi.img /boot 内容:"; mdir -i efi.img ::/boot 2>/dev/null || true

# 3.3.7 开机动画 anim.tar (发布版)
if [ -f anim.tar ]; then
  mcopy -i efi.img anim.tar ::/boot/anim.tar
  cp anim.tar iso_contents/boot/anim.tar
  echo "  anim.tar -> efi.img /boot/ (发布版, 开机动画已打包)"
else
  echo "  anim.tar 不存在, 开机动画跳过 (开发版)"
fi

# 3.3.6 efi.img 进 iso_contents (El Torito 启动镜像)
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
echo "================ CI BUILD DONE ================"
ls -la grnd.iso kernel/kernel.elf bootloader/BOOTX64.EFI

mkdir -p dist
cp grnd.iso dist/grnd2.iso
cp kernel/kernel.elf dist/kernel.elf
cp bootloader/BOOTX64.EFI dist/BOOTX64.EFI
echo ""
echo "产物: dist/grnd2.iso ($(stat -c%s dist/grnd2.iso) B), dist/kernel.elf, dist/BOOTX64.EFI"
