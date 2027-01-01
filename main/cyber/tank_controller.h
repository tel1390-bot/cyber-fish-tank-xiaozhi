#pragma once

#include "clock_screen.h"
#include "cyber/tank_display.h"
#include "cyber/weather_service.h"

#include <atomic>
#include <cstdint>

namespace cyber {

enum class TankMode : uint8_t {
    kFish = 0,   // 热带鱼缸（可选画面）
    kClock = 1,  // 首页：时钟 + 日期 + 天气 + 下方网络收音机（默认启动界面）
    kMedia = 2,  // 音乐 / 电台大屏
};

enum class RadioCmd : uint8_t {
    kNone = 0,
    kToggle,     // 播放 / 暂停
    kNext,       // 下一台
    kPrev,       // 上一台
    kBand,       // 切换 电台 / 音乐台
    kCycleView,  // 循环画面（首页 / 鱼缸 / 媒体大屏）
};

// 赛博鱼缸 + 小智显示调度：
//  - 小智待机（Idle）且 WiFi 已连接时，暂停 LVGL 定时器，由本模块把鱼缸/时间天气直接刷到 ST7789
//  - 唤醒词 / 对话 / 配网 / 激活等任何非待机状态：立即让出屏幕给小智 LVGL 界面
class TankController {
public:
    static TankController& GetInstance();

    // 在板级初始化、TankDisplay 创建后调用（创建 240x240 画面缓冲与渲染任务）
    void Init(TankDisplay* display);

    TankMode Mode() const { return static_cast<TankMode>(mode_.load()); }
    const char* ModeName() const { return ModeNameOf(Mode()); }
    static const char* ModeNameOf(TankMode mode);

    // 线程安全接口（网页 / 按键）
    void RequestMode(TankMode mode);
    void ToggleMode();
    void RequestRadio(RadioCmd cmd);
    void RequestFeed();
    int RequestFeedAndWait(uint32_t timeout_ms);
    // 网页“重新配网”：延迟停止网页服务并进入小智配网 AP 模式
    void RequestWifiConfig();
    // wifi_board 进入配网前回调：停止网页服务并让出屏幕
    void OnEnterConfigMode();

    bool IsTankShown() const { return tank_shown_.load(); }

private:
    TankController() = default;

    static void TaskEntry(void* arg);
    void TaskLoop();
    void ProcessCommands();
    void ProcessRadioCommand();
    void RenderFrame(int64_t now_ms);
    void UpdateLed(int64_t now_ms);
    gfx::ClockWeather BuildClockWeather() const;
    void StartWebServicesIfNeeded();
    void PublishPreviewIfDue(int64_t now_ms);

    TankDisplay* display_ = nullptr;
    std::atomic<uint8_t> mode_{static_cast<uint8_t>(TankMode::kClock)};
    std::atomic<uint8_t> pending_mode_{0xFF};
    std::atomic<uint8_t> radio_cmd_{0};
    std::atomic<bool> tank_shown_{false};
    std::atomic<uint32_t> feed_req_seq_{0};
    std::atomic<uint32_t> feed_done_seq_{0};
    std::atomic<int> feed_last_{0};
    std::atomic<uint32_t> wifi_cfg_req_ms_{0};
    std::atomic<bool> suppress_tank_{false};
    void* task_ = nullptr;

    uint16_t* frame_ = nullptr;
    gfx::ClockScreen clock_screen_;
    float cycle_pos_ = 0.0f;
    int64_t idle_since_ms_ = 0;
    int64_t last_frame_ms_ = 0;
    int64_t last_clock_draw_ms_ = 0;
    int64_t last_preview_ms_ = 0;
    int64_t last_web_attempt_ms_ = 0;
    bool clock_dirty_ = true;
    int64_t fish_clock_sec_ = -1;
    int fish_hour_ = -1;
    int fish_min_ = 0;
    int last_logged_state_ = -1;
    bool weather_started_ = false;
    bool sntp_started_ = false;
    bool mdns_started_ = false;
    // 板载 WS2812：0=交给设备状态机，1=音乐律动，2=整点/半点彩灯
    uint8_t led_mode_ = 0;
    int64_t led_last_ms_ = 0;
};

}  // namespace cyber
