#include "cyber/tank_controller.h"

#include "cyber/mdns_responder.h"
#include "cyber/media_player.h"
#include "cyber/voice_tools.h"
#include "cyber/tank_scene.h"
#include "cyber/web_server.h"

#include "application.h"
#include "board.h"
#include "device_state.h"
#include "led/led.h"
#include "wifi_board.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_netif_sntp.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/task.h>
#include <sys/time.h>
#include <time.h>
#include <wifi_manager.h>

#define TAG "CyberTank"

namespace cyber {

namespace {

constexpr int kFrameW = 240;
constexpr int kFrameH = 240;
constexpr int64_t kIdleDebounceMs = 2000;  // 小智对话结束后无对话超过 2s 自动回到首页
constexpr int64_t kFishFrameMs = 50;       // 鱼缸 20 FPS（SPI 同步刷屏 + 渲染预算）
constexpr int64_t kPreviewIntervalMs = 150;

inline int64_t NowMs() {
    return esp_timer_get_time() / 1000;
}

// 鱼缸画面左上角小号时间（scale=2 → 每字 10x14 px）：黑底衬 + 白字描边，高对比
void DrawFishClockOverlay(uint16_t* fb, int hour, int minute) {
    char text[16];
    snprintf(text, sizeof(text), "%02d:%02d", hour, minute);
    constexpr int kScale = 2;
    const int x = 8;
    const int y = 8;
    const int w = gfx::ClockScreen::TextWidth(text, kScale);
    gfx::ClockScreen::FillRect(fb, x - 3, y - 3, w + 6, 7 * kScale + 6, 0x0000);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            gfx::ClockScreen::DrawText(fb, x + dx, y + dy, text, kScale, 0x0000);
        }
    }
    gfx::ClockScreen::DrawText(fb, x, y, text, kScale, 0xFFFF);
}

// HSV(0..255) → RGB，板载 WS2812 律动/彩灯用
void HsvToRgb(uint8_t h, uint8_t s, uint8_t v, uint8_t* r, uint8_t* g, uint8_t* b) {
    const uint16_t region = static_cast<uint16_t>(h / 43);
    const uint8_t rem = static_cast<uint8_t>((static_cast<uint16_t>(h) - region * 43) * 6);
    const uint8_t p = static_cast<uint8_t>((static_cast<uint16_t>(v) * (255 - s)) >> 8);
    const uint8_t q = static_cast<uint8_t>((static_cast<uint16_t>(v) * (255 - ((static_cast<uint16_t>(s) * rem) >> 8))) >> 8);
    const uint8_t t = static_cast<uint8_t>((static_cast<uint16_t>(v) * (255 - ((static_cast<uint16_t>(s) * (255 - rem)) >> 8))) >> 8);
    switch (region) {
        case 0: *r = v; *g = t; *b = p; break;
        case 1: *r = q; *g = v; *b = p; break;
        case 2: *r = p; *g = v; *b = t; break;
        case 3: *r = p; *g = q; *b = v; break;
        case 4: *r = t; *g = p; *b = v; break;
        default: *r = v; *g = p; *b = q; break;
    }
}

}  // namespace

TankController& TankController::GetInstance() {
    static TankController instance;
    return instance;
}

const char* TankController::ModeNameOf(TankMode mode) {
    switch (mode) {
        case TankMode::kClock: return "首页时钟收音机";
        case TankMode::kMedia: return "音乐电台";
        default: return "鱼缸";
    }
}

void TankController::Init(TankDisplay* display) {
    if (task_ || !display) return;
    display_ = display;
    frame_ = static_cast<uint16_t*>(
        heap_caps_malloc(static_cast<size_t>(kFrameW) * kFrameH * sizeof(uint16_t),
                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!frame_) {
        ESP_LOGE(TAG, "Failed to allocate 240x240 frame buffer in PSRAM");
        return;
    }
    memset(frame_, 0, static_cast<size_t>(kFrameW) * kFrameH * sizeof(uint16_t));
    tank::Start(esp_random() & 0xFFFFu);
    // 渲染任务栈必须位于内部 RAM：任务内会懒加载 WeatherService::Init() 读写 NVS，
    // Flash 读写时 cache 关闭并校验 esp_task_stack_is_sane_cache_disabled()，PSRAM 栈会触发断言。
    xTaskCreatePinnedToCore(TaskEntry, "cyber_tank", 6144, this, 3,
                            reinterpret_cast<TaskHandle_t*>(&task_), 1);
    ESP_LOGI(TAG, "TankController started | reset=%s | internal_free=%u B | psram_free=%u KB",
             Board::ResetReasonName(esp_reset_reason()),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    // 注册 8 项小智语音工具（MCP），需在协议初始化前完成
    RegisterVoiceTools();
}

void TankController::TaskEntry(void* arg) {
    static_cast<TankController*>(arg)->TaskLoop();
}

void TankController::RequestMode(TankMode mode) {
    pending_mode_.store(static_cast<uint8_t>(mode));
}

void TankController::ToggleMode() {
    // 首页 -> 鱼缸 -> 音乐电台 -> 首页
    const uint8_t next = static_cast<uint8_t>((static_cast<uint8_t>(Mode()) + 1) % 3);
    RequestMode(static_cast<TankMode>(next));
}

void TankController::RequestRadio(RadioCmd cmd) {
    radio_cmd_.store(static_cast<uint8_t>(cmd));
}

void TankController::ProcessRadioCommand() {
    const uint8_t raw = radio_cmd_.exchange(0);
    if (raw == 0) return;
    auto& player = MediaPlayer::GetInstance();
    const MediaStatus st = player.Status();
    const RadioCmd cmd = static_cast<RadioCmd>(raw);
    const bool music = st.kind == MediaKind::kMusic;
    int idx = st.index >= 0 ? st.index : 0;
    bool ok = true;

    switch (cmd) {
        case RadioCmd::kToggle:
            if (player.IsActive()) {
                player.Stop();
                ESP_LOGI(TAG, "Radio paused");
                return;
            }
            if (music) ok = player.PlayMusic(idx);
            else ok = player.PlayRadio(idx);
            break;
        case RadioCmd::kNext: {
            const int count = music ? player.MusicCount() : player.RadioCount();
            idx = (idx + 1) % count;
            ok = music ? player.PlayMusic(idx) : player.PlayRadio(idx);
            break;
        }
        case RadioCmd::kPrev: {
            const int count = music ? player.MusicCount() : player.RadioCount();
            idx = (idx - 1 + count) % count;
            ok = music ? player.PlayMusic(idx) : player.PlayRadio(idx);
            break;
        }
        case RadioCmd::kBand: {
            const bool next_music = !music;
            ok = next_music ? player.PlayMusic(0) : player.PlayRadio(0);
            ESP_LOGI(TAG, "Radio band -> %s", next_music ? "MUSIC" : "RADIO");
            break;
        }
        case RadioCmd::kCycleView:
            ToggleMode();
            return;
        default:
            return;
    }
    if (!ok) ESP_LOGW(TAG, "Radio command %u failed", raw);
}

void TankController::RequestFeed() {
    feed_req_seq_.fetch_add(1);
}

void TankController::RequestWifiConfig() {
    const int64_t now = NowMs();
    wifi_cfg_req_ms_.store(static_cast<uint32_t>(now > 0 ? now : 1));
}

int TankController::RequestFeedAndWait(uint32_t timeout_ms) {
    const uint32_t seq = feed_req_seq_.fetch_add(1) + 1;
    const int64_t start = esp_timer_get_time();
    while (feed_done_seq_.load() < seq) {
        if (esp_timer_get_time() - start > static_cast<int64_t>(timeout_ms) * 1000) return 0;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return feed_last_.load();
}

void TankController::OnEnterConfigMode() {
    suppress_tank_.store(true);
    if (MediaPlayer::GetInstance().IsActive()) {
        MediaPlayer::GetInstance().Stop();
    }
    if (WebServer::GetInstance().Running()) {
        WebServer::GetInstance().Stop();
    }
    if (tank_shown_.exchange(false)) {
        if (display_) display_->ExitTankMode();
    }
}

gfx::ClockWeather TankController::BuildClockWeather() const {
    const WeatherSnapshot s = WeatherService::GetInstance().Snapshot();
    gfx::ClockWeather cw;
    cw.valid = s.weather_valid;
    cw.location_valid = s.location_valid;
    cw.temp = s.temp;
    cw.tmax = s.tmax;
    cw.tmin = s.tmin;
    cw.humidity = s.humidity;
    cw.code = s.code;
    strlcpy(cw.location_label, s.location_label, sizeof(cw.location_label));
    strlcpy(cw.location_name, s.location_name, sizeof(cw.location_name));
    return cw;
}

void TankController::PublishPreviewIfDue(int64_t now_ms) {
    if (now_ms - last_preview_ms_ >= kPreviewIntervalMs) {
        last_preview_ms_ = now_ms;
        WebServer::GetInstance().PublishPreview(frame_);
    }
}

void TankController::StartWebServicesIfNeeded() {
    if (!mdns_started_) {
        mdns_started_ = true;
        MdnsResponder::GetInstance().Start();
    }
    if (!WebServer::GetInstance().Running() && NowMs() - last_web_attempt_ms_ > 3000) {
        last_web_attempt_ms_ = NowMs();
        WebServer::GetInstance().Start();
    }
}

void TankController::ProcessCommands() {
    ProcessRadioCommand();
    MediaPlayer::GetInstance().Tick();

    const uint8_t pm = pending_mode_.exchange(0xFF);
    if (pm != 0xFF && pm <= 2 && pm != mode_.load()) {
        mode_.store(pm);
        clock_dirty_ = true;
        last_clock_draw_ms_ = 0;
        last_frame_ms_ = 0;
        ESP_LOGI(TAG, "Tank mode -> %s", ModeName());
    }

    const uint32_t req = feed_req_seq_.load();
    if (feed_done_seq_.load() != req) {
        int fed = 0;
        // 允许在小智对话中/其他页面被语音工具触发投喂（鱼缸模拟与显示解耦）
        if (mode_.load() == static_cast<uint8_t>(TankMode::kFish)) {
            fed = tank::Feed();
            ESP_LOGI(TAG, "Feed -> %d pellets", fed);
        }
        feed_last_.store(fed);
        feed_done_seq_.store(req);
        if (tank_shown_.load()) last_frame_ms_ = 0;
    }
}

void TankController::UpdateLed(int64_t now_ms) {
    Led* led = Board::GetInstance().GetLed();
    if (!led) return;
    if (now_ms - led_last_ms_ < 33) return;  // ~30 FPS，WS2812 刷新不至于占太多
    led_last_ms_ = now_ms;

    // 1) 整点 / 半点彩灯：整点亮 25 s，半点亮 15 s（按秒判断，不用额外定时器）
    struct tm tmv = {};
    const time_t t = time(nullptr);
    localtime_r(&t, &tmv);
    const bool time_valid = (tmv.tm_year + 1900) >= 2024;
    bool chime = false;
    if (time_valid) {
        if (tmv.tm_min == 0) {
            chime = tmv.tm_sec < 25;
        } else if (tmv.tm_min == 30) {
            chime = tmv.tm_sec < 15;
        }
    }
    if (chime) {
        if (led_mode_ != 2) ESP_LOGI(TAG, "chime led on (%02d:%02d)", tmv.tm_hour, tmv.tm_min);
        led_mode_ = 2;
        const float spin = static_cast<float>(now_ms % 2400) / 2400.0f;
        const uint8_t hue = static_cast<uint8_t>(spin * 255.0f);
        const float breath =
            0.55f + 0.45f * sinf(static_cast<float>(now_ms % 1100) / 1100.0f * 6.28318f);
        uint8_t r = 0, g = 0, b = 0;
        HsvToRgb(hue, 255, static_cast<uint8_t>(45.0f + 165.0f * breath), &r, &g, &b);
        led->SetDirectColor(r, g, b);
        return;
    }

    // 2) 电台/音乐播放中：色相跟频谱重心（音调高低），亮度跟音量
    auto& player = MediaPlayer::GetInstance();
    const MediaStatus ms = player.Status();
    if (player.IsActive() && ms.state == MediaState::kPlaying) {
        led_mode_ = 1;
        const MediaVisual vis = GetVisual();
        const uint8_t hue = static_cast<uint8_t>(70 + (static_cast<uint16_t>(vis.centroid) * 150) / 255);
        const uint8_t val = static_cast<uint8_t>(8 + (static_cast<uint16_t>(vis.level) * 112) / 255);
        uint8_t r = 0, g = 0, b = 0;
        HsvToRgb(hue, 225, val, &r, &g, &b);
        led->SetDirectColor(r, g, b);
        return;
    }

    // 3) 其余情况交回设备状态机（只在切回来时刷一次，避免和状态机打架）
    if (led_mode_ != 0) {
        led_mode_ = 0;
        led->OnStateChanged();
    }
}

void TankController::RenderFrame(int64_t now_ms) {
    if (!display_ || !frame_) return;
    if (mode_.load() == static_cast<uint8_t>(TankMode::kFish)) {
        if (last_frame_ms_ != 0 && now_ms - last_frame_ms_ < kFishFrameMs) return;
        float dt = last_frame_ms_ == 0 ? 0.05f : static_cast<float>(now_ms - last_frame_ms_) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        last_frame_ms_ = now_ms;
        tank::Step(dt);
        cycle_pos_ += dt / 24.0f;
        if (cycle_pos_ >= 1.0f) cycle_pos_ -= 1.0f;
        tank::Compose(frame_, cycle_pos_);
        const time_t now_t = time(nullptr);
        if (static_cast<int64_t>(now_t) != fish_clock_sec_) {
            fish_clock_sec_ = static_cast<int64_t>(now_t);
            struct tm tmv = {};
            localtime_r(&now_t, &tmv);
            if (tmv.tm_year + 1900 >= 2024) {
                fish_hour_ = tmv.tm_hour;
                fish_min_ = tmv.tm_min;
            } else {
                fish_hour_ = -1;  // 尚未对时：不显示
            }
        }
        if (fish_hour_ >= 0) DrawFishClockOverlay(frame_, fish_hour_, fish_min_);
        if (display_->DrawRawFrame(frame_)) {
            PublishPreviewIfDue(now_ms);
        }
        return;
    }

    // 音乐 / 电台媒体屏
    if (mode_.load() == static_cast<uint8_t>(TankMode::kMedia)) {
        const MediaStatus ms = MediaPlayer::GetInstance().Status();
        const bool active = MediaPlayer::GetInstance().IsActive();
        const int64_t interval = active ? 80 : 500;
        if (!clock_dirty_ && now_ms - last_clock_draw_ms_ < interval) return;
        clock_screen_.DrawMedia(frame_, ms.ascii_title, ms.subtitle,
                                MediaPlayer::StateName(ms.state), active,
                                static_cast<float>(now_ms % 100000) * 0.004f);
        if (display_->DrawRawFrame(frame_)) {
            clock_dirty_ = false;
            last_clock_draw_ms_ = now_ms;
            PublishPreviewIfDue(now_ms);
        }
        return;
    }

    // 首页：时钟 + 日期 + 城市天气 + 下方网络收音机
    const WeatherSnapshot wx = WeatherService::GetInstance().Snapshot();
    const bool precip = wx.weather_valid && wx.location_valid &&
                        (WeatherService::IsRainCode(wx.code) || WeatherService::IsSnowCode(wx.code));
    const MediaStatus ms = MediaPlayer::GetInstance().Status();
    const bool radio_anim = MediaPlayer::GetInstance().IsActive();
    const int64_t interval = (precip || radio_anim) ? 100 : 1000;
    if (!clock_dirty_ && now_ms - last_clock_draw_ms_ < interval) return;

    const time_t t = time(nullptr);
    struct tm tm_val = {};
    localtime_r(&t, &tm_val);
    const bool time_valid = (tm_val.tm_year + 1900) >= 2024;
    const gfx::ClockWeather cw = BuildClockWeather();
    gfx::HomeRadio hr;
    hr.active = MediaPlayer::GetInstance().IsActive();
    hr.playing = ms.state == MediaState::kPlaying;
    hr.buffering = ms.state == MediaState::kConnecting || ms.state == MediaState::kBuffering;
    hr.error = ms.state == MediaState::kError;
    const bool music = ms.kind == MediaKind::kMusic;
    hr.total = music ? MediaPlayer::MusicCount() : MediaPlayer::RadioCount();
    hr.index = ms.index >= 0 ? ms.index + 1 : 1;
    if (ms.kind == MediaKind::kNone || ms.index < 0) {
        strlcpy(hr.name, "中国之声", sizeof(hr.name));
        strlcpy(hr.subtitle, "CHINA VOICE", sizeof(hr.subtitle));
    } else {
        strlcpy(hr.name, ms.title, sizeof(hr.name));
        strlcpy(hr.subtitle, ms.ascii_title, sizeof(hr.subtitle));
    }
    clock_screen_.DrawHome(frame_, cw, tm_val, time_valid, hr,
                           static_cast<float>(now_ms % 100000) * 0.004f);
    if (display_->DrawRawFrame(frame_)) {
        clock_dirty_ = false;
        last_clock_draw_ms_ = now_ms;
        PublishPreviewIfDue(now_ms);
    }
}

void TankController::TaskLoop() {
    // 等待 Board / Application / WiFi 管理器完成初始化
    vTaskDelay(pdMS_TO_TICKS(500));
    auto& app = Application::GetInstance();
    auto& wm = WifiManager::GetInstance();

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(15));
        const int64_t now_ms = NowMs();

        const bool sta_ok = wm.IsConnected() && !wm.IsConfigMode();
        if (sta_ok) {
            // 限制发射功率到 7dBm，降低 USB 供电下 WiFi 峰值电流
            esp_wifi_set_max_tx_power(28);
            if (!sntp_started_) {
                sntp_started_ = true;
                setenv("TZ", "CST-8", 1);
                tzset();
                esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
                    3, ESP_SNTP_SERVER_LIST("ntp.aliyun.com", "ntp.tencent.com", "pool.ntp.org"));
                cfg.wait_for_sync = false;
                cfg.smooth_sync = false;
                if (esp_netif_sntp_init(&cfg) != ESP_OK) {
                    ESP_LOGW(TAG, "SNTP init failed");
                } else {
                    ESP_LOGI(TAG, "SNTP started (CST-8)");
                }
            }
            StartWebServicesIfNeeded();
            if (!weather_started_) {
                weather_started_ = true;
                WeatherService::GetInstance().Init();
            }
        } else {
            if (WebServer::GetInstance().Running()) {
                WebServer::GetInstance().Stop();
            }
        }

        // 网页“重新配网”请求：等响应发出后停止服务并进入小智配网 AP
        const uint32_t cfg_req = wifi_cfg_req_ms_.load();
        if (cfg_req != 0 && now_ms - static_cast<int64_t>(cfg_req) >= 350) {
            wifi_cfg_req_ms_.store(0);
            suppress_tank_.store(true);
            ESP_LOGI(TAG, "Entering XiaoZhi WiFi config mode (requested from web)");
            if (WebServer::GetInstance().Running()) WebServer::GetInstance().Stop();
            if (tank_shown_.exchange(false)) {
                if (display_) display_->ExitTankMode();
            }
            static_cast<WifiBoard*>(&Board::GetInstance())->EnterWifiConfigMode();
            idle_since_ms_ = 0;
            continue;
        }

        const DeviceState state = app.GetDeviceState();
        if (static_cast<int>(state) != last_logged_state_) {
            last_logged_state_ = static_cast<int>(state);
            ESP_LOGI(TAG, "XiaoZhi state=%d | int_free=%u B | psram_free=%u KB", last_logged_state_,
                     static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                     static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
        }
        if (state != kDeviceStateIdle) {
            suppress_tank_.store(false);
        }
        const bool want_tank = sta_ok && state == kDeviceStateIdle && !suppress_tank_.load();
        if (want_tank) {
            if (!tank_shown_.load()) {
                if (idle_since_ms_ == 0) {
                    idle_since_ms_ = now_ms;
                } else if (now_ms - idle_since_ms_ >= kIdleDebounceMs) {
                    idle_since_ms_ = 0;
                    if (display_ && display_->EnterTankMode()) {
                        tank_shown_.store(true);
                        clock_dirty_ = true;
                        last_frame_ms_ = 0;
                        last_clock_draw_ms_ = 0;
                        ESP_LOGI(TAG, "Tank on screen | mode=%s", ModeName());
                    }
                }
            }
        } else {
            idle_since_ms_ = 0;
            if (tank_shown_.load()) {
                tank_shown_.store(false);
                if (display_) display_->ExitTankMode();
                ESP_LOGI(TAG, "XiaoZhi UI on screen | state=%d", static_cast<int>(state));
            }
            // 唤醒小智/进入配网等非待机状态时停止音乐/电台，让出音频通道
            if (MediaPlayer::GetInstance().IsActive()) {
                ESP_LOGI(TAG, "Stopping media (leave idle)");
                MediaPlayer::GetInstance().Stop();
            }
        }

        ProcessCommands();
        UpdateLed(now_ms);

        if (tank_shown_.load()) {
            RenderFrame(now_ms);
        }
    }
}

}  // namespace cyber
