@echo off
REM dl.bat - gh-proxy.com 多线程下载 NDNUTO release ISO 到仓库根
REM 用法: .\dl.bat [版本号]
REM   版本号 = version.txt 中的版本 (不带 v 前缀), 如 0.3
REM   不传版本号则取 version.txt 当前版本
REM 下载目标: 仓库根 grnd2.iso (用户指定落位; .gitignore 已忽略)
REM
REM gh-proxy.com 直链格式: https://gh-proxy.com/https://github.com/zsxydh/ndnuto/releases/download/tag/filename
REM aria2c 多线程 (-x16 -s16) 远比 PowerShell Invoke-WebRequest 快

setlocal
set "REPO=zsxydh/ndnuto"
set "ARIA2=D:\tools\aria2-1.37.0-win-64bit-build1\aria2-1.37.0-win-64bit-build1\aria2c.exe"
set "DESKTOP=%~dp0"
set "TAG=%~1"

if "%TAG%"=="" (
    REM 从 version.txt 读版本号
    for /f "tokens=3" %%v in ('findstr /r "v[0-9]*\.[0-9]*" "initramfs\boot\version.txt"') do set "TAG=%%v"
    REM 去掉可能的 v 前缀
    set "TAG=%TAG:v=%"
)

if "%TAG%"=="" (
    echo [ERR] 无法确定版本号, 请手动指定: .\dl.bat 0.1
    exit /b 1
)

echo [DL] 版本: %TAG%
echo [DL] 源: gh-proxy.com

REM gh-proxy.com 直链
set "URL=https://gh-proxy.com/https://github.com/%REPO%/releases/download/%TAG%/grnd2.iso"

echo [DL] 下载: %URL%
echo [DL] 目标: %DESKTOP%\grnd2.iso

"%ARIA2%" -c -x16 -s16 -k1M --console-log-level=warn -d "%DESKTOP%" -o grnd2.iso "%URL%"

if errorlevel 1 (
    echo [ERR] 下载失败
    exit /b 1
)

echo [OK] 下载完成: %DESKTOP%\grnd2.iso
for %%f in ("%DESKTOP%\grnd2.iso") do echo [OK] 大小: %%~zf bytes
