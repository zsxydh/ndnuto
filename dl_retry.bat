@echo off
setlocal enabledelayedexpansion
set "ARIA2=D:\tools\aria2-1.37.0-win-64bit-build1\aria2-1.37.0-win-64bit-build1\aria2c.exe"
set "URL=https://gh-proxy.com/https://github.com/zsxydh/ndnuto/releases/download/0.2/grnd2.iso"
set "OUTDIR=E:\我自制的软件。\ndnuto\build"
set "ISO=grnd2.iso"
set "MAX=60"

echo [DL] Retry loop (3s interval, max %MAX% tries)...
for /L %%i in (1,1,%MAX%) do (
    "%ARIA2%" -c -x16 -s16 -k1M --console-log-level=error --connect-timeout=10 --max-tries=1 -d "%OUTDIR%" -o "%ISO%" "%URL%" >nul 2>&1
    if exist "%OUTDIR%\%ISO%" (
        for %%f in ("%OUTDIR%\%ISO%") do set "FSIZE=%%~zf"
        if !FSIZE! GTR 1000000 (
            echo [OK] Try %%i: Downloaded !FSIZE! bytes
            goto :done
        )
    )
    echo [%%i] Release not ready, retry in 3s...
    ping -n 4 127.0.0.1 >nul 2>&1
)
echo [ERR] %MAX% tries failed
goto :end

:done
echo [OK] ISO saved to %OUTDIR%\%ISO%
:end
endlocal
