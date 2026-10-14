@echo off
REM ============================================================
REM  VMware Workstation 静默重装（恢复缺失的 VMAuthdService 等）
REM  由计划任务以"最高权限"调用，避免桌面 UAC 弹窗
REM ============================================================
set LOG=D:\Users\zhangky\vmwi.log
echo [%date% %time%] 开始静默安装 VMware Workstation >> "%LOG%"
"D:\Users\zhangky\Downloads\VMware-Workstation-Full-26H1-25388281.exe" /s /v"/qn REBOOT=R EULAS_AGREED=1 /l*v %LOG%"
set RC=%errorlevel%
echo [%date% %time%] 安装程序退出码=%RC% >> "%LOG%"
exit /b %RC%
