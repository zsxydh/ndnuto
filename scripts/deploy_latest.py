#!/usr/bin/env python3
"""deploy_latest.py - 一键部署最新 CI 产物 (轮询CI→下载ISO→三处同步)
用法: python scripts/deploy_latest.py [--wait]

固化了此前每轮手工重复的: run轮询/artifact解析/断点续传下载/解压/三处同步
(用户要求: 重复命令全部进脚本, 不再烧积分跑重复命令)
"""
import subprocess, sys, os, time, json, zipfile, tempfile, shutil

REPO = 'zsxydh/ndnuto'
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ISO_PATHS = [
    os.path.join(ROOT, 'grnd2.iso'),
    r'D:\Users\zhangky\Downloads\grnd2.iso',
    os.path.join(ROOT, 'build', 'grnd2.iso'),
]

def git_token():
    r = subprocess.run(['git', 'credential', 'fill'], input=b'protocol=https\nhost=github.com\n',
                       capture_output=True, cwd=ROOT)
    for line in r.stdout.decode().split('\n'):
        if line.startswith('password='):
            return line[9:]
    return None

def api(url, token):
    for attempt in range(3):
        r = subprocess.run(['curl.exe', '-s', '-H', f'Authorization: Bearer {token}',
                            url], capture_output=True, timeout=30)
        if r.returncode == 0 and r.stdout:
            try:
                return json.loads(r.stdout)
            except json.JSONDecodeError:
                pass
        time.sleep(2)
    return None

def main():
    token = git_token()
    if not token:
        print('[E] 拿不到 git 凭据'); sys.exit(1)

    # 1. 找最新 run
    print('[1] 查询最新 CI run...')
    runs = api(f'https://api.github.com/repos/{REPO}/actions/runs?per_page=1&branch=main', token)
    if not runs or not runs.get('workflow_runs'):
        print('[E] 查不到 run'); sys.exit(1)
    run = runs['workflow_runs'][0]
    run_id = run['id']
    print(f"    run {run_id}: {run['display_title'][:50]} [{run['status']}]")

    # 2. 等完成 (在跑就等)
    waited = 0
    while run['status'] != 'completed':
        if waited >= 360:
            print('[E] 等了 6 分钟没跑完, 放弃'); sys.exit(1)
        time.sleep(5); waited += 5
        run = api(f'https://api.github.com/repos/{REPO}/actions/runs/{run_id}', token)
        if not run: continue
        print(f"    ...{waited}s [{run['status']}]")
    print(f"    结论: {run['conclusion']}")
    if run['conclusion'] != 'success':
        print('[E] CI 失败, 先修构建 (看 build-log artifact)'); sys.exit(1)

    # 3. 找 grnd2-iso artifact
    print('[2] 找 ISO artifact...')
    arts = api(f'https://api.github.com/repos/{REPO}/actions/runs/{run_id}/artifacts', token)
    iso_art = None
    for a in (arts or {}).get('artifacts', []):
        if a['name'] == 'grnd2-iso':
            iso_art = a; break
    if not iso_art:
        print('[E] 无 grnd2-iso artifact (构建中途挂)'); sys.exit(1)
    print(f"    artifact {iso_art['id']} ({iso_art['size_in_bytes']} B)")

    # 4. 断点续传下载 (先删残留 —— 上轮 bug: 旧 zip 残留被续传拼接出混合体)
    print('[3] 下载 (断点续传)...')
    url = f"https://api.github.com/repos/{REPO}/actions/artifacts/{iso_art['id']}/zip"
    tmp = os.path.join(ROOT, '.temp', 'grnd2-iso.zip')
    os.makedirs(os.path.dirname(tmp), exist_ok=True)
    # 每次全新下载: artifact 是一次性 URL, 不同 run 的 zip 内容不同,
    # 断点续传只对"本次会话内中断"安全 (12-13 事故: 旧 zip + 新尾部 = 混合 zip)
    if os.path.exists(tmp):
        os.remove(tmp)
    expected = iso_art['size_in_bytes']
    for i in range(20):
        cur = os.path.getsize(tmp) if os.path.exists(tmp) else 0
        if cur >= expected:
            break
        subprocess.run(['curl.exe', '-s', '-L', '-C', '-', '--max-time', '75',
                        '-H', f'Authorization: Bearer {token}', '-o', tmp, url],
                       timeout=90)
        print(f"    {os.path.getsize(tmp) if os.path.exists(tmp) else 0}/{expected}")
    size = os.path.getsize(tmp) if os.path.exists(tmp) else 0
    if size < expected:
        print(f'[E] 下载不完整 {size}/{expected}'); sys.exit(1)

    # 5. 解压取 ISO
    print('[4] 解压...')
    dist = os.path.join(ROOT, '.temp', 'grnd2-iso-d')
    if os.path.exists(dist): shutil.rmtree(dist)
    with zipfile.ZipFile(tmp) as z:
        z.extractall(dist)
    iso_file = None
    for root, _, files in os.walk(dist):
        if 'grnd2.iso' in files:
            iso_file = os.path.join(root, 'grnd2.iso'); break
    if not iso_file:
        print('[E] zip 里没有 grnd2.iso'); sys.exit(1)

    # 6. 三处同步
    print('[5] 三处同步 (仓库根/Downloads/build)...')
    for p in ISO_PATHS:
        os.makedirs(os.path.dirname(p), exist_ok=True)
        shutil.copy2(iso_file, p)
        print(f"    -> {p} ({os.path.getsize(p)} B)")

    # 7. 验版本
    with open(iso_file, 'rb') as f:
        head = f.read(30 * 1024 * 1024)
    idx = head.find(b'GRND initramfs v')
    ver = head[idx:idx+20].decode(errors='replace') if idx >= 0 else '版本串未找到'
    print(f"[OK] 部署完成: {ver}")

if __name__ == '__main__':
    main()
