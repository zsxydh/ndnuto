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
"""sim_host.py — NDNUTO .jky + .jui Windows 一键仿真 (宿主机模式)

在 Windows 上"仿真运行" qithon 脚本: 上传 apps/qithon.c + 目标 .jky + 全部 .jui
到远程构建机, 用同一份 qithon.c 编译出 host 模式解释器 (qtest_host), 跑你的脚本,
把 [gui] 创建窗口/控件 + 丢出 打印流回 Windows 控制台 —— 与 VM 实机同源, 零行为漂移。

用法 (在仓库根目录或任意位置):
    python tools/sim_host.py                       # 仿真 initramfs/apps/ 下全部 .jky
    python tools/sim_host.py 终端.jky              # 仿真单个
    python tools/sim_host.py 终端.jky 演示应用.jky  # 仿真多个
    python tools/sim_host.py 商店.jky 商店界面.jui  # .jui 参数自动识别并上传

特点:
  - qtest_host 按 qithon.c 的 md5 缓存, 源码没变就跳过编译 (~1s 复跑)
  - .jui 全量自动上传 (小文件), 脚本里 /apps/xxx.jui 路径自动可读
  - 仿真前先本地跑 tools/check_lex.py 做词法预检 (语法错立即拦, 不浪费远程时间)

依赖: paramiko (venv python 自带). 远程机 192.168.2.100 需开机 (与构建同一台)。
"""
import paramiko, os, sys, hashlib, glob, subprocess

LINUX_HOST = '192.168.2.100'
LINUX_USER = 'zhangky'
LINUX_PASS = '123123'
REMOTE_DIR = '/home/zhangky/grnd_build'

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APPS_DIR = os.path.join(ROOT, 'apps')
INITRAMFS_APPS = os.path.join(ROOT, 'initramfs', 'apps')
QITHON_C = os.path.join(APPS_DIR, 'qithon.c')
CHECK_LEX = os.path.join(ROOT, 'tools', 'check_lex.py')


def md5(path):
    h = hashlib.md5()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(8192), b''):
            h.update(chunk)
    return h.hexdigest()


def preflight_lex(jky_paths):
    """本地词法预检: 任一 .jky 不过则返回 False (省远程时间)"""
    if not os.path.exists(CHECK_LEX):
        return True  # 工具不在就跳过预检
    print("[sim] 本地词法预检...")
    r = subprocess.run([sys.executable, CHECK_LEX] + jky_paths,
                       capture_output=True, text=True)
    print(r.stdout, end='')
    if r.stderr:
        print(r.stderr, end='')
    if r.returncode != 0:
        print("[sim] 词法预检未通过, 已拦截 (不发起远程仿真)")
        return False
    return True


def ensure_qtest_host(ssh, sftp):
    """按 qithon.c 的 md5 缓存远程 qtest_host: 源码没变就跳过编译。
    布局沿用 build_all.py 的 REMOTE_DIR: qtest_host 在 apps/, 脚本在 ../initramfs/apps/"""
    digest = md5(QITHON_C)
    bin_name = f'qtest_host_{digest}'
    remote_apps = f'{REMOTE_DIR}/apps'
    bin_path = f'{remote_apps}/{bin_name}'

    # 检查缓存
    try:
        sftp.stat(bin_path)
        print(f"[sim] qtest_host 缓存命中 ({digest[:8]})")
        return bin_name
    except IOError:
        pass

    print(f"[sim] 编译 qtest_host (qithon.c md5={digest[:8]})...")
    # 上传 qithon.c (强制覆盖, 保证与本地一致)
    sftp.put(QITHON_C, f'{remote_apps}/qithon.c')
    # 编译 host 模式 (与 build_all.py 的 BUILD_APPS_SH 同款命令)
    cmd = (f'cd {remote_apps} && '
           f'gcc -DQITHON_HOST_TEST -O2 -fno-strict-aliasing -Wall qithon.c '
           f'-o {bin_name} 2>&1')
    stdin, stdout, stderr = ssh.exec_command(cmd, timeout=120)
    out = stdout.read().decode('utf-8', errors='replace')
    if out.strip():
        print(out, end='')
    # 验证产物存在
    try:
        sftp.stat(bin_path)
    except IOError:
        print(f"[sim] 编译失败 (产物未生成), 见上方输出")
        return None
    print(f"[sim] 编译完成: {bin_name}")
    return bin_name


def upload_scripts(sftp, jky_paths, jui_paths):
    """上传目标 .jky + 全部 .jui 到 REMOTE_DIR/initramfs/apps/"""
    remote_ia = f'{REMOTE_DIR}/initramfs/apps'
    for p in jky_paths:
        name = os.path.basename(p)
        sftp.put(p, f'{remote_ia}/{name}')
    for p in jui_paths:
        name = os.path.basename(p)
        sftp.put(p, f'{remote_ia}/{name}')
    print(f"[sim] 已上传 {len(jky_paths)} 个 .jky + {len(jui_paths)} 个 .jui")


def run_one(ssh, bin_name, jky_name):
    """跑单个脚本: cd apps && ./qtest_host ../initramfs/apps/<脚本>"""
    remote_apps = f'{REMOTE_DIR}/apps'
    script_rel = f'../initramfs/apps/{jky_name}'
    print(f"\n{'='*60}\n[sim] 仿真: {jky_name}\n{'='*60}")
    cmd = f'cd {remote_apps} && ./{bin_name} "{script_rel}" 2>&1'
    stdin, stdout, stderr = ssh.exec_command(cmd, timeout=60)
    for line in iter(stdout.readline, ''):
        sys.stdout.write(line)
        sys.stdout.flush()
    err = stderr.read().decode('utf-8', errors='replace')
    if err.strip():
        print(f"[stderr] {err}", end='')


def main():
    # 解析参数: 区分 .jky / .jui / 已存在路径 / 仅名字
    args = sys.argv[1:]
    jky_paths, jui_paths = [], []
    for a in args:
        # 先按名字在 initramfs/apps 找, 找不到再当路径
        cand = a if os.path.isabs(a) else os.path.join(INITRAMFS_APPS, os.path.basename(a))
        if not os.path.exists(cand):
            print(f"[sim] 找不到: {a} (在 initramfs/apps/ 下也没找到 {os.path.basename(a)})")
            return 1
        if cand.endswith('.jui'):
            jui_paths.append(cand)
        else:
            jky_paths.append(cand)

    # 无参数 = 仿真全部 .jky
    if not jky_paths and not jui_paths:
        jky_paths = sorted(glob.glob(os.path.join(INITRAMFS_APPS, '*.jky')))
        print(f"[sim] 无参数 -> 仿真全部 {len(jky_paths)} 个 .jky")

    # .jui 全量自动上传 (小文件, 保证 /apps/xxx.jui 路径可读)
    all_jui = sorted(glob.glob(os.path.join(INITRAMFS_APPS, '*.jui')))
    jui_paths = list(set(jui_paths + all_jui))

    if not jky_paths:
        print("[sim] 没有 .jky 可仿真")
        return 1

    # 本地词法预检
    if not preflight_lex(jky_paths):
        return 1

    # 连远程
    print(f"[sim] 连接 {LINUX_HOST}...")
    ssh = paramiko.SSHClient()
    ssh.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    try:
        ssh.connect(LINUX_HOST, username=LINUX_USER, password=LINUX_PASS, timeout=15)
    except Exception as e:
        print(f"[sim] 连接远程机失败: {e}")
        print(f"[sim] 请确认 {LINUX_HOST} 已开机 (与构建同一台)")
        return 1

    try:
        sftp = ssh.open_sftp()
        # 确保远程目录存在
        for d in [f'{REMOTE_DIR}', f'{REMOTE_DIR}/apps', f'{REMOTE_DIR}/initramfs/apps']:
            try: sftp.mkdir(d)
            except: pass
        bin_name = ensure_qtest_host(ssh, sftp)
        if not bin_name:
            return 1
        upload_scripts(sftp, jky_paths, jui_paths)
        sftp.close()

        for jky in jky_paths:
            run_one(ssh, bin_name, os.path.basename(jky))
    finally:
        ssh.close()
    print(f"\n[sim] 完成 ({len(jky_paths)} 个脚本)")
    return 0


if __name__ == '__main__':
    sys.exit(main())
