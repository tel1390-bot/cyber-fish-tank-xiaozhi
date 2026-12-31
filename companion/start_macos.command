#!/bin/bash
# macOS 启动器：双击或在终端执行 ./start_macos.command
cd "$(dirname "$0")" || exit 1
if command -v python3 >/dev/null 2>&1; then
  exec python3 cyber_tank_companion.py "$@"
fi
echo "未找到 python3，请先安装 Python 3（python.org 安装包自带 tkinter，或 brew install python-tk）"
read -r -p "按回车退出" _
