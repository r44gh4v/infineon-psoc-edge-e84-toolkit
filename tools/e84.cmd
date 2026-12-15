@echo off
if exist "%~dp0..\.venv\Scripts\python.exe" (
    "%~dp0..\.venv\Scripts\python.exe" "%~dp0e84.py" %*
    exit /b
)
python "%~dp0e84.py" %*
