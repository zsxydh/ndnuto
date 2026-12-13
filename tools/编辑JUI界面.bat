@echo off
REM JUI 编辑器 (tkinter 可视化) - 双击启动
REM 优先 D:\python (带 tkinter), 回退 py 启动器
cd /d "%~dp0.."
if exist "D:\python\python.exe" (
    "D:\python\python.exe" tools\jui_editor.py
) else (
    py tools\jui_editor.py
)
