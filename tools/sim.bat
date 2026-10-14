@echo off
rem NDNUTO 仿真启动器 — 拖入 .jky 文件即可, 或带参数运行
rem 用法: sim.bat            (仿真全部 .jky)
rem       sim.bat 终端.jky   (仿真指定脚本)
setlocal
set PY=D:\Users\zhangky\.workbuddy\binaries\python\envs\default\Scripts\python.exe
if not exist "%PY%" set PY=python
"%PY%" "%~dp0sim_host.py" %*
endlocal
