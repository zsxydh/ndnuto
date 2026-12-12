@echo off
setlocal enabledelayedexpansion
set "ARIA2=D:\tools\aria2-1.37.0-win-64bit-build1\aria2-1.37.0-win-64bit-build1\aria2c.exe"
set "URL=https://gh-proxy.com/https://github.com/zsxydh/ndnuto/releases/download/0.2/grnd2.iso"
set "OUTDIR=E:\我自制的软件。\ndnuto\build"
set "ISO=grnd2.iso"
set "MAX=60"

echo [DL] 循环重试下载 (每3秒, 最多%MAX%次)...
for /L %%i in (1,1,%MAX%) do (
    "%ARIA2%" -c -x16 -s16 -k1M --console-log-level=error --connect-timeout=10 --max-tries=1 -d "%OUTDIR%" -o "%ISO%" "%URL%" >nul 2>&1
    if exist "%OUTDIR%\%ISO%" (
        for %%f in ("%OUTDIR%\%ISO%") do set "FSIZE=%%~zf"
        if !FSIZE! GTR 1000000 (
            echo [OK] 第%%i次: 下载成功, !FSIZE! bytes
            goto :done
        )
    )
    echo [%%i] Release还没好, 3秒后重试...
    ping -n 4 127.0.0.1 >nul 2>&1
)
echo [ERR] %MAX%次重试仍失败
goto :end

:done
echo [OK] ISO 已下载到 %OUTDIR%\%ISO%
:end
endlocal
