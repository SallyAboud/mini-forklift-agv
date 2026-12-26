@echo off
setlocal
cd /d "%~dp0"
title AGV Control Center - 6 cm stop
if not exist "backend\run.py" goto missing
if not exist "backend\web\index.html" goto missing
set "AGV_AI_VISION_URL="
netsh advfirewall firewall show rule name="AGV camera port 8000" >nul 2>&1
if not errorlevel 1 goto run
echo.
echo Windows Firewall does not yet let the ESP32-CAM reach this laptop.
echo ALLOW_CAMERA.cmd opens port 8000 for devices on the same network only.
choice /C YN /M "Open it now"
if errorlevel 2 goto run
call "%~dp0ALLOW_CAMERA.cmd"
:run
set "AGV_PY=.venv\Scripts\python.exe"
if exist "runtime\python.exe" set "AGV_PY=runtime\python.exe"
if exist "%AGV_PY%" goto ready
echo First run: installing the Python packages. This takes a few minutes.
py -3.12 -m venv .venv
if errorlevel 1 goto nopython
".venv\Scripts\python.exe" -m pip install -r backend\requirements.txt
if errorlevel 1 goto nopackages
:ready
echo AGV Control Center - 6 cm stop
echo Keep this window open. Press Ctrl+C to stop the server.
echo If the browser does not open, visit http://127.0.0.1:8000/
"%AGV_PY%" "backend\run.py"
if errorlevel 1 (
 echo Close any previous AGV server before starting this version.
 pause
)
exit /b
:nopython
echo Install Python 3.12.10, Windows installer (64-bit), from https://www.python.org/downloads/release/python-31210/ and run this file again.
pause
exit /b 1
:nopackages
echo The packages could not be installed. Delete the .venv folder, check the internet connection and try again.
pause
exit /b 1
:missing
echo Files are missing. Download the whole repository and keep backend beside START_ESP32.cmd.
pause
exit /b 1
