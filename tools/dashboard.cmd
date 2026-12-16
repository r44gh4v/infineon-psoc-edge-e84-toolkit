@echo off
setlocal
set "ROOT=%~dp0.."
set "VENV_PY=%ROOT%\.venv\Scripts\python.exe"

if exist "%VENV_PY%" goto dependencies
py -3 -c "import sys; sys.exit(sys.version_info < (3, 11))" >nul 2>&1
if not errorlevel 1 (
    py -3 -m venv "%ROOT%\.venv"
) else (
    python -c "import sys; sys.exit(sys.version_info < (3, 11))" >nul 2>&1
    if errorlevel 1 goto missing_python
    python -m venv "%ROOT%\.venv"
)
if errorlevel 1 exit /b 1

:dependencies
"%VENV_PY%" -c "import serial.tools.list_ports" >nul 2>&1
if errorlevel 1 (
    "%VENV_PY%" -m pip install -r "%~dp0requirements.txt"
    if errorlevel 1 exit /b 1
)
"%VENV_PY%" "%~dp0e84.py" dashboard %*
exit /b %errorlevel%

:missing_python
echo Install Python 3.11 or newer and run dashboard.cmd again. 1>&2
exit /b 1
