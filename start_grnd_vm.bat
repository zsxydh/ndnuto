@echo off
REM ============================================================
REM  GRND 虚拟机一键启动脚本（需右键"以管理员身份运行"）
REM  作用：修复缺失的 VMware 授权服务 -> 启动服务 -> 开机 GRND VM
REM ============================================================
setlocal

echo [1/3] 尝试启动 VMware 授权服务...
net start VMAuthdService >nul 2>&1
if errorlevel 1 (
    echo    -> 服务不存在，正在重建服务项...
    sc create VMAuthdService binPath= "\"D:\vmwaee\vmware-authd.exe\"" start= auto DisplayName= "VMware Authorization Service" >nul 2>&1
    if errorlevel 1 (
        echo    [失败] 无法创建服务，请确认 D:\vmwaee\vmware-authd.exe 存在，并以管理员身份运行本脚本。
        pause
        exit /b 1
    )
    net start VMAuthdService
    if errorlevel 1 (
        echo    [失败] 服务创建成功但无法启动，可能被其他安全软件拦截。
        pause
        exit /b 1
    )
)
echo    -> 授权服务已就绪。

echo [2/3] 启动 GRND 虚拟机（无界面后台运行）...
"D:\vmwaee\vmrun.exe" -T ws start "E:\vm\grnd\MS-DOS.vmx" nogui
if errorlevel 1 (
    echo    [失败] vmrun 启动失败，请检查 VMX 路径与 VMware 安装。
    pause
    exit /b 1
)
echo    -> 虚拟机已开机。

echo [3/3] 提示：串口输出走 \\.\pipe\grnd_serial
echo    用 WorkBuddy 里的 serial_pipe_client.py 或 Putty/COM 监听该管道即可看 GRND 启动日志。
echo    注意：当前 grnd2.iso 是 8/3 旧版，需先在远程 Linux 重跑 build_all.py 才会包含阶段一代码。
pause
endlocal
