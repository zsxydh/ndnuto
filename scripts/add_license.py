#!/usr/bin/env python3
"""add_license.py - 批量给 NDNUTO 仓库所有文本文件加 GPLv3 头。
用法: python scripts/add_license.py [--dry-run]
  --dry-run: 只列出会改哪些文件, 不实际写入。

规则:
  - C/C++ (.c .h .cc .cpp): /* */ 块注释
  - 汇编 NASM (.asm): ; 行注释
  - 汇编 GAS (.S .s): # 行注释
  - Python/Shell/YAML/Markdown/JSON/INI/TOML (.py .sh .yml .yaml .md .json .ini .toml): # 行注释
  - qithon (.jky): # 行注释
  - 跳过: .git/ .temp/ 二进制 (.o .elf .bin .iso .tar .ttf .jpg .efi .qbc .jui .jkl .map .dll .exe .png .gif)
  - 已有 GPL/Copyright 头的跳过 (不重复加)
  - 空文件跳过
"""
import os, sys, glob

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# 扩展名 -> 注释样式
C_STYLE  = {'.c', '.h', '.cc', '.cpp', '.cxx', '.hpp'}
ASM_NASM = {'.asm'}          # NASM: ;
ASM_GAS  = {'.S', '.s'}      # GAS: #
HASH_STYLE = {'.py', '.sh', '.yml', '.yaml', '.md', '.json', '.ini',
              '.toml', '.jky', '.rst', '.txt', '.cfg', '.conf', '.gitignore',
              '.gitattributes', '.editorconfig'}

SKIP_DIRS = {'.git', '.temp', 'node_modules', 'build', 'Builds', '__pycache__'}
SKIP_EXTS = {'.o', '.elf', '.bin', '.iso', '.tar', '.gz', '.zip', '.7z',
             '.ttf', '.otf', '.jpg', '.jpeg', '.png', '.gif', '.efi',
             '.qbc', '.jui', '.jkl', '.map', '.dll', '.exe', '.so',
             '.a', '.lib', '.obj', '.pdb', '.ipdb', '.pyc', '.class',
             '.min.js', '.map'}
SKIP_NAMES = {'.gitignore', '.gitattributes', '.editorconfig'}  # 这些用 # 但不是代码头
# Windows 保留设备名 (仓库里有个叫 nul 的文件, 无法正常读写)
WIN_RESERVED = {'nul', 'con', 'prn', 'aux', 'com1', 'com2', 'com3', 'com4',
                'com5', 'com6', 'com7', 'com8', 'com9', 'lpt1', 'lpt2',
                'lpt3', 'lpt4', 'lpt5', 'lpt6', 'lpt7', 'lpt8', 'lpt9'}

LICENSE_TEXT = """\
/*
 * Copyright (C) 2026 zsxydh
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
"""

def make_header(ext):
    """根据扩展名生成对应注释样式的许可证头"""
    if ext in C_STYLE:
        return LICENSE_TEXT
    # 非 C 文件: 去掉 /* */ 壳 + 内部行首的 " * " 前缀, 用行注释逐行加前缀
    lines = LICENSE_TEXT.strip('\n').split('\n')
    # 去掉首行 /* 和末行 */
    if lines and lines[0].strip() == '/*':
        lines = lines[1:]
    if lines and lines[-1].strip() == '*/':
        lines = lines[:-1]
    # 去掉每行首的 " * " 或 " *" (C 块注释内部格式)
    lines = [l.lstrip(' *').rstrip() if l.strip().startswith('*') else l.strip() for l in lines]
    lines = [l for l in lines if l]  # 去空行
    if ext in ASM_NASM:
        return ';\n'.join('; ' + l if l.strip() else ';' for l in lines) + '\n'
    if ext in ASM_GAS:
        return '# ' + '\n# '.join(lines) + '\n'
    # hash style (python/sh/yaml/md/jky/etc)
    return '# ' + '\n# '.join(lines) + '\n'

def is_already_licensed(content):
    """文件头部已有 Copyright 或 GPL 字样则跳过"""
    head = content[:2000]
    return 'Copyright' in head or 'GNU General Public License' in head or 'GPL' in head[:500]

def main():
    dry = '--dry-run' in sys.argv
    stats = {'c': 0, 'asm': 0, 'hash': 0, 'skip': 0, 'empty': 0, 'already': 0}
    files_changed = []

    for dirpath, dirnames, filenames in os.walk(ROOT):
        # 跳过目录
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for fn in filenames:
            if fn.lower() in WIN_RESERVED:
                stats['skip'] += 1
                continue
            full = os.path.join(dirpath, fn)
            rel = os.path.relpath(full, ROOT).replace('\\', '/')
            ext = os.path.splitext(fn)[1].lower()
            # 跳过二进制/构建产物
            if ext in SKIP_EXTS:
                stats['skip'] += 1
                continue
            # .gitignore 等纯配置文件不加头
            if fn in SKIP_NAMES:
                stats['skip'] += 1
                continue
            # 判断注释样式
            if ext in C_STYLE:
                style = 'c'
            elif ext in ASM_NASM:
                style = 'asm'
            elif ext in ASM_GAS:
                style = 'asm'
            elif ext in HASH_STYLE:
                style = 'hash'
            else:
                # 未知扩展名: 尝试读前 4KB 判断是否文本
                try:
                    with open(full, 'rb') as f:
                        raw = f.read(4096)
                    if b'\x00' in raw:
                        stats['skip'] += 1
                        continue
                    # 文本文件但扩展名不在白名单 — 检查是否已有版权头
                    try:
                        content = raw.decode('utf-8', errors='replace')
                    except:
                        stats['skip'] += 1
                        continue
                    # 纯数据/配置(无代码语义)不加
                    if is_already_licensed(content):
                        stats['already'] += 1
                        continue
                    # 未知文本: 不加 (避免误伤 .jui/.jkl 等加密容器)
                    stats['skip'] += 1
                    continue
                except:
                    stats['skip'] += 1
                    continue

            try:
                with open(full, 'r', encoding='utf-8-sig') as f:
                    content = f.read()
            except:
                try:
                    with open(full, 'r', encoding='latin-1') as f:
                        content = f.read()
                        # strip BOM if present
                        if content and ord(content[0]) == 0xFEFF:
                            content = content[1:]
                except:
                    stats['skip'] += 1
                    continue

            if not content.strip():
                stats['empty'] += 1
                continue
            if is_already_licensed(content):
                stats['already'] += 1
                continue

            header = make_header(ext)
            # shebang 保护: #! 开头的文件 (python/sh) 头必须留在第一行
            if content.startswith('#!'):
                first_nl = content.index('\n')
                shebang = content[:first_nl + 1]
                rest = content[first_nl + 1:]
                new_content = shebang + '\n' + header + '\n' + rest
            else:
                new_content = header + '\n' + content
            if dry:
                files_changed.append((rel, style))
                stats[style] += 1
            else:
                with open(full, 'w', encoding='utf-8') as f:
                    f.write(new_content)
                stats[style] += 1
                files_changed.append((rel, style))

    mode = 'DRY-RUN' if dry else 'WRITTEN'
    print(f'=== add_license.py ({mode}) ===')
    print(f'  C/C++  文件: {stats["c"]}')
    print(f'  汇编文件: {stats["asm"]}')
    print(f'  #注释文件: {stats["hash"]}')
    print(f'  已有版权头跳过: {stats["already"]}')
    print(f'  空文件跳过: {stats["empty"]}')
    print(f'  二进制/未知跳过: {stats["skip"]}')
    print(f'  总计处理: {stats["c"] + stats["asm"] + stats["hash"]}')
    if dry and files_changed:
        print(f'\n--- 将处理的文件 ({len(files_changed)}) ---')
        for rel, style in files_changed:
            print(f'  [{style:4s}] {rel}')

if __name__ == '__main__':
    main()
