#!/usr/bin/env python3
"""build_all.py - 一键编译: Bootloader(PE) + Kernel(ELF64) + ISO
在远程 Linux (192.168.2.100) 上执行，下载 grnd2.iso 和 kernel.elf
"""
import paramiko, os, sys

LINUX_HOST = '192.168.2.100'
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
    'kernel/mm/kheap.c',
    'kernel/mm/kheap.h',
]
COMMON_FILES = [
    'include/handoff.h',
]

# ---------- 远程构建脚本 ----------
BUILD_SH = r"""#!/bin/bash
set -e
cd """ + REMOTE_DIR + r"""

echo "================================"
echo " STEP 1: Build GRND Bootloader (PE)"
echo "================================"

cd bootloader
echo "-- 1a: nasm efi_boot.asm -> efi_boot.o"
nasm -f win64 efi_boot.asm -o efi_boot.o

echo "-- 1b: gcc boot_main.c (mingw)"
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -c boot_main.c -o boot_main.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include \
  2>&1 | grep -v "^$" || true

echo "-- 1c: gcc loader.c"
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -c loader.c -o loader.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include \
  2>&1 | grep -v "^$" || true

echo "-- 1d: gcc handoff.c"
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -c handoff.c -o handoff.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large -I ../include \
  2>&1 | grep -v "^$" || true

echo "-- 1e: ld BOOTX64.EFI"
x86_64-w64-mingw32-ld -m i386pep \
  --image-base 0x10000 \
  --subsystem 10:10 \
  --entry efi_main \
  -o BOOTX64.EFI \
  efi_boot.o boot_main.o loader.o handoff.o 2>&1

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
elif command -v x86_64-elf-gcc >/dev/null 2>&1; then
  CC=x86_64-elf-gcc
  LD=x86_64-elf-ld
  OBJCOPY=x86_64-elf-objcopy
else
  echo "ERROR: no x86_64 cross-compiler found (need x86_64-linux-gnu-gcc or x86_64-elf-gcc)"
  exit 1
fi
echo "  using CC=$CC  LD=$LD"

CFLAGS="-ffreestanding -fno-pie -fno-stack-protector -fno-builtin \
-nostdlib -O0 -Wall -fno-asynchronous-unwind-tables -mcmodel=large \
-mno-red-zone -fno-pic -I ../include"

OBJS=""
compile() {
  local src="$1"
  local obj="${src%.*}.o"
  if [[ "$src" == *.S ]] || [[ "$src" == *.s ]]; then
    echo "-- nasm $src -> $obj"
    nasm -f elf64 "$src" -o "$obj"
  else
    echo "-- $CC $src -> $obj"
    $CC $CFLAGS -c "$src" -o "$obj"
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
compile mm/kheap.c

echo "-- ld kernel.elf (link at 0xFFFFFFFF80100000)"
$LD -n -T kernel.ld -o kernel.elf $OBJS

$OBJCOPY --set-section-flags .bss=alloc,load,contents kernel.elf kernel_fixed.elf 2>/dev/null && mv kernel_fixed.elf kernel.elf || true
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

# 3.2 创建 FAT16 (16MB 足够放 BOOTX64 + kernel)
dd if=/dev/zero of=efi.img bs=512 count=32768 2>/dev/null
mkfs.fat -F 16 -n "GRND" -i 0x12345678 efi.img 2>&1 || true

# 3.3 填充 efi.img: /EFI/BOOT/BOOTX64.EFI + /EFI/BOOT/kernel.elf
mmd -i efi.img ::/EFI  2>/dev/null || true
mmd -i efi.img ::/EFI/BOOT 2>/dev/null || true
mmd -i efi.img ::/boot 2>/dev/null || true
mcopy -i efi.img iso_contents/EFI/BOOT/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
mcopy -i efi.img iso_contents/EFI/BOOT/kernel.elf  ::/EFI/BOOT/kernel.elf
mcopy -i efi.img iso_contents/boot/kernel.elf           ::/boot/kernel.elf
mdir  -i efi.img -s :: || true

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

def main():
    ssh = paramiko.SSHClient()
    ssh.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    print(f"连接 {LINUX_HOST}...")
    ssh.connect(LINUX_HOST, username=LINUX_USER, password=LINUX_PASS, timeout=15)

    # 创建远程目录
    for d in [REMOTE_DIR,
              f'{REMOTE_DIR}/bootloader',
              f'{REMOTE_DIR}/kernel',
              f'{REMOTE_DIR}/kernel/lib',
              f'{REMOTE_DIR}/kernel/arch',
              f'{REMOTE_DIR}/kernel/arch/x86_64',
              f'{REMOTE_DIR}/kernel/mm',
              f'{REMOTE_DIR}/include',
              f'{REMOTE_DIR}/iso_contents',
              f'{REMOTE_DIR}/iso_contents/EFI',
              f'{REMOTE_DIR}/iso_contents/EFI/BOOT',
              f'{REMOTE_DIR}/iso_contents/boot']:
        ssh.exec_command(f'mkdir -p {d}')[1].read()

    # 上传文件
    print("\n上传源文件...")
    sftp = ssh.open_sftp()
    all_files = list(BOOTLOADER_FILES) + list(KERNEL_FILES) + list(COMMON_FILES)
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
    sftp.close()

    # 上传构建脚本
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
    print("\n====== 开始远程构建 ======")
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
    ssh.close()
    print("\n完成!")

if __name__ == '__main__':
    main()
