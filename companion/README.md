# Cyber Tank 伴侣（Windows / macOS）

赛博鱼缸 × 小智 的跨平台桌面伴侣，只依赖 Python 3 标准库（`tkinter` + `urllib`），无需安装第三方包。

## 功能

- **实时画面镜像**：每 0.5 秒拉取 `/api/frame`，把设备 240×240 屏幕（鱼缸 / 时间天气 / 音乐电台 / 小智界面）镜像到桌面。
- **设备状态**：小智状态/表情、天气（城市/温度/湿度/高低温）、媒体播放状态、WiFi 信号、IP、版本、内部内存。
- **小智**：开始 / 停止对话。
- **屏幕与鱼缸**：切换热带鱼缸 / 时间天气 / 音乐电台，投喂鱼食。
- **天气城市**：手动设置城市（中文或拼音/英文）或按 IP 自动定位到城市。
- **音乐 · 电台**：从设备同步预设列表（央广/凤凰 HLS、轻听 64k MP3），也可以播放自定义 MP3/AAC/FLAC/m3u8 链接，停止播放。
- **音量 / 亮度**：滑条调节（与设备网页、小智语音工具共用同一份设置）。

## 运行

设备与电脑连同一 WiFi（设备已配网并处于待机），然后：

- **Windows**：双击 `start_windows.bat`（需要官方 Python 3，自带 tkinter）。
- **macOS**：双击 `start_macos.command`（首次可能需要右键 → 打开；或终端执行 `chmod +x start_macos.command && ./start_macos.command`）。
- 也可以直接 `python cyber_tank_companion.py <设备IP或域名>`，默认地址 `cybertank.local`。
  - 如果网络不支持 `.local` 解析，在右上角“设备地址”里填设备 IP（设备网页“设备信息”卡片可看到），点“连接”，地址会记住。

## 打包成独立程序（可选）

- Windows：`powershell -ExecutionPolicy Bypass -File build_windows.ps1` → `dist\CyberTankCompanion.exe`（单文件，无需 Python）。
- macOS：`chmod +x build_macos.sh && ./build_macos.sh` → `dist/Cyber Tank Companion.app`（未签名，首次右键 → 打开）。

## 用到的设备接口

| 接口 | 说明 |
| --- | --- |
| `GET /api/status` | 设备状态（小智/天气/媒体/WiFi/内存） |
| `GET /api/frame` | 120×120 RGB565 预览帧 |
| `GET /api/media?action=list|play|play_url|stop` | 媒体列表与播放控制 |
| `GET /api/mode?m=0|1|2` | 切换屏幕（鱼缸/时间天气/音乐电台） |
| `POST /api/feed` | 投喂 |
| `GET /api/location?mode=auto|manual&city=...` | 按 IP 定位 / 手动设置城市 |
| `POST /api/xiaozhi/toggle|volume|brightness` | 小智对话、音量、亮度 |
