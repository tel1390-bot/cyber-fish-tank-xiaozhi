#pragma once

#include <atomic>
#include <cstdint>
#include <freertos/FreeRTOS.h>

namespace cyber {

struct WeatherSnapshot {
    bool location_valid = false;
    bool locating = false;
    bool weather_valid = false;
    float lat = 0.0f;
    float lon = 0.0f;
    char location_name[40] = "未设置";   // 中文城市展示名，如“江苏镇江市”
    char city[40] = {0};               // 中文城市名（如“镇江市”），用于 NVS 缓存版本判断
    char location_label[24] = "AUTO";  // 时钟屏大写英文城市名，如 ZHENJIANG
    float temp = 0.0f;
    float tmax = 0.0f;
    float tmin = 0.0f;
    int humidity = 0;
    int code = 0;
    uint32_t last_ok_ms = 0;       // 上次天气成功时的开机毫秒数（0=从未成功）
    uint32_t last_attempt_ms = 0;  // 上次天气尝试时刻
};

// 按公网 IP 定位省份 + Open-Meteo 天气（后台任务，不阻塞刷屏；对时由小智 OTA 服务器时间 + SNTP 完成）
class WeatherService {
public:
    static WeatherService& GetInstance();

    // 加载 NVS 缓存位置、初始化锁与后台任务（可重复调用）
    void Init();
    // 触发一次按 IP 重新定位并等待结果（供网页 API 调用），timeout_ms 为最长等待毫秒
    bool RequestRelocateAndWait(uint32_t timeout_ms);
    // 手动设置城市（中文或英文/拼音，Open-Meteo 地理编码解析到城市级经纬度）
    bool SetCityAndWait(const char* city, uint32_t timeout_ms);
    // 异步触发一次重新定位（BOOT 长按）
    void RequestRelocateAsync();
    WeatherSnapshot Snapshot() const;

    static const char* WeatherLabel(int code);
    static bool IsRainCode(int code);
    static bool IsSnowCode(int code);
    static uint32_t UptimeMs();

private:
    WeatherService() = default;

    static void TaskEntry(void* arg);
    void TaskLoop();
    bool LocateByIP();
    bool ResolveCity(const char* query);
    bool FetchWeather();
    void SaveLocationToNvs(const WeatherSnapshot& s) const;
    void LoadLocationFromNvs();
    void Publish(const WeatherSnapshot& s);

    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
    void* task_ = nullptr;
    WeatherSnapshot state_ = {};
    std::atomic<uint32_t> relocate_req_seq_{0};
    std::atomic<uint32_t> relocate_done_seq_{0};
    std::atomic<uint32_t> relocate_ok_seq_{0};
    std::atomic<uint32_t> manual_req_seq_{0};
    std::atomic<uint32_t> manual_done_seq_{0};
    std::atomic<uint32_t> manual_ok_seq_{0};
    char manual_city_[64] = {0};
    uint32_t last_locate_attempt_ms_ = 0;
    bool inited_ = false;
    char* resp_buf_ = nullptr;
};

}  // namespace cyber
