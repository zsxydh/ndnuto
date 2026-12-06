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

"""
超级简易串口日志命名管道客户端
用法: python serial_pipe_client.py [等待秒数]
默认等待 20 秒
"""
import os, time, sys
from datetime import datetime

# 命名管道路径 (VMware 串口命名管道, 需在 .vmx 中 serial0.fileName="\\.\pipe\grnd_serial")
PIPE_PATH = r"\\.\pipe\grnd_serial"

def main():
    wait = 20
    if len(sys.argv) > 1:
        try: wait = int(sys.argv[1])
        except: pass

    # 1. 打开命名管道
    try:
        with open(PIPE_PATH, "r", encoding="utf-8", errors="replace") as pipe:
            print(f"Connected to {PIPE_PATH}")

            # 2. 等待
            time.sleep(wait)

            # 3. 读取并打印所有数据
            print("\n=== Serial Log ===")
            for line in pipe:
                print(line.strip())

    except FileNotFoundError:
        print(f"ERROR: Pipe {PIPE_PATH} not found!")
    except PermissionError:
        print(f"ERROR: Permission denied to read {PIPE_PATH}")
    except Exception as e:
        print(f"ERROR: {str(e)}")

if __name__ == "__main__":
    main()
