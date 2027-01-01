@echo off
chcp 65001 >nul
setlocal
set "ROOT=%~dp0.."
set "VENVPY=G:\esp61\.espressif\v6.1\tools\python\v6.1\venv\Scripts\python.exe"
if not exist "%VENVPY%" set "VENVPY=%USERPROFILE%\.espressif\python_env\idf6.1_py3.14_env\Scripts\python.exe"
set /p PORT="Enter COM port (e.g. COM5): "
if "%PORT%"=="" (
  echo COM port is required.
  pause
  exit /b 1
)
echo === Erase otadata (fix stale OTA boot loop) ===
"%VENVPY%" -m esptool --chip esp32s3 -p %PORT% -b 460800 erase-region 0xd000 0x2000
if errorlevel 1 goto :fail
echo === Flash full merged image at 0x0 ===
"%VENVPY%" -m esptool --chip esp32s3 -p %PORT% -b 460800 write-flash 0x0 "%ROOT%\release\cyber_fish_tank_xiaozhi_merged.bin"
if errorlevel 1 goto :fail
echo === Capture 30s boot log ===
"%VENVPY%" "%~dp0capture_log.py" 30 %PORT%
echo === Done: %~dp0boot_log.txt ===
pause
exit /b 0
:fail
echo FLASH FAILED
pause
exit /b 1
