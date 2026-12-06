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
"""qemu_capture.py - QEMU 渲染验收自动化 (8.21 起 NDNUTO 标准流程)

一条命令完成: 无头启动 -> 等串口就绪 -> HMP screendump 逐显卡截图
-> 转 PNG -> 自动杀进程。全程无残留, 不占桌面资源。

用法:
  python scripts/qemu_capture.py                     # 无头验收: 启动+截图+杀 (默认)
  python scripts/qemu_capture.py --show              # SDL 窗口目视 (桌面就绪后 30 秒自动关!

为什么无头 (8.21 决策, 用户提供外部建议后定稿):
  - 串口 -serial file: 是全量日志通道 (判定/零异常扫描全基于它)
  - screendump 走 HMP monitor, 不依赖任何窗口, 证据可机器复核
  - GTK 前端非整数缩放存在抓取坐标换算 bug (鼠标弹飞, 用户实报);
    SDL 窗口 1:1 可规避, 但目视窗口仅在需要人眼时开且 30s 自动关
  - usb-tablet (绝对坐标) 不适用: 需 guest USB HID 驱动, NDNUTO 只有 PS/2
  - virgl/3D 不适用: 2D 管线 (host features VIRGL=0); -vga none 会断
    bootloader GOP 显示, 不动

硬性资源纪律 (用户要求): 所有 QEMU 由本脚本管理生命周期 ——
  无头跑总超时 150s; 窗口跑桌面就绪后 30s 自动关; 跑完 taskkill /T /F,
  结束时自检无残留 qemu-system-x86_64 进程。
"""
import argparse
import os
import socket
import shutil
import subprocess
import sys
import time

QEMU_EXE = r'E:\qemu\qemu-system-x86_64.exe'
OVMF_CODE = r'E:\qemu\share\edk2-x86_64-code.fd'
OVMF_VARS = r'E:\qemu\share\edk2-i386-vars.fd'
DEFAULT_ISO = r'D:\Users\zhangky\Desktop\grnd2.iso'
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TEMP = os.path.join(ROOT, '.temp')
MON_PORT = 4444
READY_LINE = 'qbc 装载完成'      # 桌面就绪标志 (串口)
BOOT_TIMEOUT = 150              # 启动到就绪上限 (TCG 慢, 实测 ~55s)
WINDOW_KEEP = 30                # --show 模式: 就绪后窗口保留秒数


def find_pid():
    out = subprocess.check_output(
        ['tasklist', '/FI', 'IMAGENAME eq qemu-system-x86_64.exe'],
        stderr=subprocess.STDOUT).decode('gbk', 'replace')
    pids = [int(l.split()[1]) for l in out.splitlines()
            if l.lower().startswith('qemu-system-x86_64')]
    return pids


def kill_all():
    for pid in find_pid():
        subprocess.run(['taskkill', '/PID', str(pid), '/T', '/F'],
                       capture_output=True)
    time.sleep(2)
    if find_pid():
        print('[capture] 警告: 仍有 QEMU 残留!')
        return False
    return True


def hmp(cmd, timeout=15):
    s = socket.create_connection(('127.0.0.1', MON_PORT), timeout=5)
    s.settimeout(2.0)
    end = time.time() + timeout
    while time.time() < end:
        try:
            if b'(qemu)' in s.recv(4096):
                break
        except socket.timeout:
            pass
    s.sendall((cmd + '\n').encode('ascii'))
    buf = b''
    end = time.time() + 10
    while time.time() < end:
        try:
            d = s.recv(4096)
            if d:
                buf += d
                if b'(qemu)' in buf[-64:]:
                    break
        except socket.timeout:
            pass
    s.close()
    return buf.decode('utf-8', 'replace')


def wait_ready(serial_log, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if os.path.exists(serial_log):
            try:
                with open(serial_log, 'rb') as f:
                    if READY_LINE.encode('utf-8') in f.read():
                        return time.time() - t0
            except OSError:
                pass
        time.sleep(2)
    return -1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--iso', default=DEFAULT_ISO)
    ap.add_argument('--show', action='store_true',
                    help='SDL 窗口目视 (就绪后 %ds 自动关)' % WINDOW_KEEP)
    ap.add_argument('--device', default='vgpu', help='screendump 的显卡 id')
    args = ap.parse_args()

    os.makedirs(TEMP, exist_ok=True)
    serial_log = os.path.join(TEMP, 'qemu_serial.log')
    vars_fd = os.path.join(TEMP, 'qemu_vars.fd')
    for f in (serial_log,):
        if os.path.exists(f):
            os.remove(f)
    shutil.copyfile(OVMF_VARS, vars_fd)

    if find_pid():
        print('[capture] 先清残留 QEMU...')
        kill_all()

    # 全 ASCII 相对路径 (QEMU Windows 中文路径 GBK 乱码坑)
    display = 'sdl' if args.show else 'none'
    cmd = [QEMU_EXE,
           '-machine', 'pc', '-m', '1024M',
           '-display', display,
           '-drive', 'if=pflash,format=raw,file=%s,readonly=on' % OVMF_CODE,
           '-drive', 'if=pflash,format=raw,file=qemu_vars.fd',
           '-cdrom', args.iso,
           '-device', 'virtio-gpu-pci,id=%s' % args.device,
           '-serial', 'file:qemu_serial.log',
           '-monitor', 'telnet:127.0.0.1:%d,server,nowait' % MON_PORT]
    print('[capture] 启动 QEMU (%s)...' % ('SDL 窗口' if args.show else '无头'))
    p = subprocess.Popen(cmd, cwd=TEMP,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        t = wait_ready(serial_log, BOOT_TIMEOUT)
        if t < 0:
            print('[capture] FAIL: %ds 未就绪 (串口无 %r)' % (BOOT_TIMEOUT, READY_LINE))
            return 1
        print('[capture] 桌面就绪 (%.0fs)' % t)

        if args.show:
            print('[capture] SDL 窗口 %ds 后自动关闭 (Ctrl+Alt+G 释放鼠标)' % WINDOW_KEEP)
            time.sleep(WINDOW_KEEP)
        else:
            time.sleep(2)          # 末帧平稳
            print('[capture] screendump %s...' % args.device)
            hmp('screendump dump_main.ppm %s' % args.device)
            time.sleep(1)
            ppm = os.path.join(TEMP, 'dump_main.ppm')
            png = os.path.join(TEMP, 'dump_main.png')
            ok = False
            if os.path.exists(ppm) and os.path.getsize(ppm) > 1000:
                try:
                    from PIL import Image
                    im = Image.open(ppm)
                    im.save(png)
                    print('[capture] 截图: dump_main.png %s' % (im.size,))
                    ok = True
                except ImportError:
                    print('[capture] PPM 已存 .temp/dump_main.ppm (PIL 不可用)')
                    ok = True
            if not ok:
                print('[capture] FAIL: screendump 失败')
                return 1
        return 0
    finally:
        print('[capture] 收尾: 终止 QEMU...')
        kill_all()
        print('[capture] 完成, 无残留' if not find_pid()
              else '[capture] 完成, 但有残留!')


if __name__ == '__main__':
    sys.exit(main())
