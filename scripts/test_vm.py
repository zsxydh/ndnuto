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

"""test_vm.py - GRND VM 一键自动验证 (免手动关机, 免阻塞)

流程: 停旧 VM -> 后台(nogui)启动 -> 等待 wait 秒 -> 自动 stop VM -> 打印串口日志 -> 按关键字判定结果

用法:
    python test_vm.py [等待秒数(默认25)]

判定:
    日志含 'GRND Kernel M1 bootstrap OK'  -> PASS  (内核完整跑通)
    日志含 'X64 Exception'                -> EXCEPTION (崩溃现场)
    日志含 'GRND Kernel v0.1'             -> KERNEL_BOOT (内核已接管)
    其他                                   -> BOOTLOADER_ONLY
退出码: 0=PASS, 1=有异常/失败
"""
import subprocess, sys, time, os, shutil

VMRUN = r"D:\VMware Workstation\vmrun.exe"
VMX   = r"E:\vm\grnd\MS-DOS.vmx"
LOG   = r"E:\vm\grnd\serial.log"

def run(cmd, timeout=60):
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        return p.returncode, (p.stdout or "") + (p.stderr or "")
    except subprocess.TimeoutExpired:
        return -1, "TIMEOUT"

def main():
    wait = int(sys.argv[1]) if len(sys.argv) > 1 else 25
    print(f"[test_vm] 停止旧 VM...")
    run([VMRUN, "-T", "ws", "stop", VMX], timeout=30)   # 没开也无妨
    time.sleep(3)

    if os.path.exists(LOG):
        os.remove(LOG)

    print(f"[test_vm] 启动 VM (GUI 模式, 实测可靠)...")
    rc, out = run([VMRUN, "-T", "ws", "start", VMX], timeout=60)
    if rc != 0 and "already" not in (out or ""):
        print(f"[test_vm] vmrun start 输出: {out.strip()[:200]}")
    # 确认串口日志文件已创建 (VM 已起)
    time.sleep(3)
    if not os.path.exists(LOG):
        print("[test_vm] 串口日志未生成, 再等 2 秒...")
        time.sleep(2)

    print(f"[test_vm] 等待 {wait} 秒 (UEFI引导 + 3s倒计时 + 内核启动)...")
    time.sleep(wait)

    print(f"[test_vm] 自动停止 VM...")
    run([VMRUN, "-T", "ws", "stop", VMX], timeout=60)
    time.sleep(2)

    # 读日志
    if not os.path.exists(LOG):
        print("[test_vm] 串口日志不存在 (VM 可能没启动)")
        return 1
    with open(LOG, "r", encoding="utf-8", errors="replace") as f:
        content = f.read()

    print("=" * 46)
    print("串口日志:")
    print("=" * 46)
    print(content)
    print("=" * 46)

    # 判定
    if "NDNUTO Kernel M1 bootstrap OK" in content:
        verdict = "PASS - 内核完整跑通(M1 bootstrap OK)"
        code = 0
    elif "X64 Exception" in content:
        verdict = "EXCEPTION - 崩溃(见上方异常现场)"
        code = 1
    elif "NDNUTO Kernel v0.1" in content:
        verdict = "KERNEL_BOOT - 内核已接管, 但未到 bootstrap OK"
        code = 1
    else:
        verdict = "BOOTLOADER_ONLY - 未进入内核"
        code = 1
    print(f"[test_vm] 结果: {verdict}")
    return code

if __name__ == "__main__":
    sys.exit(main())