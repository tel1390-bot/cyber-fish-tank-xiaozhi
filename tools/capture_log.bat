@echo off
chcp 65001 >nul
setlocal
set "VENVPY=G:\esp61\.espressif\v6.1\tools\python\v6.1\venv\Scripts\python.exe"
if not exist "%VENVPY%" set "VENVPY=%USERPROFILE%\.espressif\python_env\idf6.1_py3.14_env\Scripts\python.exe"
if not exist "%VENVPY%" (
  echo ESP-IDF python venv not found. Edit VENVPY in this file.
  pause
  exit /b 1
)
"%VENVPY%" "%~dp0capture_log.py" 30 %1
echo.
echo === Log saved to %~dp0boot_log.txt ===
pause
