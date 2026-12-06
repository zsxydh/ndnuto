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

"""remote_build.py - 在 Linux 上编译 EFI + 生成标准 ISO"""
import paramiko, os, sys, stat

LINUX_HOST = '192.168.2.100'
LINUX_USER = 'zhangky'
LINUX_PASS = '123123'
ROOT = os.path.dirname(os.path.abspath(__file__))
REMOTE_DIR = '/home/zhangky/grnd_build'

# 需要上传的源码文件
FILES = ['efi_boot.asm', 'kernel.c', 'kernel.h', 'hzk16.h', 'cursor_data.h']

# 远程构建脚本
BUILD_SCRIPT = r"""#!/bin/bash
set -e
cd """ + REMOTE_DIR + """

echo "=== 1. 编译 efi_boot.asm ==="
nasm -f win64 efi_boot.asm -o efi_boot.o
echo "  efi_boot.o: $(stat -c%s efi_boot.o) 字节"

echo "=== 2. 编译 kernel.c ==="
x86_64-w64-mingw32-gcc -m64 -ffreestanding -fno-pie -fno-stack-protector \
  -fno-builtin -nostdlib -c kernel.c -o kernel.o -O0 -Wall \
  -fno-asynchronous-unwind-tables -mcmodel=large 2>&1
echo "  kernel.o: $(stat -c%s kernel.o) 字节"

echo "=== 3. 链接 BOOTX64.EFI ==="
x86_64-w64-mingw32-ld -m i386pep \
  --image-base 0x10000 \
  --subsystem 10:10 \
  --entry efi_main \
  -o BOOTX64.EFI \
  efi_boot.o kernel.o 2>&1
echo "  BOOTX64.EFI: $(stat -c%s BOOTX64.EFI) 字节"

echo "=== 3.5 修复 .bss 段 (填充文件数据) ==="
# 某些 UEFI 固件不正确处理 FileOff=0 的 .bss 段
# 用 objcopy 把 .bss 标记为有内容的段, 强制写入文件
x86_64-w64-mingw32-objcopy --set-section-flags .bss=alloc,load,data,contents \
  BOOTX64.EFI BOOTX64_fixed.efi 2>&1 && mv BOOTX64_fixed.efi BOOTX64.EFI
echo "  修复后大小: $(stat -c%s BOOTX64.EFI) 字节"

echo "=== 4. 验证 PE 头 ==="
xxd -l 2 BOOTX64.EFI
echo "  (应为 4d5a = MZ)"
echo "--- PE 段信息 ---"
objdump -h BOOTX64.EFI 2>&1 | grep -E 'Idx|\.text|\.data|\.bss|\.rdata'

echo "=== 5. 创建 FAT16 镜像 (16MB) ==="
# 用 mkfs.fat 显式创建 FAT16, 避免 mformat -F 误创 FAT32
dd if=/dev/zero of=efi.img bs=512 count=32768 2>/dev/null
mkfs.fat -F 16 -n "GRND" -i 0x12345678 efi.img 2>&1
mmd -i efi.img ::/EFI
mmd -i efi.img ::/EFI/BOOT
mcopy -i efi.img BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
echo "  efi.img: $(stat -c%s efi.img) 字节"
mdir -i efi.img ::/EFI/BOOT/
fsck.fat -v efi.img 2>&1 || true

echo "=== 6. 生成 UEFI 启动 ISO (xorriso) ==="
# ISO 文件系统里同时放:
#   1. /efi.img (El Torito 启动映像, FAT16)
#   2. /EFI/BOOT/BOOTX64.EFI (直接路径, 某些 UEFI 固件只认这个)
mkdir -p iso_contents/EFI/BOOT
cp efi.img iso_contents/
cp BOOTX64.EFI iso_contents/EFI/BOOT/BOOTX64.EFI
xorriso -as mkisofs \
  -iso-level 3 \
  -full-iso9660-filenames \
  -volid "GRND_BOOT" \
  -eltorito-platform efi \
  -b efi.img \
  -no-emul-boot \
  -o grnd.iso \
  iso_contents/ 2>&1

echo "=== 7. 验证 ISO ==="
xxd -l 6 -s 32769 grnd.iso  # LBA 17 偏移 1, 应为 CD001
echo ""
xorriso -indev grnd.iso -report_el_torito plain 2>&1 | head -20
echo ""
echo "=== BUILD DONE ==="
ls -la grnd.iso
"""

def main():
    ssh = paramiko.SSHClient()
    ssh.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    print(f"连接 {LINUX_HOST}...")
    ssh.connect(LINUX_HOST, username=LINUX_USER, password=LINUX_PASS, timeout=10)

    # 创建远程目录
    ssh.exec_command(f'mkdir -p {REMOTE_DIR}')[1].read()

    # 上传源码
    print("\n上传源码文件...")
    sftp = ssh.open_sftp()
    for f in FILES:
        local = os.path.join(ROOT, f)
        if os.path.exists(local):
            sftp.put(local, f'{REMOTE_DIR}/{f}')
            print(f"  {f} -> {os.path.getsize(local)} 字节")
        else:
            print(f"  [跳过] {f} 不存在")
    sftp.close()

    # 上传构建脚本
    script_path = os.path.join(ROOT, '_build.sh')
    with open(script_path, 'w', newline='\n') as f:
        f.write(BUILD_SCRIPT)
    sftp = ssh.open_sftp()
    sftp.put(script_path, f'{REMOTE_DIR}/build.sh')
    sftp.chmod(f'{REMOTE_DIR}/build.sh', 0o755)
    sftp.close()
    os.remove(script_path)

    # 执行构建
    print("\n执行构建...")
    stdin, stdout, stderr = ssh.exec_command(f'cd {REMOTE_DIR} && bash build.sh 2>&1')
    for line in iter(stdout.readline, ''):
        # 远程输出可能有非 UTF-8 字节, 用 replace 模式
        safe = line.encode('utf-8', errors='replace').decode('utf-8', errors='replace')
        print(safe, end='')

    err = stderr.read().decode('utf-8', errors='replace')
    if err:
        print(f"\nSTDERR: {err}")

    # 下载产物
    print("\n下载产物...")
    sftp = ssh.open_sftp()
    for remote_file, local_file in [
        (f'{REMOTE_DIR}/grnd.iso', os.path.join(ROOT, 'build', 'grnd2.iso')),
        (f'{REMOTE_DIR}/BOOTX64.EFI', os.path.join(ROOT, 'build', 'BOOTX64.EFI')),
    ]:
        try:
            # 如果目标文件被占用, 先尝试删除
            if os.path.exists(local_file):
                try:
                    os.remove(local_file)
                except PermissionError:
                    # 文件被占用, 换个名字
                    alt = local_file + '.new'
                    local_file = alt
            sftp.get(remote_file, local_file)
            print(f"  {remote_file} -> {local_file} ({os.path.getsize(local_file)} 字节)")
        except Exception as e:
            print(f"  [失败] {remote_file}: {e}")
    sftp.close()

    ssh.close()
    print("\n完成!")

if __name__ == '__main__':
    main()
