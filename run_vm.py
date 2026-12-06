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

"""一键启动 VMware 并保存串口日志
用法: python run_vm.py [等待秒数]
默认等待 20 秒
"""
import os, subprocess, time, sys
from datetime import datetime

VMRUN = r"D:\vmwaee\vmrun.exe"
VMX = r"E:\vm\grnd\MS-DOS.vmx"
SERIAL_LOG = r"E:\vm\grnd\serial.log"

def ps(cmd):
    """用 PowerShell 执行命令 (绕过路径限制)"""
    subprocess.run(["powershell", "-Command", cmd], capture_output=True)

def main():
    wait = 20
    if len(sys.argv) > 1:
        try: wait = int(sys.argv[1])
        except: pass

    # 1. 关闭旧 VM (如果在运行)
    subprocess.run([VMRUN, "stop", VMX], capture_output=True)

    # 2. 删除旧日志 (VMware 追加模式, 需手动清)
    ps(f"Remove-Item '{SERIAL_LOG}' -Force -ErrorAction SilentlyContinue")

    # 3. 启动 VM
    subprocess.run([VMRUN, "start", VMX], capture_output=True)
    print(f"VM started, waiting {wait}s...")

    # 4. 等待
    time.sleep(wait)

    # 5. 复制日志到桌面 log 文件夹 (按时间命名)
    now = datetime.now()
    ts = f"{now.month}-{now.day} {now.hour:02d}.{now.minute:02d}"
    desktop = subprocess.check_output(
        ["powershell", "-Command", "[Environment]::GetFolderPath('Desktop')"],
        text=True
    ).strip()
    log_dir = os.path.join(desktop, "log")
    dst = os.path.join(log_dir, f"{ts}.txt")

    ps(f"New-Item -ItemType Directory -Force -Path '{log_dir}'")
    ps(f"Copy-Item '{SERIAL_LOG}' '{dst}' -Force")

    # 6. 打印日志内容
    try:
        with open(SERIAL_LOG, "r", encoding="utf-8", errors="replace") as f:
            print(f.read())
    except:
        print("ERROR: cannot read serial.log")

if __name__ == "__main__":
    main()
