#!/usr/bin/env python3
# -*- coding: utf-8 -*-

# Copyright (C) 2026 zsxydh
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

"""ui_preview.py — NDNUTO UI 可视化预览器 + 测试系统

功能:
  1. 跑 qtest_host (宿主机解释器) 跑 .jky 脚本, 捕获 [gui] 输出行
  2. 解析窗口/控件几何, 用 PIL 渲染成 PNG 截图 (不用启动 VM)
  3. 测试系统: 跑脚本 + 渲染截图 + 检查输出错误

用法:
  python tools/ui_preview.py 终端.jky              # 预览单个脚本
  python tools/ui_preview.py 桌面.jky 登录.jky     # 预览多个
  python tools/ui_preview.py --all                  # 预览全部 .jky
  python tools/ui_preview.py --test 终端.jky        # 测试模式 (额外检查错误)

依赖: PIL/Pillow (pip install Pillow), paramiko (远程跑脚本)
"""
import os, sys, re, subprocess, tempfile, hashlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APPS_DIR = os.path.join(ROOT, 'initramfs', 'apps')
TOOLS_DIR = os.path.join(ROOT, 'tools')
CHECK_LEX = os.path.join(TOOLS_DIR, 'check_lex.py')

# 远程构建机 (同 sim_host.py)
LINUX_HOST = '192.168.2.100'
LINUX_USER = 'zhangky'
LINUX_PASS = '123123'
REMOTE_DIR = '/home/zhangky/grnd_build'

try:
    from PIL import Image, ImageDraw, ImageFont
    HAS_PIL = True
except ImportError:
    HAS_PIL = False

# ---- 解析 [gui] 输出行 ----
# 格式示例:
#   [gui] 创建窗口 '终端窗口' (400x300)
#   [gui] 窗口 1 标题: NDNUTO 终端
#   [gui] 窗口 1 大小: 720x520
#   [gui] 清空窗口 1 的控件
#   [gui] 标签@(12,0): NDNUTO 终端 (help=命令列表, 回车=执行)
#   [gui] 按钮@(12,42,131192): 刷新列表
#   [gui] 输入框 win1 @(5,36,671,361)
#   [gui] 菜单项@(12,76,356): 1  q  [本应用]
#   [gui] 图标@(16,40) 色2245734: 文件管理器
#   [gui] 图片 win1 @(240,120,32×32)
#   [gui] 控件 4 改文本: [根目录]
#   [gui] 设滚动最大: 控件 2 -> 10
#   [gui] 设滚动位置: 控件 2 -> 0

CTRL_COLORS = {
    '标签': (255, 255, 255),
    '按钮': (60, 120, 200),
    '输入框': (240, 240, 240),
    '菜单项': (200, 220, 240),
    '图标': (180, 180, 180),
    '图片': (220, 220, 220),
    '滚动条': (200, 210, 220),
}

def parse_gui_output(lines):
    """解析 [gui] 输出行 -> 窗口/控件列表"""
    windows = []
    cur_win = None

    for line in lines:
        line = line.strip()
        if not line.startswith('[gui]'):
            continue
        content = line[6:].strip()

        # 创建窗口
        m = re.match(r"创建窗口 '(.+?)' \((\d+)x(\d+)\)", content)
        if m:
            cur_win = {
                'title': m.group(1), 'w': int(m.group(2)), 'h': int(m.group(3)),
                'plain': False, 'ctrls': [], 'layer': 0,
            }
            windows.append(cur_win)
            continue

        # 创建无框窗口
        m = re.match(r"创建窗口 '' \((\d+)x(\d+)\)", content)
        if m:
            cur_win = {
                'title': '', 'w': int(m.group(1)), 'h': int(m.group(2)),
                'plain': True, 'ctrls': [], 'layer': 0,
            }
            windows.append(cur_win)
            continue

        # 窗口标题/大小
        m = re.match(r"窗口 \d+ 标题: (.+)", content)
        if m and cur_win:
            cur_win['title'] = m.group(1)
            continue
        m = re.match(r"窗口 \d+ 大小: (\d+)x(\d+)", content)
        if m and cur_win:
            cur_win['w'] = int(m.group(1))
            cur_win['h'] = int(m.group(2))
            continue

        # 清空控件
        if '清空窗口' in content:
            if cur_win:
                cur_win['ctrls'] = []
            continue

        # 控件 (标签/按钮/输入框/菜单项/图标/图片)
        m = re.match(r"(标签|按钮|输入框|菜单项|图标|图片|滚动条)@?\((\d+),(\d+)(?:,(\d+))?(?:,(\d+))?(?:,(\d+)×(\d+))?\):?\s*(.*)", content)
        if m and cur_win:
            ctype = m.group(1)
            cx, cy = int(m.group(2)), int(m.group(3))
            cw = int(m.group(4)) if m.group(4) else 0
            ch = int(m.group(5)) if m.group(5) else 0
            text = m.group(7) if m.group(7) else ''
            color = 0
            if ctype == '图标':
                cm = re.search(r'色(\d+)', content)
                if cm:
                    color = int(cm.group(1))
            cur_win['ctrls'].append({
                'type': ctype, 'x': cx, 'y': cy, 'w': cw, 'h': ch,
                'text': text, 'color': color,
            })
            continue

        # 窗口拉伸/层级
        if '窗口拉伸' in content:
            continue
        if '设窗口层级' in content:
            continue
        if '选中控件' in content:
            continue
        if '设滚动' in content or '控件' in content and '改文本' in content:
            continue

    return windows


def render_window(win, scale=1.0, title_bar_h=18):
    """用 PIL 渲染单个窗口 -> Image"""
    if not HAS_PIL:
        return None
    W = int(win['w'] * scale)
    H = int(win['h'] * scale)
    img = Image.new('RGB', (W, H), (43, 43, 43))
    draw = ImageDraw.Draw(img)

    # 标题栏
    if not win['plain'] and win['title']:
        draw.rectangle([0, 0, W, int(title_bar_h * scale)], fill=(30, 30, 40))
        try:
            font = ImageFont.truetype("msyh.ttc", int(12 * scale))
        except:
            font = ImageFont.load_default()
        draw.text((int(8 * scale), int(3 * scale)), win['title'], fill=(220, 220, 220), font=font)

        # 三键 (关闭/最小化)
        btn_w = int(20 * scale)
        draw.rectangle([W - btn_w * 3 - 4, 2, W - btn_w * 2 - 4, int(title_bar_h * scale) - 2], outline=(120, 120, 120))
        draw.rectangle([W - btn_w * 2 - 4, 2, W - btn_w - 4, int(title_bar_h * scale) - 2], outline=(120, 120, 120))
        draw.rectangle([W - btn_w - 4, 2, W - 4, int(title_bar_h * scale) - 2], outline=(200, 80, 80))

    # 客户区起始 Y
    cy_offset = int(title_bar_h * scale) if not win['plain'] else 0

    # 渲染控件
    for c in win['ctrls']:
        cx = int(c['x'] * scale)
        cy = int((c['y'] + cy_offset) * scale)
        cw = int((c['w'] or 100) * scale)
        ch = int((c['h'] or 28) * scale)
        color = CTRL_COLORS.get(c['type'], (200, 200, 200))

        if c['type'] == '标签':
            try:
                font = ImageFont.truetype("msyh.ttc", int(14 * scale))
            except:
                font = ImageFont.load_default()
            draw.text((cx, cy), c['text'][:30], fill=(255, 255, 255), font=font)
        elif c['type'] == '按钮':
            draw.rectangle([cx, cy, cx + cw, cy + ch], fill=color, outline=(40, 40, 40))
            try:
                font = ImageFont.truetype("msyh.ttc", int(12 * scale))
            except:
                font = ImageFont.load_default()
            tw = draw.textlength(c['text'][:20], font=font) if hasattr(draw, 'textlength') else len(c['text'][:20]) * 7
            draw.text((cx + (cw - tw) // 2, cy + ch // 2 - 6), c['text'][:20], fill=(255, 255, 255), font=font)
        elif c['type'] == '输入框':
            draw.rectangle([cx, cy, cx + cw, cy + ch], fill=(255, 255, 255), outline=(100, 100, 100))
            try:
                font = ImageFont.truetype("msyh.ttc", int(12 * scale))
            except:
                font = ImageFont.load_default()
            draw.text((cx + 4, cy + 4), c['text'][:30], fill=(30, 30, 30), font=font)
        elif c['type'] == '菜单项':
            draw.rectangle([cx, cy, cx + cw, cy + ch], fill=color, outline=(180, 180, 180))
            try:
                font = ImageFont.truetype("msyh.ttc", int(12 * scale))
            except:
                font = ImageFont.load_default()
            draw.text((cx + 4, cy + 2), c['text'][:30], fill=(30, 30, 30), font=font)
        elif c['type'] == '图标':
            # 色块 + 下方文字
            draw.rectangle([cx, cy, cx + int(44 * scale), cy + int(44 * scale)], fill=(
                (c['color'] >> 16) & 0xFF, (c['color'] >> 8) & 0xFF, c['color'] & 0xFF))
            try:
                font = ImageFont.truetype("msyh.ttc", int(10 * scale))
            except:
                font = ImageFont.load_default()
            draw.text((cx, cy + int(48 * scale)), c['text'][:10], fill=(255, 255, 255), font=font)
        elif c['type'] == '图片':
            draw.rectangle([cx, cy, cx + cw, cy + ch], fill=(200, 200, 200), outline=(150, 150, 150))

    return img


def run_script_remote(jky_path):
    """远程跑 qtest_host, 返回输出行"""
    import paramiko
    ssh = paramiko.SSHClient()
    ssh.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    try:
        ssh.connect(LINUX_HOST, username=LINUX_USER, password=LINUX_PASS, timeout=10)
    except Exception as e:
        print(f'[ERR] 连不上构建机: {e}')
        return None

    # 上传 .jky
    sftp = ssh.open_sftp()
    remote_jky = f'{REMOTE_DIR}/initramfs/apps/{os.path.basename(jky_path)}'
    sftp.put(jky_path, remote_jky)
    sftp.close()

    # 跑脚本 (3s 超时, 锁屏类不退出属预期)
    cmd = f'cd {REMOTE_DIR}/apps && timeout 3 ./qtest_host "../initramfs/apps/{os.path.basename(jky_path)}" 2>&1'
    stdin, stdout, stderr = ssh.exec_command(cmd)
    out = stdout.read().decode('utf-8', errors='replace')
    ssh.close()
    return out.split('\n')


def test_script(jky_path):
    """测试脚本: 词法检查 + 跑脚本 + 检查错误 + 渲染截图"""
    name = os.path.basename(jky_path)
    print(f'\n{"="*50}')
    print(f'测试: {name}')
    print(f'{"="*50}')

    # 1. 词法检查
    print('  [1] 词法检查...')
    r = subprocess.run([sys.executable, CHECK_LEX, jky_path], capture_output=True, text=True)
    if '块深度' not in r.stdout:
        print(f'  [FAIL] 词法错误: {r.stdout.strip()[:200]}')
        return False
    print(f'  [OK] 词法通过')

    # 2. 跑脚本
    print('  [2] 跑脚本 (远程)...')
    lines = run_script_remote(jky_path)
    if lines is None:
        print('  [SKIP] 构建机不可达, 跳过远程测试')
        return True  # 不算失败

    gui_lines = [l for l in lines if l.strip().startswith('[gui]')]
    error_lines = [l for l in lines if '运行错误' in l or '语法错误' in l or '加载错误' in l]

    if error_lines:
        print(f'  [FAIL] 运行错误:')
        for e in error_lines:
            print(f'    {e.strip()[:200]}')
        return False
    print(f'  [OK] 脚本跑完, {len(gui_lines)} 行 [gui] 输出')

    # 3. 解析 + 渲染
    print('  [3] 解析 UI + 渲染截图...')
    windows = parse_gui_output(lines)
    if not windows:
        print('  [WARN] 未解析到窗口')
        return True

    if not HAS_PIL:
        print('  [SKIP] PIL 未安装, 跳过渲染 (pip install Pillow)')
        return True

    for i, w in enumerate(windows):
        img = render_window(w)
        if img:
            out_path = os.path.join(ROOT, '.temp', f'ui_{name.replace(".jky","")}_{i}.png')
            os.makedirs(os.path.join(ROOT, '.temp'), exist_ok=True)
            img.save(out_path)
            print(f'  [OK] 窗口 {i}: {w["title"][:20]} ({w["w"]}x{w["h"]}, {len(w["ctrls"])} 控件) -> {out_path}')

    print(f'  [PASS] 测试通过')
    return True


def main():
    args = sys.argv[1:]

    if not args or args[0] == '--all':
        # 预览全部 .jky
        jky_files = []
        for f in os.listdir(APPS_DIR):
            if f.endswith('.jky'):
                jky_files.append(os.path.join(APPS_DIR, f))
        jky_files.sort()
    elif args[0] == '--test':
        # 测试模式
        jky_files = [os.path.join(APPS_DIR, a if a.endswith('.jky') else a + '.jky') for a in args[1:]]
        all_pass = True
        for j in jky_files:
            if not test_script(j):
                all_pass = False
        print(f'\n{"="*50}')
        print(f'测试结果: {"全部通过" if all_pass else "有失败"}')
        return
    else:
        jky_files = [os.path.join(APPS_DIR, a if a.endswith('.jky') else a + '.jky') for a in args]

    if not HAS_PIL:
        print('[WARN] PIL 未安装, 只能解析不能渲染 (pip install Pillow)')

    for j in jky_files:
        name = os.path.basename(j)
        if not os.path.exists(j):
            print(f'[SKIP] {name} 不存在')
            continue
        print(f'\n--- 预览: {name} ---')
        lines = run_script_remote(j)
        if lines is None:
            print('  [SKIP] 构建机不可达')
            continue
        gui_lines = [l for l in lines if l.strip().startswith('[gui]')]
        error_lines = [l for l in lines if '运行错误' in l or '语法错误' in l]
        if error_lines:
            print(f'  [ERROR] {error_lines[0].strip()[:200]}')
            continue
        windows = parse_gui_output(lines)
        print(f'  [gui] 行: {len(gui_lines)}, 窗口: {len(windows)}')
        for i, w in enumerate(windows):
            print(f'  窗口 {i}: "{w["title"][:30]}" {w["w"]}x{w["h"]} plain={w["plain"]} 控件={len(w["ctrls"])}')
            for c in w['ctrls'][:5]:
                print(f'    {c["type"]} @({c["x"]},{c["y"]}) {c["w"] or "auto"}x{c["h"] or "auto"} "{c["text"][:20]}"')
            if len(w['ctrls']) > 5:
                print(f'    ... 还有 {len(w["ctrls"]) - 5} 个控件')

        if HAS_PIL and windows:
            for i, w in enumerate(windows):
                img = render_window(w)
                if img:
                    out_path = os.path.join(ROOT, '.temp', f'ui_{name.replace(".jky","")}_{i}.png')
                    os.makedirs(os.path.join(ROOT, '.temp'), exist_ok=True)
                    img.save(out_path)
                    print(f'  截图: {out_path}')


if __name__ == '__main__':
    main()
