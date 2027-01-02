@echo off
setlocal
cd /d "%~dp0map_editor"
if exist "%ProgramFiles%\Python312\pythonw.exe" (
    start "" "%ProgramFiles%\Python312\pythonw.exe" -B editor.py
) else (
    python -B editor.py
    if errorlevel 1 pause
)
