@echo off
chcp 65001 >nul
setlocal
set "PY=D:\Espressif\python_env\idf5.4_py3.11_env\Scripts\python.exe"
set "SCRIPT=%~dp0ai-gateway\gateway.py"
if not exist "%PY%" (
  echo [ERROR] Python not found: %PY%
  pause
  exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0local-tts\start-local.ps1"
echo Starting ESP32 Cyber Pet AI Gateway...
"%PY%" -X utf8 "%SCRIPT%" %*
pause
