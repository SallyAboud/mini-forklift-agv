@echo off
setlocal
rem Lets the ESP32-CAM reach the AGV server: TCP port 8000, same network only.
rem To undo: netsh advfirewall firewall delete rule name="AGV camera port 8000"
net session >nul 2>&1
if not errorlevel 1 goto admin
set "AGV_SELF=%~f0"
echo Choose Yes in the Windows prompt.
powershell -NoProfile -Command "Start-Process -FilePath $env:AGV_SELF -Verb RunAs -Wait"
exit /b
:admin
netsh advfirewall firewall delete rule name="AGV camera port 8000" >nul 2>&1
rem A dismissed Windows prompt leaves a block on this copy of Python. Remove only that.
netsh advfirewall firewall delete rule name=all dir=in program="%~dp0runtime\python.exe" >nul 2>&1
netsh advfirewall firewall add rule name="AGV camera port 8000" dir=in action=allow protocol=TCP localport=8000 remoteip=localsubnet profile=any
if errorlevel 1 echo Could not add the rule. Is another firewall or antivirus in charge?
timeout /t 5
exit /b
