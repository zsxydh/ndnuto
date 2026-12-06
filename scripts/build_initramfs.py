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

"""打包 initramfs/ 目录为 initramfs.tar (ustar 格式)

用法:
    python build_initramfs.py [输出路径]
默认输出到仓库根目录下的 initramfs.tar

说明:
    - 使用 tarfile.USTAR_FORMAT (与内核 ramfs_mount 解析的 ustar 一致)
    - 归档内路径为相对 initramfs/ 根, 例如 apps/hello.txt, boot/version.txt
    - 内核侧按文件名查找 (ramfs_lookup), 前导 '/' 会被忽略
"""
import os
import sys
import tarfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT  = os.path.dirname(SCRIPT_DIR)
SRC_DIR    = os.path.join(REPO_ROOT, "initramfs")


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(REPO_ROOT, "initramfs.tar")
    if not os.path.isdir(SRC_DIR):
        print(f"ERR: 源目录不存在: {SRC_DIR}")
        return 1

    count = 0
    with tarfile.open(out, "w", format=tarfile.USTAR_FORMAT) as tf:
        for root, _dirs, files in os.walk(SRC_DIR):
            for fn in sorted(files):
                full = os.path.join(root, fn)
                arcname = os.path.relpath(full, SRC_DIR).replace(os.sep, "/")
                ti = tarfile.TarInfo(arcname)
                ti.size = os.path.getsize(full)
                ti.mode = 0o644
                ti.type = tarfile.REGTYPE
                ti.uid = 0
                ti.gid = 0
                with open(full, "rb") as f:
                    tf.addfile(ti, f)
                count += 1
                print(f"  + {arcname} ({ti.size} bytes)")
    print(f"OK: 写入 {out} ({count} 个文件)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
