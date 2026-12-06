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

# -*- coding: utf-8 -*-
"""
NDNUTO QEMU 测试腿 (阶段 8.19)
================================
与 test_vm.py (VMware 腿) 并列的自动化测试: QEMU + OVMF UEFI + virtio-gpu。

用法:
    python scripts/test_qemu.py            # 默认: pc 机型 + virtio-gpu, 等串口判定
    python scripts/test_qemu.py --show    # 开 GTK 窗口 (人工看屏幕)

判定:
    PASS = 串口含 '=== NDNUTO Kernel M1 bootstrap OK ===' + 'qbc 装载完成'
    另报 [vgpu] 探测是否成功 (virtio-gpu 第一批验收行)

注意:
    - QEMU TCG 无硬件加速, 启动慢 (UEFI+内核约 40-55 秒)
    - 串口 -serial file: 是 UTF-8 字节流, 读文件要按 UTF-8
    - OVMF NVRAM vars 每次从 QEMU 安装目录复制 (不污染原文件)
"""
import os
import subprocess
import sys
import time
import shutil
import argparse

QEMU_EXE   = r'E:\qemu\qemu-system-x86_64.exe'
OVMF_CODE  = r'E:\qemu\share\edk2-x86_64-code.fd'
OVMF_VARS  = r'E:\qemu\share\edk2-i386-vars.fd'
ISO_DESKTOP= r'D:\Users\zhangky\Desktop\grnd2.iso'
WAIT_SEC   = 55

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--show', action='store_true', help='开 GTK 显示窗口')
    ap.add_argument('--iso', default=ISO_DESKTOP, help='测试 ISO 路径')
    ap.add_argument('--wait', type=int, default=WAIT_SEC, help='串口等待秒数')
    args = ap.parse_args()

    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    temp = os.path.join(root, '.temp')
    os.makedirs(temp, exist_ok=True)
    serial = os.path.join(temp, 'qemu_serial.log')
    vars_fd = os.path.join(temp, 'qemu_vars.fd')

    if not os.path.exists(QEMU_EXE):
        print('[test_qemu] QEMU 未安装: %s' % QEMU_EXE)
        return 1
    if not os.path.exists(args.iso):
        print('[test_qemu] ISO 不存在: %s' % args.iso)
        return 1

    # 清旧日志 + 复制 OVMF NVRAM 模板
    if os.path.exists(serial):
        os.remove(serial)
    shutil.copyfile(OVMF_VARS, vars_fd)

    # QEMU 文件参数必须纯 ASCII: QEMU(Windows) 把非 ASCII 路径按 UTF-8
    # 字节交给 ANSI(GBK) 文件 API, 中文路径必乱码打不开 -> 立即退出。
    # Popen cwd=temp, 故 serial/vars 用相对 ASCII 名 (ISO/OVMF 路径本身 ASCII)。
    cmd = [
        QEMU_EXE,
        '-machine', 'pc',
        '-m', '1024M',
        # 8.21 决策同步: 目视模式用 SDL 而非 GTK。
        # GTK 前端非整数缩放有鼠标抓取坐标换算 bug (指针弹飞/挂角, 用户实报),
        # 会让 guest 收到的鼠标坐标恒定不动 —— 锁屏"上滑解锁"因此永远触发不了。
        # SDL 窗口 1:1 规避 (与 scripts/qemu_capture.py 保持一致)。
        '-display', 'none' if not args.show else 'sdl',
        '-drive', 'if=pflash,format=raw,file=%s,readonly=on' % OVMF_CODE,
        '-drive', 'if=pflash,format=raw,file=qemu_vars.fd',
        '-cdrom', args.iso,
        '-device', 'virtio-gpu-pci',
        '-serial', 'file:qemu_serial.log',
    ]
    print('[test_qemu] 启动 QEMU (pc + virtio-gpu)...')
    proc = subprocess.Popen(
        cmd, cwd=temp,
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    try:
        print('[test_qemu] 等待 %d 秒 (TCG 模式 UEFI+内核启动慢)...' % args.wait)
        time.sleep(args.wait)

        log = ''
        if os.path.exists(serial):
            with open(serial, 'rb') as f:
                log = f.read().decode('utf-8', errors='replace')
        else:
            print('[test_qemu] 串口日志未生成!')
            return 1

        print('=' * 46)
        print('串口日志 (尾 25 行):')
        print('=' * 46)
        for line in log.splitlines()[-25:]:
            print(line)

        ok_boot = '=== NDNUTO Kernel M1 bootstrap OK ===' in log
        ok_desk = 'qbc 装载完成' in log
        ok_vgpu = '[vgpu] 探测成功' in log
        ok_take = '渲染接管完成' in log       # 8.20 第四批: fb -> virtio 窗口
        verdict = 'PASS' if (ok_boot and ok_desk and ok_vgpu and ok_take) else 'FAIL'
        print()
        print('[test_qemu] 结果: %s - %s%s%s' % (
            verdict,
            '内核完整跑通(M1 bootstrap OK)' if ok_boot else '内核未跑通',
            ' + 桌面进程启动' if ok_desk else ' + 桌面未启动(检查 pmm 页0 bug)',
            ' + virtio 渲染接管' if ok_take else ' + 渲染接管未完成(看 [fb]/[vgpu] 行)',
        ))
        return 0 if verdict == 'PASS' else 1
    finally:
        # 杀 QEMU (进程树)
        if proc.poll() is None:
            proc.kill()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        # 兜底: 清理残留 QEMU 进程 (只杀本脚本启动的这个)
        try:
            subprocess.run(['taskkill', '/PID', str(proc.pid), '/T', '/F'],
                           capture_output=True)
        except Exception:
            pass

if __name__ == '__main__':
    sys.exit(main())
