#pragma once

#include <cstdint>
#include <time.h>

namespace gfx {

// 时间天气屏使用的天气摘要（由 TankApp 从 weather::Snapshot 转换而来）
struct ClockWeather {
    bool valid = false;        // 天气数据是否有效
    bool location_valid = false;
    float temp = 0.0f;
    float tmax = 0.0f;
    float tmin = 0.0f;
    int humidity = 0;
    int code = 0;
    char location_label[24] = "AUTO";  // 大写英文城市名，如 ZHENJIANG
};

// 240x240 时间天气屏、雨雪粒子与配网/联网提示屏绘制
class ClockScreen {
public:
    // 绘制时钟/天气画面；time_valid=false 时显示等待 NTP 对时提示
    // dt_sec 为距上次绘制的时间，用于推进雨雪粒子；返回 true 表示当前有降水粒子动画
    bool DrawClock(uint16_t* fb, const ClockWeather& weather, const struct tm& tm,
                   bool time_valid, float dt_sec);

    static void Fill(uint16_t* fb, uint16_t color);
    static void FillRect(uint16_t* fb, int x, int y, int w, int h, uint16_t color);
    static void DrawLine(uint16_t* fb, int x0, int y0, int x1, int y1, uint16_t color);
    static void FillCircle(uint16_t* fb, int cx, int cy, int r, uint16_t color);
    static void FillTriangle(uint16_t* fb, int x0, int y0, int x1, int y1, int x2, int y2,
                             uint16_t color);

    // 5x7 点阵文字（自动转大写），x 为左边界，y 为顶边
    static int DrawText(uint16_t* fb, int x, int y, const char* text, int scale, uint16_t color);
    static int DrawTextCentered(uint16_t* fb, int cx, int y, const char* text, int scale,
                                uint16_t color);
    static int TextWidth(const char* text, int scale);

    // 音乐/电台媒体屏：标题(ASCII)、副标题、状态(playing/stopped/...)、相位(动画)
    static void DrawMedia(uint16_t* fb, const char* title, const char* subtitle,
                          const char* state, bool active, float phase);

    // 覆盖式提示屏（配网/联网/等待对时）
    static void DrawWaitingTime(uint16_t* fb);
    static void DrawSetupInfo(uint16_t* fb, const char* ap_ssid);
    static void DrawConnecting(uint16_t* fb, const char* ssid);
    static void DrawNetworkInfo(uint16_t* fb, bool ok, const char* ip, const char* host);
    static void DrawMessage(uint16_t* fb, const char* line1, const char* line2);

private:
    struct RainDrop {
        int16_t x;
        int16_t y;
        int16_t len;
        int16_t speed;
    };
    static constexpr int kMaxDrops = 80;

    void InitDrops();
    void DrawPrecipitation(uint16_t* fb, bool snow, bool heavy);

    RainDrop drops_[kMaxDrops] = {};
    bool drops_ready_ = false;
};

}  // namespace gfx
