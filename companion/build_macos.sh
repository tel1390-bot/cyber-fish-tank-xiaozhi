#!/bin/bash
# 打包 macOS .app（在 macOS 上执行，需要联网安装 PyInstaller）
# 用法: chmod +x build_macos.sh && ./build_macos.sh
set -e
cd "$(dirname "$0")"
python3 -m pip install --upgrade pyinstaller
python3 -m PyInstaller --noconfirm --windowed --name "Cyber Tank Companion" cyber_tank_companion.py
echo "输出: dist/Cyber Tank Companion.app"
