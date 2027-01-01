# 赛博鱼缸 × 小智 AI（Cyber Tank × XiaoZhi）

> 仓库：<https://github.com/tel1390-bot/cyber-fish-tank-xiaozhi>  
> 预编译整包固件在 `release/cyber_fish_tank_xiaozhi_merged.bin`（可直接烧录，见第 6 节）。

在 **XIAOZHI AI BASEBOARD V1 + ESP32-S3-DevKitC-1 N16R8 + ST7789 240×240** 上，把 [`78/xiaozhi-esp32`](https://github.com/78/xiaozhi-esp32)（v2.8.1，语音助手/唤醒词/对话/OTA/MCP）和 [`cyber-tank-main`](https://github.com/zhen-1100/cyber-tank)（热带鱼缸 + 时间天气）融合成一套固件：

- **待机时正常显示鱼缸**（或时间天气），LVGL 界面完全让出屏幕；
- **说“小智小智”立即进入小智**：屏幕自动切到小智的 LVGL 对话界面（聆听/思考/说话/表情/字幕），对话结束回到鱼缸；
- **手机网页端重新设计**：一个页面同时管理鱼缸（预览、模式、投喂、天气/IP 定位）和小智（状态、对话记录、开始/停止对话、音量、亮度、AI/OTA 地址、重启、重新配网）。

> 本工程由 `xiaozhi-esp32` 仓库改造而来（MIT 协议，保留原 LICENSE 与文档）；鱼缸/时间天气/网页代码位于 `main/cyber/`。  
> **已在实物板（ESP32-S3 N16R8 + ST7789 240×240）上逐项验证**：点屏、唤醒、对话、配网、天气、在线电台（央广 HLS 连续播放）、网页控制台、板载灯效均正常。最近一轮修复见文末「更新记录」。

---

## 1. 功能总览

| 模块 | 功能 |
| --- | --- |
| **热带鱼缸** | 移植自 cyber-tank-main：3 条小丑鱼、2 只水母、海葵、水草、珊瑚、气泡；支持投喂；左上角显示高对比实时时间（HH:MM） |
| **时间天气** | 温度/湿度/今日高低温/天气图标、城市英文标签；雨雪粒子；公网 IP 定位到城市（多源回退）+ 网页可手动设置城市 + Open-Meteo 天气 + NVS 缓存 |
| **小智语音** | 离线唤醒词 **“小智小智”**（同时保留“你好小智”，XiaozhiWake small 模型）；INMP441 拾音 + MAX98357A 播放；WebSocket/MQTT 对话、表情/字幕、OTA 均由小智框架提供；**霓虹黑主题**；**8 项小智语音工具（MCP）**：查时间天气、设城市、切界面、投喂、播放电台、播放音乐、停止媒体、调音量/亮度 |
| **音乐 · 电台** | 在线播放 8 个电台（中国之声/经济之声/凤凰资讯 HLS、第一财经、上海/广东/陕西新闻、羊城交通）+ 8 个音乐台（轻听 64k MP3）；支持自定义 MP3/AAC/FLAC/M4A/OGG/WAV 直链与 HLS m3u8；独立霓虹媒体屏（标题/状态/跳动频谱）；解码重采样到 24 kHz 后经小智音频通道输出；唤醒小智自动停播 |
| **桌面伴侣** | `companion/` 跨平台 Python（tkinter，纯标准库）程序，支持 Windows 与 macOS：实时画面镜像、小智对话、屏幕切换、投喂、天气城市、音乐/电台播放、自定义音频链接、音量/亮度 |
| **屏幕状态机** | 小智 `Idle`（待机）且 WiFi 已连接 → 显示鱼缸 / 时间天气 / 音乐电台（三选一）；任何非待机状态（唤醒/聆听/说话/连接/激活/配网/升级）→ 立即切回小智 LVGL 界面（霓虹黑主题） |
| **手机网页** | 联网后 `http://cybertank.local`（官方 espressif/mdns 组件发布）或设备 IP：统一控制台（见第 4 节） |
| **配网** | 首次启动/连接失败/网页点“重新配网” → 小智配网 AP：**`CyberTank-Setup-XXXX`**（无密码）→ `http://192.168.4.1` → 选 2.4GHz WiFi 保存 |
| **实体按键 BOOT** | 待机：单击循环切换 鱼缸→时间天气→音乐电台→鱼缸；双击投喂；长按 ≥0.8s 手动开始/停止小智对话（等价于说“小智小智”）；小智界面中：单击 = 开始/停止对话（原版行为）；启动阶段单击 = 进入配网 |
| **状态灯 WS2812** | 小智原版 `SingleLed`（GPIO48）：按设备状态变色/呼吸（待机、聆听、说话、配网、升级等）；电台/音乐播放时随音调（频谱重心）与音量律动；整点亮 25 秒、半点亮 15 秒旋转彩虹彩灯 |

## 2. 硬件与接线

| 部件 | 型号 / 规格 | 底板接口 | ESP32-S3 GPIO |
| --- | --- | --- | --- |
| 主控 | ESP32-S3-DevKitC-1，N16R8（16 MB Flash + 8 MB Octal PSRAM） | 排母 | — |
| 显示 | ST7789 1.54" IPS，240×240，SPI 8 pin | H2 | SCLK=21，MOSI(SDA)=47，CS=41，DC=40，RST=45，BLK=42 |
| 麦克风 | INMP441，I2S | H4 / H5 | WS=4，SCK=5，SD=6 |
| 功放 | MAX98357A，I2S，接板外扬声器 | H1 | DIN=7，BCLK=15，LRC=16 |
| 按键 | DevKitC-1 板载 BOOT（低电平按下） | — | GPIO0 |
| 指示灯 | DevKitC-1 板载 WS2812 RGB | — | GPIO48 |

> **丝印陷阱**：底板 LCD 排针第 5 脚丝印 `IO48` 实际连的是 **GPIO45（屏幕 RST）**；IO48 是板载 WS2812。与小智官方 `bread-compact-wifi-lcd` 接线一致（本工程直接复用该板级配置，仅把 LCD 型号改为 `ST7789 240×240`）。

## 3. 首次使用流程

1. **烧录整包**（见第 6 节）到 `0x0`，重启设备。
2. 首次没有 WiFi 凭据：屏幕进入配网提示，开启热点 **`CyberTank-Setup-XXXX`**（XXXX 为 MAC 后两位），配网页面为 `http://192.168.4.1`。
3. 手机连上热点 → 浏览器打开 `http://192.168.4.1` → 选择/输入家里的 **2.4GHz WiFi** 与密码保存。
4. 设备重启并连接 WiFi，屏幕先显示激活/连接状态；随后调用 OTA 接口。**首次使用**：小智界面会显示**激活码**（同时记录在网页“系统”消息中），按提示到 [xiaozhi.me](https://xiaozhi.me) 绑定设备（或把网页“小智设置 → AI/OTA 服务器地址”改成你自己的小智服务端地址后重启）。
5. 激活完成进入待机后，屏幕显示**热带鱼缸**；手机切回同一 WiFi，打开 **`http://cybertank.local`**（或屏幕/网页显示的 IP）。
6. **说“小智小智”**（或长按 BOOT / 点网页“开始对话”）：屏幕切到小智对话界面，说话即可；对话结束回到待机后，屏幕自动回到鱼缸。
7. 待机时单击 BOOT 循环切换 鱼缸 → 时间天气（温度/湿度/高温低温/雨雪粒子）→ 音乐电台；双击 BOOT 投喂。网页和桌面伴侣也可以切换屏幕、播放电台/音乐。

> 只支持 2.4GHz WiFi。官方服务器免费额度/Qwen 实时模型等以 xiaozhi.me 当前规则为准；也可以自建 `xiaozhi-esp32-server` 并在网页里填写 OTA 地址。

## 4. 手机网页（统一控制台）

联网后在 `http://cybertank.local` 或设备 IP 打开，页面结构：

- **顶部**：在线状态胶囊 + `CYBER TANK × 小智` 标题。
- **小智 AI 卡片**：当前设备状态（待机/连接中/聆听中/说话中/激活中/配网中…）与表情；`开始对话 / 停止对话` 按钮（调用小智 `ToggleChatState`）；系统/我/小智三行最近对话（含激活码、错误提示）。
- **实时预览**：120×120 采样预览（约 2 帧/秒）；小智对话中屏幕由小智界面接管，预览停留在最后一帧鱼缸/天气画面。
- **屏幕显示卡片**：`热带鱼缸 / 时间天气 / 音乐电台` 三选一、`投喂鱼食`（鱼缸模式）。
- **天气卡片**（时间天气模式显示）：温度、湿度、天气、高/低温、定位城市；输入框可手动设置城市（中文或拼音/英文）+ `按 IP 自动定位到城市`。
- **音乐 · 电台卡片**：电台/音乐切换、预设列表一键播放、自定义音频直链或 m3u8 链接播放、停止、当前播放状态；播放时自动切到媒体屏。
- **桌面伴侣**：`companion/cyber_tank_companion.py`（Windows 双击 `start_windows.bat`，macOS 双击 `start_macos.command`）提供画面镜像与同一套控制，详见 `companion/README.md`。
- **小智设置卡片**：音量滑条（写入小智音频设置）、屏幕亮度滑条（写入 `display/brightness`）、**AI / OTA 服务器地址**（保存到小智 `wifi/ota_url`，重启生效，留空用默认）、`重启设备`、`重新配网`。
- **设备信息卡片**：WiFi 名称/信号强度、IP、固件版本、空闲内存。

网页 API（均为同源）：`GET /api/status`、`GET /api/frame`、`GET /api/mode?m=0|1|2`、`POST /api/feed`、`GET /api/location?mode=auto|manual&city=城市`、`GET /api/media?action=list|play&kind=radio|music&index=N|play_url&url=...|stop`、`POST /api/xiaozhi/toggle`、`POST /api/xiaozhi/volume`、`POST /api/xiaozhi/brightness`、`POST /api/xiaozhi/ota_url`、`POST /api/xiaozhi/reboot`、`POST /api/wifi/reset`。

> 配网向导（热点模式）使用小智 `esp-wifi-connect` 自带页面（`http://192.168.4.1`，已支持扫描选择/密码/退出配网/高级设置）；联网后的控制页是本工程重写的新页面。两者端口都是 80，由 `TankController` 按当前是否处于配网/联网模式自动启停，避免冲突。

## 5. 屏幕状态机

```
启动/激活/配网/唤醒/聆听/说话/升级  →  小智 LVGL 界面（表情、字幕、状态栏、激活码）
                 ↓ 回到 Idle 且 WiFi 已连接（延迟 1s）
        鱼缸 / 时间天气（暂停 LVGL 定时器，TankDisplay 直接刷 ST7789）
                 ↓ 说出“小智小智” / 长按 BOOT / 网页“开始对话”
                 立即切回小智 LVGL 界面
```

- 鱼缸/天气渲染任务：20 FPS 目标，240×240 PSRAM 帧缓冲；通过 `esp_lcd_panel_draw_bitmap` 以 8 行条带（3.84 KB 内部 DMA 缓冲）同步刷屏，单帧整屏约 24–30 ms。
- 模式切换：网页/BOOT 设置 `TankMode`；天气屏雨天/雪天 10 FPS 重绘，其余 1 FPS 重绘。
- 温度/时间：小智 OTA 服务器时间 + 额外启动 SNTP（`ntp.aliyun.com` / `ntp.tencent.com` / `pool.ntp.org`，`CST-8`）兜底，保证未激活/服务端未下发时间时天气时钟也可用。

## 6. 构建与烧录

要求：ESP-IDF **≥ v6.0.1**，推荐 `release/v6.1`（本机使用 `G:\esp61\.espressif\v6.1`，已编译通过）。

- 仓库不提交 `managed_components/`（约 760 MB，含 esp-sr / LVGL / 字体 / 唤醒模型等），首次运行 `tools\build.ps1` 时由 ESP-IDF 组件管理器自动从组件仓库下载（需联网）。
- 配网组件 `78/esp-wifi-connect` 使用了本仓库修改版（扫描重试等修复，见 `docs/CYBER_TANK_INTEGRATION.md` 第 10 节），放在 `third_party/esp-wifi-connect/`，通过 `main/idf_component.yml` 的 `override_path` 自动生效，无需手工打补丁。
- `tools\build.ps1` 默认使用作者本机路径 `G:\esp61\.espressif`；其他机器可设置环境变量 `IDF_TOOLS_PATH` / `IDF_PATH` / `IDF_VERSION` 指向自己的 ESP-IDF 安装。
- `cybertank.local` 由 ESP-IDF 官方 `espressif/mdns`（^1.16.1）组件发布：在 `main/idf_component.yml` 中声明，首次构建自动下载；若手机浏览器不支持 `.local`（部分 Android 浏览器）或路由器开启了客户端隔离/关闭了组播，请直接用设备 IP 访问（网页“设备信息”卡片显示当前 IP）。

```powershell
# 构建（板型 bread-compact-wifi-lcd，LCD 240x240，中文，唤醒词 xzwake_small，显示名“小智小智”）
powershell -ExecutionPolicy Bypass -File G:\KwDownload\cyber-fish-tank-xiaozhi\tools\build.ps1

# 生成 release\ 下的整包与分区镜像
powershell -ExecutionPolicy Bypass -File G:\KwDownload\cyber-fish-tank-xiaozhi\tools\merge-release.ps1
```

烧录（**整包镜像从 `0x0` 写入**，包含 bootloader/分区表/ota_data/应用/assets）：

```powershell
python -m esptool --chip esp32s3 -p COMx -b 460800 write-flash 0x0 ^
  G:\KwDownload\cyber-fish-tank-xiaozhi\release\cyber_fish_tank_xiaozhi_merged.bin
```

也可以分文件烧录（整包已包含同样内容，一般不必要）：

| 偏移 | 文件 | 说明 |
| --- | --- | --- |
| `0x0` | `release\bootloader.bin` | bootloader |
| `0x8000` | `release\partition-table.bin` | 分区表（`partitions/v2/16m.csv`） |
| `0xd000` | `release\ota_data_initial.bin` | OTA 选区初始数据（选 ota_0） |
| `0x20000` | `release\cyber_tank_app.bin`（= `build\xiaozhi.bin`） | 应用（ota_0，4.1 MB 分区，余量 28%） |
| `0x800000` | `release\assets.bin`（= `build\generated_assets.bin`） | 资源分区（字体/表情/提示音/唤醒模型，8 MB 分区） |

> 整包 `release\cyber_fish_tank_xiaozhi_merged.bin` = 9,961,472 B（0x0..0x980000）；应用 `cyber_tank_app.bin` = 3,062,112 B（0x2eb960，26% 余量）。

## 7. 目录结构（本工程新增/改动部分）

```
cyber-fish-tank-xiaozhi/
├─ main/
│  ├─ cyber/                          # ★ 本工程新增：鱼缸 + 天气 + 网页 + 板级衔接
│  │  ├─ tide/                        #   热带鱼缸渲染（移植自 cyber-tank-main，header-only）
│  │  │   ├─ Light/Habitat/Clown/Glider/Jelly/Manta/Tank/Feeding/Food/FishSmooth/Render.h
│  │  │   └─ SmoothFishAssets.{cpp,h}
│  │  ├─ tank_scene.{h,cc}            #   tank::Start/Step/Compose/Feed
│  │  ├─ clock_screen.{h,cc}, font5x7.h  # 240x240 时间天气屏/雨雪粒子/提示屏 + 5x7 点阵字
│  │  ├─ weather_service.{h,cc}       #   多源 IP 定位（ip-api/ipwho.is/ipinfo）+ Open-Meteo + NVS 缓存
│  │  ├─ tank_display.{h,cc}          #   TankDisplay : SpiLcdDisplay（LVGL 暂停 + 原始条带刷屏 + 文本缓存）
│  │  ├─ tank_controller.{h,cc}       #   空闲→鱼缸/唤醒→小智 调度、20FPS 渲染任务、SNTP、按键/网页命令
│  │  ├─ web_server.{h,cc}            #   esp_http_server 统一 API（端口 80）
│  │  ├─ web_pages.h                  #   新版统一手机控制页 HTML/CSS/JS（含音乐/电台卡片）
│  │  ├─ media_catalog.{h,cc}         #   电台/音乐预设目录（央广/凤凰 HLS、轻听 MP3）
│  │  ├─ media_player.{h,cc}          #   流媒体播放：MP3/AAC/FLAC/OGG/WAV/M4A + HLS(TS/TS-AAC)，重采样 24k → codec
│  │  ├─ voice_tools.{h,cc}           #   8 项小智 MCP 语音工具
│  │  └─ mdns_responder.{h,cc}        #   基于 espressif/mdns 组件发布 cybertank.local + _http._tcp
├─ companion/                         # ★ Windows / macOS 桌面伴侣（Python 标准库，含启动与打包脚本）
│  ├─ boards/bread-compact-wifi-lcd/
│  │  ├─ config.json                  # ★ 改为 CONFIG_LCD_ST7789_240X240=y（+ SNTP 3 服务器、WDT 15s）
│  │  ├─ wake_defaults.json           # ★ 默认唤醒词：小智小智 [345,387,345,387] + 你好小智
│  │  └─ compact_wifi_board_lcd.cc    # ★ 使用 TankDisplay/TankController；BOOT 单击/双击/长按新逻辑
│  ├─ boards/common/wifi_board.cc     # ★ 配网 AP 前缀 CyberTank-Setup；进入配网前回调 TankController
│  └─ CMakeLists.txt                  # ★ 加入 cyber 源文件/包含目录/依赖
├─ tools/build.ps1, tools/merge-release.ps1  # ★ 一键构建与打包脚本
├─ release/                           # ★ 整包 + 分文件镜像（已入库，可直接烧录）
├─ docs/CYBER_TANK_INTEGRATION.md     # ★ 集成实现细节、修复/改进记录与验证记录
├─ third_party/esp-wifi-connect/      # ★ 本地修改版配网组件（经 main/idf_component.yml override_path 覆盖）
└─ managed_components/                # ESP-IDF 组件管理器自动下载（未入库，构建时生成）
```

## 8. 已知限制与注意事项

1. **实物验证情况**：ST7789 颜色/方向、SPI 条带刷屏与 LVGL 切换、唤醒词识别、麦克风/扬声器、网页页面、配网/激活/对话全流程均已上板跑通；仍需按实际使用观察的是长时间播放的稳定性（弱网/切台）与满屏刷新帧率。
2. **首次必须联网激活**：小智依赖 OTA 服务器下发协议配置与激活码；未激活时屏幕停留在激活/错误提示（`Activating` 非待机状态），激活并进入 `Idle` 后才显示鱼缸。若一直无法激活，网页“系统”栏会保留最近的系统提示（含激活码/错误原因）供排查。
3. **鱼缸帧率**：小智底座里 LVGL 与鱼缸共用一条 SPI 总线；鱼缸采用单条带同步刷屏（约 20 FPS 目标）。如需要更高帧率可改 `main/cyber/tank_controller.cc` 的 `kFishFrameMs` 与 `tank_display.cc` 条带行数（代价是内部 DMA 内存）。
4. **唤醒词**：默认同时启用“小智小智”和“你好小智”；如只需其一可编辑 `main/boards/bread-compact-wifi-lcd/wake_defaults.json` 后重新编译（会重新生成 assets 并需整包烧录）。
5. **配网页面**：热点模式的向导页是小智 `esp-wifi-connect` 自带页面（AP 名已改为 `CyberTank-Setup-XXXX`）；联网后的统一控制页为本工程重写。两者不共用端口（自动互斥）。
6. **OTA 地址**：网页修改 `ota_url` 后需重启设备生效；升级小智固件时请使用小智官方/自建服务的 OTA 通道，本工程未改动其 OTA 流程。
7. 由于基于小智 v2.8.1，上游 `xiaozhi.me` 若调整协议/激活策略，请以官方仓库说明为准。
8. **音乐/电台来源**：参考 passport-os 的公开直播流（央广/凤凰 HLS、轻听 64k MP3），不包含 QQ 音乐/网易云账号登录点歌；部分公开源可能因地区或时效失效，可在网页/伴侣中填入自定义 MP3/AAC/FLAC/m3u8 直链。HLS 采用"每分片 HTTP 拉流 + TS/AAC 解码"的轻量实现，切台/弱网时可能有短暂缓冲；HTTPS 自定义链接依赖已对时与证书包。
9. **在线电台已实测出声**：央广 HLS 连续播放（分片预取 3 槽 × 320KB，提前 2 片）实测 1 分钟以上 `state=playing` 稳定；弱网仍会触发重连（最多 6 次自动续播），唤醒小智会先停止媒体并让出音频通道。

## 9. 验证记录

| 项目 | 结果 |
| --- | --- |
| `tools/build.ps1`（ESP-IDF v6.1 + xiaozhi-esp32 v2.8.1，`bread-compact-wifi-lcd` 240×240） | 通过，`xiaozhi.bin` = 0x2eb960（3,062,112 B），ota_0 分区余量 26% |
| 唤醒词资产 `build/generated_assets.bin` | 内含 `xiaozhi_wake` small 模型 + 默认关键词 `小智小智 [345,387,345,387]`、`你好小智 [216,115,345,387]`（token 由 `xz_wake_parse_pronunciation` 验证） |
| `release\cyber_fish_tank_xiaozhi_merged.bin` | 9,961,472 B（0x980000）；按 `partitions/v2/16m.csv` 合并（0x0 bootloader、0x8000 分区表、0xd000 ota_data、0x20000 app、0x800000 assets） |
| 统一控制页 JS/DOM | `node --check` 通过；37 个 DOM id 被 JS 引用的 id 全部存在，无缺失 |
| 鱼缸/时间天气渲染代码 | 由前一版（v0.4）主机侧 `g++` 编译渲染验证（240×240 PNG 目检）；本工程仅改接 `TankDisplay` 原始刷屏与 `TankController` 调度，渲染核心未改 |
| 实机（点屏/唤醒/对话/配网/网页） | **未验证**，上板后请按 `docs/CYBER_TANK_INTEGRATION.md` 第 5 节逐项排查 |
| v2 修复：配网扫描 / IP 定位 | 扫描改为定时器重试 + `/scan` 主动触发 + CN 全信道 + JSON 转义；定位改为 ip-api/ipwho.is/ipinfo 多源回退（HTTP 优先）+ 省会坐标兜底 + Open-Meteo HTTPS→HTTP |
| v3 改进：鱼缸时间 / 城市级天气 / 深色小智 | 鱼缸左上角高对比时间；自动定位到城市（中文展示 + 英文城市标签）并支持网页手动设城市（Open-Meteo 地理编码）；小智界面持久化为 `display/theme=dark` |
| v4 修复：`cybertank.local` 无法解析 | 废弃自写单播应答器，改用官方 `espressif/mdns` 组件发布 `cybertank.local` + `_http._tcp:80` |
| v5 修复：唤醒小智后很快退出 | 语音/网页任务栈移入 PSRAM、去掉 mDNS 轮询任务、WiFi/LWIP 缓冲优先 PSRAM（内部 RAM 扩充）；待机回鱼缸延时 1s→3s；新增复位原因/状态/堆日志 |
| v6 新增：Passport 风格功能 | 音乐/电台流媒体播放 + 媒体屏、8 项小智 MCP 工具、霓虹黑主题、Windows/macOS 桌面伴侣；`tools/build.ps1` 通过（`0x2eb960`），网页 47 个 DOM id 校验通过，媒体屏主机渲染预览通过 |
| v6.1 媒体源核验与健壮性 | 13 个 MP3 直播流、3 个 HLS 列表及 TS 分片实测全部可用；连接超时 1.2→3.5 s、失败自动重试 3 次、直播 MP3 帧头对齐；编译通过（`0x2eb960`） |

### 更新记录（v7，2027-01-01）

| 项目 | 结果 |
| --- | --- |
| 电台一直 LOADING / 无声 | 根因是 15 s 音频电源定时器关 I2S 后 `Write()` 用 `portMAX_DELAY` 永久阻塞；改为 `AcquireOutput()/ReleaseOutput()` + 有界写 + `Tick()` 看门狗；补注册 `esp_audio_dec` / `esp_audio_simple_dec` 解码器 |
| TS 解不出 ES | 内置 `esp_ts_dec` 提取 ES 不稳（AAC 帧损坏/声道误判），改为自写 PAT/PMT/PES/ADTS 解复用；实测 `feed#200 er=0 pcm=4096` 链路打通 |
| 分片边界停顿（“卡”） | HLS 分片预取：3 槽 × 320KB PSRAM、提前 2 片常驻下载任务，播放只从内存整片解码；状态不再每片回退 `buffering` |
| 过一段时间自动停止 | `MediaTask` 改为 6 次自动重连续播（退避 1.2–5.2 s），只有用户停止或强制错误才退出 |
| 温度 `-2C` / 高低温 / `CLOUDY` | 中文字库补 `℃`（588 字）；温度改 `%.0f` + 中文 `℃`；状况中文化（晴/多云/阴/雾/小雨/阵雨/雪/雷雨）；高低温+湿度按中文宽度排版并自动短写 |
| 首页字体重叠 | 天气区四行重排（城市 y64、温度 y78、状况右对齐 y66、高低温湿度 y108），用真实点阵离线渲染核对无重叠 |
| 定位错误 | 系统时间未同步 HTTPS 全失败、`ip-api` 把移动宽带判成南京；改用 `myip.ipip.net` + 百度 opendata 补区县，开机默认丹阳，IP 定位仅兜底 |
| 频谱是假波形 | 16 段 RBJ 带通实时分析（12 kHz 分析率、快起慢落包络），首页 11 根柱 / 媒体屏 14 根柱改真实数据 |
| 灯效 | 板载 WS2812 随音调（频谱重心→色相）与音量（→亮度）律动；整点亮 25 s、半点亮 15 s 旋转彩虹彩灯 |
| 网页控制台 | `/api/status`、`/api/media`、`/api/location`、`/api/frame`、`/api/mode`、`/api/feed`、`/api/xiaozhi/*`；单页控制台含小智对话、实时预览、屏幕切换、天气定位、音乐/电台 |
