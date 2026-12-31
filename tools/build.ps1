param(
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$ExtraArgs
)
# Build Cyber Tank × XiaoZhi firmware (board: bread-compact-wifi-lcd, 240x240 ST7789, xiaozhi-wake "小智小智")
# Usage: powershell -ExecutionPolicy Bypass -File tools\build.ps1
$ErrorActionPreference = 'Continue'
$ProjectDir = Split-Path -Parent $PSScriptRoot
# ESP-IDF path: defaults to author's layout; override with env vars on other machines:
#   IDF_TOOLS_PATH (tools root, default G:\esp61\.espressif or %USERPROFILE%\.espressif)
#   IDF_VERSION (default v6.1), IDF_PATH (esp-idf repo dir)
$IdfVersion = if ($env:IDF_VERSION) { $env:IDF_VERSION } else { 'v6.1' }
$EspRoot = if (Test-Path -LiteralPath 'G:\esp61\.espressif') { 'G:\esp61\.espressif' } elseif ($env:IDF_TOOLS_PATH) { $env:IDF_TOOLS_PATH } else { Join-Path $env:USERPROFILE '.espressif' }
$idfPath = Join-Path $EspRoot "$IdfVersion\esp-idf"
if (-not (Test-Path -LiteralPath $idfPath) -and $env:IDF_PATH) { $idfPath = $env:IDF_PATH }
if (-not (Test-Path -LiteralPath $idfPath)) { throw "ESP-IDF not found: $idfPath (set IDF_TOOLS_PATH or IDF_PATH)" }
$toolsDir = Join-Path $EspRoot "$IdfVersion\tools"
if (-not (Test-Path -LiteralPath $toolsDir)) { $toolsDir = $EspRoot }
$venvDir = $null
foreach ($c in @((Join-Path $toolsDir 'python\v6.1\venv'), (Join-Path $EspRoot 'python_env\idf6.1_py3.14_env'))) {
    if (Test-Path -LiteralPath (Join-Path $c 'Scripts\python.exe')) { $venvDir = $c; break }
}
if (-not $venvDir) { throw "ESP-IDF python venv not found under $toolsDir" }

$env:IDF_PATH = $idfPath
$env:IDF_TOOLS_PATH = $EspRoot
$env:IDF_PYTHON_ENV_PATH = $venvDir
$env:ESP_IDF_VERSION = '6.1.0'
$env:PYTHONUTF8 = '1'
$env:ESP_ROM_ELF_DIR = (Join-Path $toolsDir 'esp-rom-elfs\20241011') + '\'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$extra = @()
$gcc = Get-ChildItem -Path (Join-Path $toolsDir 'xtensa-esp-elf') -Filter 'xtensa-esp32s3-elf-gcc.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if ($gcc) { $extra += $gcc.DirectoryName }
$cmake = Get-ChildItem -Path (Join-Path $toolsDir 'cmake') -Filter 'cmake.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if ($cmake) { $extra += $cmake.DirectoryName }
$ninja = Get-ChildItem -Path (Join-Path $toolsDir 'ninja') -Filter 'ninja.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if ($ninja) { $extra += $ninja.DirectoryName }
$env:Path = ($extra -join ';') + ';' + (Join-Path $venvDir 'Scripts') + ';' + (Join-Path $idfPath 'tools') + ';' + $env:Path

Set-Location -LiteralPath $ProjectDir
# 唤醒词显示名“小智小智”：用 Unicode 码点构造，避免 Windows PowerShell 5.1 以 ANSI 读取脚本导致中文乱码
$wakeDisplay = -join ([char[]]@(0x5C0F, 0x667A, 0x5C0F, 0x667A))
$args = @(
    'bread-compact-wifi-lcd',
    '--name', 'bread-compact-wifi-lcd',
    '--language', 'zh-CN',
    '--wake-word', 'xzwake_small',
    '--wake-word-display-name', $wakeDisplay
)
if ($ExtraArgs -and $ExtraArgs.Count -gt 0) { $args += $ExtraArgs }
& (Join-Path $venvDir 'Scripts\python.exe') (Join-Path $ProjectDir 'scripts\build.py') @args
exit $LASTEXITCODE
