#include "cyber/tank_controller.h"

#include "cyber/mdns_responder.h"
#include "cyber/media_player.h"
#include "cyber/voice_tools.h"
#include "cyber/tank_scene.h"
#include "cyber/web_server.h"

#include "application.h"
#include "board.h"
#include "device_state.h"
#include "wifi_board.h"

#include <cstdio>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_netif_sntp.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/task.h>
#include <sys/time.h>
#include <time.h>
#include <wifi_manager.h>

#define TAG "CyberTank"

namespace cyber {

namespace {

constexpr int kFrameW = 240;
constexpr int kFrameH = 240;
constexpr int64_t kIdleDebounceMs = 3000;  // 进入待机后延迟 3s 再显示鱼缸（避免对话刚结束就切走）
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

}  // namespace

TankController& TankController::GetInstance() {
    static TankController instance;
    return instance;
}

const char* TankController::ModeNameOf(TankMode mode) {
    switch (mode) {
        case TankMode::kClock: return "时间天气";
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
    // 渲染任务栈放到 PSRAM，给语音/TLS 留出内部 RAM（栈只在渲染时使用，PSRAM 访问足够）
    if (xTaskCreatePinnedToCoreWithCaps(TaskEntry, "cyber_tank", 6144, this, 3,
                                        reinterpret_cast<TaskHandle_t*>(&task_), 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        xTaskCreatePinnedToCore(TaskEntry, "cyber_tank", 6144, this, 3,
                                reinterpret_cast<TaskHandle_t*>(&task_), 1);
    }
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
    // 鱼缸 -> 时间天气 -> 音乐电台 -> 鱼缸
    const uint8_t next = static_cast<uint8_t>((static_cast<uint8_t>(Mode()) + 1) % 3);
    RequestMode(static_cast<TankMode>(next));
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

    // 时间天气
    const WeatherSnapshot wx = WeatherService::GetInstance().Snapshot();
    const bool precip = wx.weather_valid && wx.location_valid &&
                        (WeatherService::IsRainCode(wx.code) || WeatherService::IsSnowCode(wx.code));
    const int64_t interval = precip ? 100 : 1000;
    if (!clock_dirty_ && now_ms - last_clock_draw_ms_ < interval) return;

    const time_t t = time(nullptr);
    struct tm tm_val = {};
    localtime_r(&t, &tm_val);
    const bool time_valid = (tm_val.tm_year + 1900) >= 2024;
    const gfx::ClockWeather cw = BuildClockWeather();
    clock_screen_.DrawClock(frame_, cw, tm_val, time_valid, 0.0f);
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

        if (tank_shown_.load()) {
            RenderFrame(now_ms);
        }
    }
}

}  // namespace cyber
