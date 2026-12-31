# 打包 Windows 单文件 exe（在 Windows 上执行，需要联网安装 PyInstaller）
# 用法: powershell -ExecutionPolicy Bypass -File build_windows.ps1
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath (Split-Path -Parent $MyInvocation.MyCommand.Path)
$py = if (Get-Command py -ErrorAction SilentlyContinue) { 'py' } else { 'python' }
& $py -m pip install --upgrade pyinstaller
& $py -m PyInstaller --noconfirm --onefile --windowed --name CyberTankCompanion cyber_tank_companion.py
Write-Host "输出: dist\CyberTankCompanion.exe"
