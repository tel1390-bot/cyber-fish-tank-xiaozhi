# Package build outputs into release/ (merged full-flash image + individual partition images)
# Run after a successful tools\build.ps1:  powershell -ExecutionPolicy Bypass -File tools\merge-release.ps1
$ErrorActionPreference = 'Stop'
$projectDir = Split-Path -Parent $PSScriptRoot
$build = Join-Path $projectDir 'build'
$release = Join-Path $projectDir 'release'
if (-not (Test-Path -LiteralPath (Join-Path $build 'merged-binary.bin'))) { throw 'Build output not found. Run tools\build.ps1 first.' }
New-Item -ItemType Directory -Force -Path $release | Out-Null

Copy-Item (Join-Path $build 'merged-binary.bin') (Join-Path $release 'cyber_fish_tank_xiaozhi_merged.bin') -Force
Copy-Item (Join-Path $build 'xiaozhi.bin') (Join-Path $release 'cyber_tank_app.bin') -Force
Copy-Item (Join-Path $build 'generated_assets.bin') (Join-Path $release 'assets.bin') -Force
Copy-Item (Join-Path $build 'bootloader\bootloader.bin') (Join-Path $release 'bootloader.bin') -Force
Copy-Item (Join-Path $build 'partition_table\partition-table.bin') (Join-Path $release 'partition-table.bin') -Force
if (Test-Path (Join-Path $build 'ota_data_initial.bin')) {
    Copy-Item (Join-Path $build 'ota_data_initial.bin') (Join-Path $release 'ota_data_initial.bin') -Force
}
Get-ChildItem $release | Select-Object Name, Length
