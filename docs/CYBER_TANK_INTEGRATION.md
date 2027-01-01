# Cyber Tank × 小智：集成实现说明

## 1. 基线与小智集成点

- 基线：`78/xiaozhi-esp32` v2.8.1（`PROJECT_VER 2.8.1`），ESP-IDF v6.1（`G:\esp61\.espressif\v6.1`）。
- 板型：复用官方 `bread-compact-wifi-lcd`（面包板 + ST7789 + INMP441 + MAX98357A 的引脚与本底板完全一致），只改：
  - `main/boards/bread-compact-wifi-lcd/config.json`：`CONFIG_LCD_ST7789_240X240=y`、`CONFIG_LWIP_SNTP_MAX_SERVERS=3`、`CONFIG_ESP_TASK_WDT_TIMEOUT_S=15`。
  - `main/boards/bread-compact-wifi-lcd/wake_defaults.json`：默认唤醒词（`小智小智` + `你好小智`）。
  - `main/boards/bread-compact-wifi-lcd/compact_wifi_board_lcd.cc`：显示对象改为 `cyber::TankDisplay`，按钮改为鱼缸/小智自适应逻辑，构造末尾调用 `TankController::Init(display_)`。
  - `main/boards/common/wifi_board.cc`：配网 AP 前缀 `CyberTank-Setup`；进入配网前调用 `TankController::OnEnterConfigMode()`（停网页服务、让出屏幕）。
  - `main/CMakeLists.txt`：在 `CONFIG_BOARD_TYPE_BREAD_COMPACT_WIFI_LCD` 下追加 `cyber/*` 源文件、`cyber`/`cyber/tide` 包含目录，以及 `esp_http_client`/`esp_http_server`/`esp_wifi`/`esp_netif`/`nvs_flash` 依赖。

## 2. 显示切换（main/cyber/tank_display.*）

`TankDisplay : public SpiLcdDisplay` 继续使用小智原有 LVGL 界面（表情、字幕、状态栏、通知、激活码提示），仅在“待机显示鱼缸”时接管面板：

- **进入鱼缸模式** `EnterTankMode()`：
  1. `lvgl_port_lock(0)` 等待 LVGL 任务退出本轮 `lv_timer_handler`；
  2. `vTaskDelay(35ms)` 等待可能残留的 LVGL 异步 DMA 刷屏完成（一整屏 240×20 行条带 ≈ 25ms）；
  3. `lv_timer_enable(false)` 暂停 LVGL 定时器（`lv_timer_handler` 直接返回，不再渲染/刷屏）；
  4. 置 `tank_mode_ = true` 并解锁。
- **鱼缸刷屏** `DrawRawFrame(frame_240x240)`：
  - 持有 `panel_mtx_` + `lvgl_port_lock(0)`，避免与 LVGL 或模式切换并发；
  - 按 `kStripLines = 8` 行切条（240×8×2 = 3840 B 内部 DMA 缓冲），把数字序 RGB565 `bswap16` 为大端后调用 `esp_lcd_panel_draw_bitmap(panel_, 0, y, 240, y+8, strip)`，等待 `dma_sem_` 完成再复用缓冲（15 条 → 30 条，整屏约 23ms + 拷贝开销）；
  - `dma_sem_` 由 `TankDisplay` 在构造末尾通过 `esp_lcd_panel_io_register_event_callbacks()` 注册的 `IoDone` 回调给出；该回调同时调用 `lv_display_flush_ready(lv_disp_)`，等价替代了 `esp_lvgl_port` 原先的 `on_color_trans_done` 回调，因此 LVGL 界面仍可正常工作。
- **退出鱼缸模式** `ExitTankMode()`：`lvgl_port_lock` → `tank_mode_=false` → `lv_timer_enable(true)` → `lv_obj_invalidate(lv_scr_act())` → 解锁；LVGL 任务被唤醒并重绘最新界面。
- **文本缓存**：覆写 `SetStatus / ShowNotification×2 / SetEmotion / SetChatMessage / RemoveChatMessage / ClearChatMessages`，记录状态、表情、user/assistant/system 文本与最近一次非空 system 提示（激活码/错误），供网页展示；原方法照常调用，LVGL 控件在定时器暂停期间只改数据不刷屏。
- **预览**：`TankController` 每 150ms 调 `WebServer::PublishPreview(frame_)` 把 240×240 每 2 像素采样为 120×120 存入互斥保护的 PSRAM 缓冲。

## 3. 调度（main/cyber/tank_controller.*）

独立任务 `cyber_tank`（CPU1，优先级 3，栈 6144 B，15ms 轮询 + 1 次初始 500ms 延时）：

1. **WiFi 状态**（`78/esp-wifi-connect` 的 `WifiManager`）：`IsConnected() && !IsConfigMode()` 时：
   - 首次启动 SNTP：`setenv("TZ","CST-8")` + `esp_netif_sntp` 三服务器；
   - 首次联网后启动官方 `espressif/mdns`（`cybertank.local` → 当前 STA IP，`_http._tcp:80`）；
   - 若统一网页服务未运行且距上次尝试 >3s，则 `WebServer::Start()`（端口 80）。
   - 非联网/配网状态：停止网页服务（把 80 端口让给小智配网页）。
2. **网页“重新配网”**：`RequestWifiConfig()` 记录时间戳，350ms 后（让 HTTP 响应先发出）停止网页服务、退出鱼缸模式、`static_cast<WifiBoard&>(Board::GetInstance()).EnterWifiConfigMode()`。
3. **显示模式决策**：
   - `want_tank = sta_ok && state == kDeviceStateIdle && !suppress_tank_`；
   - 进入需在 Idle 停留 1s（`kIdleDebounceMs`），随后首次懒启动 `WeatherService::Init()`，并 `display_->EnterTankMode()`；
   - 任何状态离开 Idle（连接/聆听/说话/通知/升级/激活/配网等）立即 `display_->ExitTankMode()`，并清除 `suppress_tank_`；
   - `suppress_tank_` 用于“网页重新配网”到状态真正变为 WifiConfiguring 之间约 1s 的空窗，防止鱼缸重新抢屏。
4. **命令处理**：`pending_mode_`（鱼缸↔时间天气）与 `feed_req_seq_`（投喂，返回本次颗粒数并同步给 `RequestFeedAndWait` 的网页请求）。
5. **渲染**：
   - 鱼缸：20 FPS（`kFishFrameMs=50`），`tank::Step` → `tank::Compose` → `DrawRawFrame`；
   - 时间天气：无降水 1s、雨/雪 100ms 重绘，`ClockScreen::DrawClock` → `DrawRawFrame`。

## 4. 天气与定位（main/cyber/weather_service.*，相对上一版改动）

- 命名空间 `cyber`；WiFi 在线判断改用 `::WifiManager::GetInstance().IsConnected()`（小智 `esp-wifi-connect` 组件）。
- 任务 `cyber_wx`（栈 8 KB，CPU1，优先级 2），响应缓冲 6 KB 在 PSRAM。
- `esp_http_client` + 证书包（`esp_crt_bundle_attach`）；系统时间未校准（<2025-01-01）时自动不校验证书，避免开机首次定位失败。
- 其余逻辑（ipwho.is 省份表、Open-Meteo JSON 手写解析、NVS `tank_cfg` 缓存、60s 重试保护、15 分钟刷新、`RequestRelocateAndWait/Async`）与上一版一致，见代码注释。
- 时钟等待提示：时间未同步时显示 `CYBER TANK / WAITING FOR / TIME SYNC / CHECK WIFI / HOTSPOT`。

## 5. 统一网页服务（main/cyber/web_server.*、web_pages.h）

- 仅 STA 已连接且非配网模式时运行（`TankController` 自动启停）；`esp_http_server` 栈 8 KB、CPU1、优先级 2、最多 6 个 socket。
- 状态 JSON 用 PSRAM 中 2304 B 缓冲拼装，避免占用内部 RAM 大栈帧（工程开启 `-Werror=frame-larger-than=1536`）。
- API：`/api/status`、`/api/frame`、`/api/mode`、`/api/feed`、`/api/location`、`/api/xiaozhi/toggle`、`/api/xiaozhi/volume`、`/api/xiaozhi/brightness`、`/api/xiaozhi/ota_url`、`/api/xiaozhi/reboot`、`/api/wifi/reset`。
  - volume → `Board::GetAudioCodec()->SetOutputVolume(v)`（小智音频设置自动写 NVS）；
  - brightness → `Board::GetBacklight()->SetBrightness(v, true)`（写 `display/brightness`）；
  - ota_url → `Settings("wifi", true)` 的 `ota_url`（空则删除，使用 `CONFIG_OTA_URL`）；
  - reboot → 400ms 后调用 `Application::Reboot()`（内部再延迟 1s 重启）；
  - wifi/reset → `TankController::RequestWifiConfig()`。
- 前端页面：`web_pages.h` 中的 `kIndexHtml`（移动端单页，约 19 KB HTML/CSS/JS），2 秒轮询 `/api/status`，500ms 轮询 `/api/frame`；音量/亮度滑条带拖动锁，OTA 输入框有脏标记避免轮询覆盖。

## 6. 唤醒词

- 引擎：`CONFIG_USE_XIAOZHI_WAKE=y` + `CONFIG_XIAOZHI_WAKE_MODEL_SMALL=y`（78/xiaozhi-wake 0.2.3，模型 510 KB，存 assets 分区）。
- 唤醒词来自 `wake_defaults.json`，CMake 通过 `--xiaozhi_wake_defaults @wake_defaults.json` 传给 `scripts/build_default_assets.py`：
  - `小智小智`：`[345, 387, 345, 387]`（xiao zhi xiao zhi，由 `xz_wake_parse_pronunciation` 实测验证）；
  - `你好小智`：`[216, 115, 345, 387]`（原默认）。
- 启动提示语使用 `CONFIG_WAKE_WORD_DISPLAY_NAME="小智小智"`（`tools/build.ps1` 传入 `--wake-word-display-name`）。
- 生成后的 `build/generated_assets.bin` 头部 JSON 可见上述 `keywords`。

## 7. 内存 / 栈预算（相对原版小智新增）

| 项 | 位置 | 大小 |
| --- | --- | --- |
| 240×240 帧缓冲 | PSRAM | 115.2 KB |
| 鱼缸光照缓冲 `tide::light` | PSRAM | 57.6 KB |
| 网页预览双缓冲 | PSRAM | 57.6 KB |
| 天气响应缓冲 | PSRAM | 6 KB |
| 状态 JSON 缓冲 | PSRAM | 2.3 KB |
| 刷屏条带缓冲（8 行） | 内部 DMA | 3.84 KB |
| 任务栈 `cyber_tank` / `cyber_wx` / `cyber_media` / httpd | PSRAM / PSRAM / PSRAM / 内部 | 6 / 10 / 14 / 8 KB（mdns 组件自建任务 3 KB） |

- 应用：3,062,112 B（0x2eb960），`ota_0` 分区 0x3f0000（4.1 MB），余量 26%。
- 静态 DIRAM / 运行时内部堆余量需上板看串口 `SystemInfo::PrintHeapStats()` 与 `CyberTank: TankController started | internal_free=...` 日志确认；若内部堆紧张，可先减 `cyber_wx` / httpd 栈或 mDNS 栈，或把天气请求改为更长间隔。

## 8. 上板排查清单

串口（USB Serial/JTAG 115200）预期关键日志：

1. 板级：`TankDisplay ready (240x240, strip=8 lines, ...)`、`TankController started | internal_free=...`
2. 配网/联网：`WifiBoard ...`、`Xiaozhi-`/`CyberTank-Setup-xxxx`、`Connected to WiFi: ...`
3. 小智：`Wake word detected: ...`、`STATE: ...`（xiaozhi 原生日志）
4. 鱼缸调度：`CyberTank: SNTP started (CST-8)`、`Tank on screen | mode=鱼缸`、`XiaoZhi UI on screen | state=5`、`Enter tank mode (LVGL timers paused)`、`Exit tank mode -> XiaoZhi UI`
5. 网页：`CyberWeb: HTTP server started on :80`、`CyberMdns`（静默）、`Weather`/`CyberWx: IP location: ...`、`Weather: xx.xC ...`
6. 配网切换：`CyberTank: Entering XiaoZhi WiFi config mode (requested from web)`、`WifiBoard: WiFi config mode entered`

常见问题：

- **唤醒后屏幕仍停在鱼缸/花屏**：确认 `TankDisplay::IoDone` 已被注册且 `lv_display_flush_ready` 正常（可加日志）；检查 `ExitTankMode` 是否被 `state!=Idle` 触发（看 `XiaoZhi UI on screen` 日志）。若 LVGL 界面只恢复一半，多为退出时最后一个条带 DMA 未完成，可在 `ExitTankMode` 前 `xSemaphoreTake(dma_sem_)` 等一拍。
- **鱼缸显示方向/颜色不对**：改 `main/boards/bread-compact-wifi-lcd/config.h` 对应 `DISPLAY_MIRROR_*` / `DISPLAY_INVERT_COLOR`，条带刷屏与 LVGL 共用面板配置。
- **鱼缸模式帧率低/卡顿**：把 `kFishFrameMs` 调大到 66（15 FPS），或减少 `kStripLines` 到 8 以下（条带更多、DMA 缓冲更小）；检查 `DrawRawFrame` 是否 DMA 超时（日志 `strip DMA timeout`）。
- **网页打不开 / `cybertank.local` 无法解析**：确认设备与手机在同一 2.4GHz WiFi 且路由器未开启 AP 隔离/关闭组播；串口应出现 `CyberMdns: mDNS ready: http://cybertank.local -> x.x.x.x`。Android 部分浏览器/系统不解析 `.local`，属客户端限制，请改用设备 IP（网页“设备信息”卡片、串口日志或路由器后台均可看到）。
- **唤醒词不灵敏/误唤醒**：编辑 `wake_defaults.json` 的 `keywords`（可只留 `小智小智`），调 `sensitivity_offset`（负值更灵敏），重新构建（assets 会重新生成，需整包烧录）；或使用小智 `xiaozhi-assets-generator` 生成自定义 assets。
- **无声音/麦克风无声**：核对 INMP441/MAX98357A 引脚（4/5/6、7/15/16）与 `NoAudioCodecSimplex` 参数；小智原版该板型的音频参数未改动。
- **首次激活一直失败**：确认能访问 `https://api.tenclass.net/xiaozhi/ota/`；可在网页“AI/OTA 服务器地址”填自建服务地址后重启；网页“系统”栏会保留最近的系统提示（含激活码/错误）。

## 9. 许可证

- `xiaozhi-esp32`：MIT（本工程保留根目录 `LICENSE`）。
- `cyber-tank-main`：MIT（其鱼缸渲染代码与美术资源移植于 `main/cyber/tide/`）。

## 10. 修复记录（v2，对应实机反馈）

### 10.1 配网页面扫描不到 WiFi（只能手输 SSID）

**现象**：连接 `CyberTank-Setup-XXXX` 打开 `192.168.4.1` 后，列表一直为空，只能手动输入 SSID/密码。

**根因与修复**（`managed_components/78__esp-wifi-connect`，已直接改在工程内）：
- `WifiConfigurationAp::Start()` 原来先 `esp_wifi_scan_start()`、后创建 `scan_timer_`，且只有收到 `WIFI_EVENT_SCAN_DONE` 才启动重扫定时器。**首次扫描一旦失败（如刚 `esp_wifi_start()` + `esp_wifi_set_band_mode()` 后驱动尚未就绪）就再也没有任何重试**，列表永远为空。现改为：先创建定时器，延时 300 ms 再首扫；`StartScan()` 显式配置全信道主动扫描（`show_hidden=true`、80–250 ms），启动失败 2 s 后重试，6 s 未收到 `SCAN_DONE` 判定卡住并强制重扫，正常完成后 5 s 刷新。
- `/scan` 请求时若列表为空且无扫描进行中，立即主动触发一次扫描，页面 5 s 轮询即可拿到结果。
- `WIFI_EVENT_SCAN_DONE` 处理更稳健：校验 `esp_wifi_scan_get_ap_num/get_ap_records` 返回值，无结果/失败时调用 `esp_wifi_clear_ap_list()` 释放扫描缓存，再 `resize(got)` 为实际条数。
- `/scan` JSON 对 SSID 做引号/反斜杠/控制字符转义并跳过无名的隐藏网络，避免个别热点名包含特殊字符导致整段 JSON 解析失败、页面显示空白。
- `WifiManager::Initialize()` 中显式 `esp_wifi_set_country_code("CN", true)`，让扫描/连接覆盖 12、13 信道（国内路由器自动信道常用），默认国家策略只扫 1–11 信道。
- `esp_wifi_set_band_mode()` 不再 `ESP_ERROR_CHECK` 硬断言，失败仅告警，避免个别芯片/驱动返回不支持时异常。

### 10.2 IP 定位失败导致时间天气屏一直无天气

**现象**：时钟屏只显示时间/`LOCATING`，温度高低温湿度不显示。

**根因与修复**（`main/cyber/weather_service.cc`）：
- 原实现只请求 `https://ipwho.is/?lang=zh-CN`，单点依赖 HTTPS + 证书包 + SNTP 对时，任一环节失败（链路不稳、TLS 握手峰值内存不足、端口受限）即定位失败。
- 现改为**多源按序回退定位**，并优先明文 HTTP（不依赖 TLS/系统时间/大块内部 RAM）：
  1. `http://ip-api.com/json/?lang=zh-CN&fields=status,country,regionName,city,lat,lon`
  2. `http://ipwho.is/?lang=zh-CN`
  3. `https://ipwho.is/?lang=zh-CN`
  4. `https://ipinfo.io/json`
  解析器分别适配三种响应结构（`lat/lon`、`latitude/longitude`、`loc` 逗号串，区域字段 `regionName/region`，英文/中文省名均可映射）。
- 每个源 6.5 s 超时、总预算 22 s；全部失败才返回失败，下轮 60 s 后重试。
- 若某源只返回省市名没有经纬度，用内置 34 个省级行政区省会坐标兜底（`ProvinceMap` 增加 `lat/lon`），保证 Open-Meteo 一定能取到天气。
- Open-Meteo 先 HTTPS（9 s）失败自动退回 `http://api.open-meteo.com/...`（6.5 s）。
- `WeatherService` 任务栈 8 KB → 10 KB，天气定位任务改为 **WiFi 一连接就开始**（原先要等鱼缸界面成功进入才启动），切到时间天气模式时数据已就绪；网页“重新定位省份”等待超时 9 s → 24 s 以覆盖多源回退耗时。
- 网页 API `/api/location?mode=auto` 返回累计结果不变。

**上板验证日志**：配网时看 `WifiConfigurationAp: WiFi scan started` / `WiFi scan done: N AP(s)`；联网后看 `CyberWx: Geo provider OK: ...`、`IP location: ...`、`Weather: ...`。

## 11. 改进记录（v3）

### 11.1 鱼缸界面左上角实时时间

- `TankController::RenderFrame()` 鱼缸分支在 `tank::Compose()` 之后叠加 `DrawFishClockOverlay()`：5x7 点阵字体 `scale=2`（每字 10×14 px，约 64×20 px 底衬），位置 (8,8)；黑色底衬 + 白色文字 + 1px 黑色描边，在明亮水草/珊瑚背景上保持高对比。
- 时间取 `time(nullptr)` + `localtime_r()`（CST-8），每秒刷新一次缓存；未对时（年份 < 2024）不显示，SNTP/小智对时后自动出现。显示为 `HH:MM`（24 小时制）；改动文件：`main/cyber/tank_controller.{h,cc}`。

### 11.2 天气定位到城市 + 网页手动设置城市

- **自动定位到城市**：`weather_service.cc` 的 `GeoResult` 增加 `city`，三种 IP 源分别解析 `city`；`WeatherSnapshot` 增加 `city[40]`，`location_name` 变为中文展示名（如“江苏镇江市”），`location_label` 改为时钟屏大写英文城市名（如 `ZHENJIANG`，通过 `FetchEnglishLabel()` 用 ip-api/ipwho 英文 locale 再查一次，失败回退省份英文名）。
- **NVS 缓存版本**：新增 `loc_city` 键；读取缓存时若没有 `loc_city`（旧版省份级缓存）则丢弃并自动按城市级重新定位。
- **手动设置城市**：网页“天气”卡片新增城市输入框 + `设置城市` 按钮；`GET /api/location?mode=manual&city=...`（URL 编码）→ `WeatherService::SetCityAndWait()` → 天气任务内 `ResolveCity()` 调 Open-Meteo 地理编码（`geocoding-api.open-meteo.com/v1/search`，HTTP 优先，HTTPS 回退）取城市级经纬度、中文市名（`admin2` 优先）、省名；保存 NVS 后立即刷新天气。
  - 中文输入（如“镇江”）→ 网页显示“镇江市”，时钟屏英文标签查内置常用城市拼音表（159 个城市，如 `ZHENJIANG`），未收录城市回退所属省份英文名；英文/拼音输入（如 `Zhenjiang`）直接大写显示。
  - 网页 API 处理中对查询串做百分号解码，`GetQueryParam` 缓冲区 128 → 384 以容纳 UTF-8 城市名。
- 时钟屏 `DrawLocationLabel()` 对地点标签按最多 18 字符截断（scale=2 时 214 px），避免长城市名超出 240 px 屏幕。

### 11.3 小智界面深色模式

- 小智 `LcdDisplay` 构造时读取 `Settings("display").GetString("theme", "light")`；本工程在 `CompactWifiBoardLCD::InitializeLcdDisplay()` 创建 `TankDisplay` 之前写入 `display/theme = "dark"`（仅首次写入，之后不重复写 flash）。
- 效果：小智对话界面（状态栏/气泡/字幕/表情）使用内置 `dark` 主题：黑底白字、深灰气泡、浅色边框。网页“系统”消息若显示 theme 亦为 `dark`。
- 未改动小智上游主题逻辑；若要恢复浅色，可擦除 NVS `display` 命名空间或删除该段写入代码。

## 12. 修复记录（v4）：`http://cybertank.local` 无法访问

**原因**：原 `mdns_responder.cc` 为自写极简应答器，存在多处不符合 RFC 6762 的实现：
- 对普通组播查询（QU=0）只回**单播**到查询源端口，而 iOS/macOS/Windows 等解析器要求组播应答（224.0.0.251:5353）或 QU 置位的单播应答，因此常常被丢弃；
- 只解析并应答报文里的**第一个问题**，客户端一次查询同时带 A + AAAA（QDCOUNT=2）且 AAAA 在前时，A 记录永远不会被回答；
- 未做 mDNS 探测/冲突处理、未处理 legacy 单播查询（源端口≠5353）、组播成员绑定 `INADDR_ANY` 等。

**修复**：
- 引入 ESP-IDF 官方 `espressif/mdns` 组件（`^1.16.1`，写入 `main/idf_component.yml`，仅对 `BOARD_TYPE_BREAD_COMPACT_WIFI_LCD` 生效；`main/CMakeLists.txt` 增加 `mdns` 依赖）。
- `main/cyber/mdns_responder.cc` 改为在 STA 连上 WiFi 并取得 IP 后调用：
  - `mdns_init()`、`mdns_hostname_set("cybertank")`（→ `cybertank.local`）、`mdns_instance_name_set("Cyber Tank")`；
  - `mdns_service_add(nullptr, "_http", "_tcp", 80, txt, 2)` 发布 HTTP 服务；
  - 串口日志 `CyberMdns: mDNS ready: http://cybertank.local -> <IP> (HTTP :80)`。
- 官方组件自动处理 QM 组播/QU 单播应答、多问题查询、AAAA(A) 响应、探测与冲突、网卡/IP 变化。

**仍无法访问时的排查（客户端/路由器因素）**：
1. 部分 **Android 浏览器/系统不解析 `.local`**（系统无 mDNS 到浏览器解析链路），请改用设备 IP；iOS Safari / macOS / Windows 10+ 支持 `.local`。
2. 路由器开启 **AP 隔离 / 访客网络 / 组播过滤（IGMP snooping 误拦）** 时，局域网 mDNS 无法互通，请关闭或改用 IP。
3. 手机连接的是 5GHz SSID 而设备连的是 2.4GHz 另一个隔离网段时无法互通；确保同一网段。
4. 用设备 IP 打开网页后，“设备信息”卡片会显示当前 IP，可加入浏览器书签。

## 13. 修复记录（v5）：唤醒小智后很快退出

**现象**：说“小智小智”后小智界面出现，但一会就退回鱼缸。

**可能原因与对应修复**：
1. **内部 RAM 紧张导致语音通道（WebSocket/TLS）打开失败**：唤醒后小智需要建立 WSS 连接并启动 Opus/AFE 音频处理，内部 RAM 不足时会在连接/hello 阶段失败并回到 `Idle`，界面随即切回鱼缸。本次腾出约 20–60 KB 内部 RAM：
   - `cyber_tank`（6 KB）与 `cyber_wx`（10 KB）任务栈改用 `xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)` 放到 PSRAM（失败自动回退内部 RAM）；
   - `MdnsResponder` 不再创建独立轮询任务，联网后在 `TankController` 任务里直接初始化官方 mDNS；
   - 板级 `config.json` 增加 `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`（WiFi/LWIP 缓冲优先 PSRAM），并收紧 mDNS 配置（`MAX_SERVICES=2`、`TASK_STACK_SIZE=3072`）。
2. **对话结束回鱼缸太快**：`kIdleDebounceMs` 由 1000 ms 改为 3000 ms，小智回到待机后多停留 3 秒再切回鱼缸，避免刚结束/刚出错就被切走。
3. **需区分“会话正常结束”与“设备重启/崩溃”**：新增日志（串口 115200）：
   - 启动时：`CyberTank: TankController started | reset=<复位原因> | internal_free=<内部堆> | psram_free=<PSRAM> KB`
   - 状态变化时：`CyberTank: XiaoZhi state=<状态码> | int_free=<内部堆> B | psram_free=<PSRAM> KB`
   - 状态码：3=Idle、4=Connecting、5=Listening、6=Speaking、8=Upgrading、9=Activating。
   - 若唤醒后 `reset=` 变成 `SW_CPU_RESET`/`BROWNOUT` 等，说明是重启而非状态回退（检查供电/音量/崩溃日志）；若只是 `state=3` 且 `int_free` 很低，则仍是内存问题，可进一步停用网页服务或降低亮度/音量。
   - 网页“系统”消息栏会保留最近错误（如 `Failed to connect to websocket server` / `SERVER_TIMEOUT`），可对照判断。

**验证**：`tools\build.ps1` 编译通过（`0x2de710`），整包 `release/cyber_fish_tank_xiaozhi_merged.bin` 已更新。若仍复现，请提供串口日志中上述几行（特别是 `reset=` 与 `XiaoZhi state=` 的堆余量），便于进一步定位。

## 14. Passport 风格功能（v6）

参考 https://github.com/manchunx7-bit/passport-os 的功能划分（时钟 · 天气 · 语音 · 音乐 · 电台 · 霓虹黑主题 · 小智语音工具 · Windows/macOS 伴侣），在保留赛博鱼缸与 240×240 硬件约束下实现到本工程：

### 14.1 音乐 · 电台（`media_catalog.*` + `media_player.*`）

- **预设目录**：电台 8 个（中国之声/经济之声/凤凰资讯为 HLS m3u8+TS；第一财经/上海新闻/广东新闻/陕西新闻/羊城交通为轻听 64k MP3）；音乐 8 个（怀旧音乐/清晨音乐/两广之声/广东音乐之声/北京音乐广播/上海动感101/上海经典947/江苏经典流行音乐，轻听 64k MP3）。播放地址来自 passport-os 验证过的公开直播源。
- **播放器**：独立任务 `cyber_media`（PSRAM 栈 14 KB，优先级 4）。`esp_http_client` 流式读取（含重定向、HTTPS 证书包、`icy-metaint` 元数据剥离、UA 伪装），`esp_audio_simple_dec` 解码（MP3/AAC(ADTS)/FLAC/M4A/OGG/WAV/TS），单/双声道混为单声道并线性重采样到 24 kHz，再通过 `Board::GetAudioCodec()->OutputData()` 写入小智既有 I2S/MAX98357A 输出（不新增 I2S 占用；音量沿用系统音量设置）。
- **HLS**：主列表自动跳转子列表，按顺序拉取分片并保持 TS 解码器跨分片复用；直播列表刷新时用 `last_seg` 避免重复播放，点播 `#EXT-X-ENDLIST` 播完停止。
- **互斥与生命周期**：同一时间只播放一路；唤醒小智/进入配网/离开待机时 `TankController` 自动 `Stop()` 并让出音频通道；停止等待上限 3.5 s；HTTP 连接超时 3.5 s、失败最多重试 3 次，兼顾弱网可用性与及时退出。
- **媒体屏**：第三个屏幕模式 `TankMode::kMedia`（霓虹黑：标题大字、RADIO/MUSIC 副标题、状态色、14 条跳动频谱、`WEB: CYBERTANK.LOCAL`），BOOT 单击按 鱼缸→时间天气→音乐电台 循环，网页/伴侣/语音工具也可切换。
- **接口**：`GET /api/media?action=list` 返回目录 JSON；`play&kind=radio|music&index=N`；`stop`；`play_url&kind=...&url=<URL编码>&title=...`（http/https 直链或含 m3u8 的地址）；`/api/status` 增加 `media{kind,state,active,index,title,subtitle}`。

### 14.2 8 项小智语音工具（`voice_tools.cc`，MCP）

| # | 工具名 | 说明 |
| --- | --- | --- |
| 1 | `self.get_time_weather` | 当前日期/星期/时间 + 城市、天气、温度、湿度、高低温（中文口语化） |
| 2 | `self.set_weather_city` | 设置天气城市（中文或拼音/英文），调用 Open-Meteo 地理编码并刷新 |
| 3 | `self.switch_view` | 切换屏幕：fish / clock / media（也接受 鱼缸/时间天气/音乐电台） |
| 4 | `self.feed_fish` | 播放投喂动画（必要时先切回鱼缸）并返回投喂颗粒数 |
| 5 | `self.play_radio` | 按名称或序号播放电台（如“中国之声”“1”），留空返回电台列表 |
| 6 | `self.play_music` | 按名称/序号播放音乐台，或 `url` 参数播放自定义音频直链/m3u8 |
| 7 | `self.stop_media` | 停止音乐/电台播放 |
| 8 | `self.set_device` | 调节音量（0-100）和/或屏幕亮度（0-100） |

工具在 `TankController::Init()`（协议初始化之前）通过 `McpServer::AddTool` 注册，开机会随 `tools/list` 上报给小智服务端。投喂逻辑改为仅要求当前模式为鱼缸，不再要求鱼缸正在显示，因此对话中（小智界面）也能投喂。

### 14.3 霓虹黑主题

- 小智 LVGL `dark` 主题配色改为霓虹黑：背景 `#05070D`、文字 `#E8FBFF`、对话底 `#0B1320`、用户气泡 `#0E4B5A`、小智气泡 `#141D2E`、系统文字 `#8FF4FF`、描边 `#00E5FF`、低电 `#FF2D6F`；板级仍固定 `display/theme=dark`。
- 原时间天气屏与鱼缸保持黑底青色霓虹风格；媒体屏加入粉/青/绿霓虹频谱与 ON AIR 标识，整体统一为霓虹黑。

### 14.4 Windows / macOS 伴侣（`companion/`）

- `companion/cyber_tank_companion.py`：纯 Python 标准库（tkinter + urllib + zlib），无第三方依赖。后台线程每 2 s 拉 `/api/status`、每 0.5 s 拉 `/api/frame`（120×120 RGB565→RGB→内存 PNG→Tk 显示），主线程负责界面；提供设备地址切换（默认 `cybertank.local`，可填 IP，记忆到 `~/.cyber_tank_companion.json`）、小智开始/停止对话、屏幕三模式切换、投喂、天气城市设置/自动定位、电台/音乐列表（从 `/api/media?action=list` 同步）+ 自定义链接播放 + 停止、音量/亮度滑条。
- 启动：Windows `start_windows.bat`；macOS `start_macos.command`（`chmod +x`）。打包脚本：`build_windows.ps1`（PyInstaller onefile）、`build_macos.sh`（.app）。
- 说明：未在 macOS 真机上验证（本机为 Windows）；代码只用跨平台 API，界面使用微软雅黑/系统回退字体。

### 14.5 已知限制

1. **音乐不是 QQ 音乐/网易云账号点歌**：passport-os 的 QQ/网易云直连需要扫码登录与专用加密 API（数千行且强依赖其 UI/内存），本次以公开音乐台 + 自定义音频直链实现“音乐”能力，覆盖 8 个轻听音乐台与任意可公开访问的 MP3/AAC/FLAC/m3u8。后续如需账号点歌，可在此基础上接入。
2. **未实物验证**：媒体出声、HLS 连续播放、媒体屏与唤醒互斥、伴侣实际连接需要在板子上确认；编译、链接与主机侧渲染已通过。
3. **内存**：媒体任务栈与缓冲在 PSRAM；HTTPS 自定义流仍使用内部 RAM 做 TLS 握手，建议网络较紧时优先使用 HTTP 直播源。

---

## 15. 媒体源实测核验与播放健壮性（v6.1）

### 15.1 全部预设源逐条实测（2026-12-31）

用 `curl -r 0-2000`（UA 伪装）逐个请求 `media_catalog.cc` 内 13 个蜻蜓频道 ID 与 3 个 HLS 列表，结论：

- **13 个蜻蜓 64k MP3 直播流全部返回 `HTTP 200 / audio/mpeg`**，且能持续读出几十 KB 音频数据（直播流会忽略 Range、从当前帧位置开始下发）。仅 `332`（北京音乐广播）首次请求出现一次连接超时，连续重试 3 次均 200，判定为偶发跨运营商抖动。
- **3 个 HLS 列表均 200**：
  - 中国之声为 **master playlist**（`#EXT-X-STREAM-INF`），子列表指向 `http://36.156.179.40/...?wsSession=...`，分片为带完整 query 的相对 TS（`1798721067.ts?wsSession=...&wsApp=HLS`）；`PlayHls` 的主列表跳转与 `ResolveUrl` 拼接均能正确解析（实测拼出的 URL 返回 `206 video/MP2T`，首字节 `0x47` 为 TS 同步头）。
  - 经济之声、凤凰资讯为 media playlist，相对分片（含 `?txspiseq=`）同样可解析；分片返回 `video/mp2t`，首字节 `0x47`。
- `DetectType` 对直播流的兜底路径有效：起始字节不是 MP3 帧头时依靠 `Content-Type: audio/mpeg` 判定为 MP3；TS 分片依靠 `0x47` 同步头/`mp2t` 判定为 TS。

结论：**当前 8 电台 + 8 音乐台的源全部可用，无需替换**。另实测 39 个备用蜻蜓频道 ID 返回 200（`270 4906 1600 1926 4974 2808 1667 1883 5025 1652 1089 5013 1809 1610 4877 1902 1671 4875 4871 1739 1929 273 1612 1110 4979 2806 1669 1758 1272 1733 1949 3967 1840 336 266 1133 4886 4967`），后续若某台失效可从这批 ID 中挑选替换（网址格式 `http://lhttp.qingting.fm/live/<ID>/64k.mp3`）。

### 15.2 据此做的健壮性修复（`media_player.cc`）

1. `StreamConn::Open()`：连接超时 `1200 ms → 3500 ms`；新增最多 3 次连接重试（间隔 400 ms），每次回到**原始 URL** 重新走重定向（避免带临时 token 的重定向目标过期）；`esp_http_client_open()` 失败或 5xx 触发重试，4xx 视为永久错误直接返回。
2. `PlayDirect()`：首包等待 `300×5 ms → 700×5 ms`（3.5 s）；**直播 MP3 帧头对齐**——首块数据若不是从帧同步头开始，向前扫描 `0xFF Ex`（排除 AAC ADTS）并丢弃前缀再喂解码器，减少开播爆音与解码器 resync 时间。
3. `PlaySegment()`：分片短暂无数据容忍 `300×5 ms → 400×5 ms`（2 s）。

对应的串口日志：`CyberMedia: retry media connect (2/3)` 表示发生过一次连接重试；`media connect failed` / `media HTTP status=` 连续出现 3 次才会最终置为 `error`。

### 15.3 仍未实物验证

以上均为**主机侧网络实测 + 代码路径核对**，尚未在 ESP32-S3 板子上实际出声验证。上板后请重点看 `CyberMedia: play ...` 与 `decoder opened` 类日志、HLS 分片是否连续、以及唤醒小智时是否按时停播。

## 16. 首页时钟天气 + 网络收音机 + BOOT 多击手势（v7.0，目录 G:\KwDownload\11）

### 16.1 硬件引脚核对（全部与 XIAOZHI AI BASEBOARD V1 一致）

| 功能 | GPIO | 板级宏 |
|---|---|---|
| ST7789 240×240 SPI MOSI/SCLK/CS/DC/RST/BLK | 47/21/41/40/45/42 | `DISPLAY_*` |
| INMP441 I2S WS/SCK/SD | 4/5/6 | `AUDIO_I2S_MIC_GPIO_*` |
| MAX98357A I2S DIN/BCLK/LRC | 7/15/16 | `AUDIO_I2S_SPK_GPIO_*` |
| BOOT 按键 / WS2812 | 0 / 48 | `BOOT_BUTTON_GPIO` / `BUILTIN_LED_GPIO` |

### 16.2 首页与调度

- 默认启动界面（默认 `TankMode::kClock`）改为**首页**：上方日期 + 大号时钟 + 中文城市天气（含天气图标/高低温/湿度，雨雪粒子），下方**网络收音机**面板（中文电台名、英文副标题、序号、播放/暂停图标、频谱、ON AIR/LOADING/STOPPED 状态、手势提示）。新增 12×12 中文字库 `font_cn12.h`（`tools/gen_cn_font.py` 生成，仅嵌入实际用字）。
- 小智语音唤醒（"小智小智"）仍有对话时让出屏幕/音频；**对话结束后无对话超过 2 秒**（`kIdleDebounceMs = 2000`）自动切回首页。
- 赛博鱼缸保留为可选画面（四击或语音/网页切换），不再作为默认启动界面。

### 16.3 BOOT 键（GPIO0）手势

| 手势 | 首页时行为 | 小智界面时行为 |
|---|---|---|
| 短按 | 播放 / 暂停当前电台 | 开始 / 停止对话 |
| 双击 | 下一台 | — |
| 三击 | 上一台 | — |
| 长按（2s） | 切换 广播电台 / 音乐台 | 开始 / 停止对话 |
| 四击 | 首页 / 鱼缸 / 媒体大屏循环 | — |

未配网时长按/短按仍可进入配网 AP；手势在按钮回调里只投递命令，实际播放由 `TankController` 任务执行，避免按钮任务栈风险。

### 16.4 电台目录（12 + 8，2027-01-01 实测）

电台：中国之声、经济之声、音乐之声、环球资讯、北京交通广播、上海交通广播、江苏交通广播、第一财经、上海新闻广播、广东新闻广播、羊城交通、陕西新闻广播。音乐台保留 8 个轻听音乐频道。

## 17. 2027-01-01 修复记录（电台无声 / 首页压字 / 定位偏移 / 网页控制台）

### 17.1 电台一直 LOADING、没有声音（根因：I2S 输出被关后写音频永久阻塞）

小智待机时 `AudioService::CheckAndUpdateAudioPowerState()` 会 `codec_->EnableOutput(false)`（即 `i2s_channel_disable`），随后停掉电源定时器不再打开。媒体播放复用小智 codec，待机时直接写 → `i2s_channel_write(..., portMAX_DELAY)` 会去抢驱动持有的二值信号量而**永久阻塞**，`SetState(kPlaying)` 永远执行不到，屏幕停在 LOADING，且 `Stop()` 也停不掉这个任务。修复：

- `media_player.cc`：起播前 `AcquireOutput()` 主动 `EnableOutput(true)`，结束/失败时 `ReleaseOutput()` 归还，避免与电源定时器状态不一致。
- `media_player.cc`：新增播放看门狗 `MediaPlayer::Tick()`（由 `TankController` 循环调用），连接/缓冲超过 20 s 自动判失败并踢出任务，不再无反馈地卡死。
- `no_audio_codec.cc`：`Write()` 增加 `output_enabled_` 前置判断，并把 `portMAX_DELAY` 改为 1.2 s 有界等待 + 失败告警（不 `ESP_ERROR_CHECK` 崩机）。这是兜底，任何路径都不会再把播放任务写死。
- HLS 分片缓冲释放改用 `heap_caps_free`（原本 `free()` 释放 PSRAM 指针）。

### 17.2 首页天气字体重叠

原布局温度 `scale=3` 占 y86–107 / x74–125，天气状况画在 (118, 92) 直接压在温度上；底部频谱条最高 31 px（顶端 y175）压住 y172 的英文副标题。修复（`clock_screen.cc`）：

- 天气区重排：图标 (34,90)，城市名 y64、温度 y80（scale4 → 28 px，`x=68`）、状况行 y90（`x = 68 + 温度实际宽度 + 8`，并做右边界钳制）、高低温/湿度 y113，行间不重叠。
- 频谱条基准线 206 → 204，能量幅度 26 → 17（最高 22 px，顶端 182），不再压副标题。
- `tools/preview_home.py` 同步更新坐标，`tools/home_preview.png` 可先在设计机上核对版面。

### 17.3 位置信息不对

原来只有 ip-api / ipwho / ipinfo 三家境外库，国内宽带常被出口 IP 带到省会。修复（`weather_service.cc`）：

- 新增国内区县级 IP 源：`qifu-api.baidubce.com`（省/市/区县 + 坐标）、`api.vore.top`（info1/2/3 + 坐标），置于境外库之前。
- 拿到区县后回查 Open-Meteo 地理编码，把坐标精确到区县中心（如“镇江市丹阳市”），并补全江苏区县拼音（丹阳/扬中/句容/溧阳/宜兴/江阴/张家港/常熟/昆山…）供时钟屏显示。
- 新增“按经纬度直接定位”通道 `SetCoordsAndWait()`：`/api/location?mode=coords&lat=&lon=&name=`，写入 NVS 后立即取天气。
- 定位来源落盘（`loc_source`），状态接口多返回 `weather.source/lat/lon`，网页一眼看出是不是 IP 猜的。

### 17.4 网页控制台（http://cybertank.local 或设备 IP）

- 媒体：新增 `⏮ / ⏸ / ⏭` 与 `/api/media?action=next|prev|toggle`，不必再靠按键切台。
- 定位：显示当前位置/来源/经纬度，常用城市快捷 chips（丹阳、镇江、常州、南京、苏州…）、城市搜索、经纬度输入三选一。
- 修复：天气/定位卡片不再随屏幕模式隐藏；亮度滑动条误改音量标签的 bug；`setProvince()` 改为 `relocate()`。
