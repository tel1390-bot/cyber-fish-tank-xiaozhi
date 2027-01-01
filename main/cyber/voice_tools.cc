#include "cyber/voice_tools.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <strings.h>

#include "application.h"
#include "audio_codec.h"
#include "backlight.h"
#include "board.h"
#include "mcp_server.h"

#include "cyber/media_catalog.h"
#include "cyber/media_player.h"
#include "cyber/tank_controller.h"
#include "cyber/weather_service.h"

#define TAG "VoiceTools"

namespace cyber {

namespace {

const char* WeatherZh(int code) {
    if (code == 0) return "晴";
    if (code <= 2) return "多云";
    if (code == 3) return "阴";
    if (code == 45 || code == 48) return "雾";
    if (code >= 51 && code <= 57) return "毛毛雨";
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "雨";
    if ((code >= 71 && code <= 77) || (code >= 85 && code <= 86)) return "雪";
    if (code >= 95) return "雷雨";
    return "未知";
}

std::string BuildTimeWeatherText() {
    std::string out;
    const time_t now = time(nullptr);
    struct tm tmv = {};
    localtime_r(&now, &tmv);
    if (tmv.tm_year + 1900 < 2024) {
        out += "当前时间尚未同步；";
    } else {
        static const char* kWeek[] = {"日", "一", "二", "三", "四", "五", "六"};
        char buf[80];
        snprintf(buf, sizeof(buf), "现在是 %04d-%02d-%02d 星期%s %02d:%02d；",
                 tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, kWeek[tmv.tm_wday % 7],
                 tmv.tm_hour, tmv.tm_min);
        out += buf;
    }
    const WeatherSnapshot wx = WeatherService::GetInstance().Snapshot();
    if (!wx.location_valid) {
        out += "尚未定位到城市，可以说“设置城市为镇江”来指定地点。";
        return out;
    }
    char buf[160];
    snprintf(buf, sizeof(buf), "地点 %s；", wx.location_name);
    out += buf;
    if (!wx.weather_valid) {
        out += "天气数据正在获取中，请稍后再问。";
        return out;
    }
    snprintf(buf, sizeof(buf), "天气%s，气温 %.0f°C，湿度 %d%%，今日最高 %.0f°C、最低 %.0f°C。",
             WeatherZh(wx.code), wx.temp, wx.humidity, wx.tmax, wx.tmin);
    out += buf;
    return out;
}

std::string CatalogNamesText(const MediaCatalog& cat) {
    std::string out;
    for (int i = 0; i < cat.count; ++i) {
        if (i) out += "、";
        out += std::to_string(i + 1);
        out += ".";
        out += cat.items[i].name;
    }
    return out;
}

void RegisterOnce() {
    static bool done = false;
    if (done) return;
    done = true;

    auto& mcp = McpServer::GetInstance();

    // 1) 查时间天气
    mcp.AddTool("self.get_time_weather",
                "查询当前日期时间与所在城市的天气、温度、湿度、高低温。用户问现在几点、今天天气、气温多少时调用。",
                PropertyList(), [](const PropertyList&) -> ReturnValue {
                    return BuildTimeWeatherText();
                });

    // 2) 设置天气城市
    mcp.AddTool("self.set_weather_city",
                "把天气定位城市设置为指定城市（中文或拼音/英文，如 镇江、上海、Suzhou），并立即刷新该城市天气。",
                PropertyList({
                    Property("city", kPropertyTypeString).SetMaxLength(40),
                }),
                [](const PropertyList& properties) -> ReturnValue {
                    const std::string city = properties["city"].value<std::string>();
                    if (city.empty()) return std::string("请告诉我要设置的城市名称。");
                    const bool ok = WeatherService::GetInstance().SetCityAndWait(city.c_str(), 12000);
                    if (!ok) return std::string("没有找到城市“") + city + "”，或网络请求失败，请换一个名称试试。";
                    const WeatherSnapshot wx = WeatherService::GetInstance().Snapshot();
                    return std::string("已把天气城市设置为 ") + wx.location_name + "，正在更新天气。";
                });

    // 3) 切换显示界面
    mcp.AddTool("self.switch_view",
                "切换屏幕显示界面。view 可选：clock（首页时钟天气收音机）、fish（热带鱼缸）、media（音乐电台）。",
                PropertyList({
                    Property("view", kPropertyTypeString).SetMaxLength(16),
                }),
                [](const PropertyList& properties) -> ReturnValue {
                    const std::string v = properties["view"].value<std::string>();
                    TankMode mode = TankMode::kFish;
                    if (strcasecmp(v.c_str(), "clock") == 0 || strcmp(v.c_str(), "时间") == 0 ||
                        strcmp(v.c_str(), "时间天气") == 0 || strcmp(v.c_str(), "天气") == 0) {
                        mode = TankMode::kClock;
                    } else if (strcasecmp(v.c_str(), "media") == 0 || strcmp(v.c_str(), "媒体") == 0 ||
                               strcmp(v.c_str(), "音乐") == 0 || strcmp(v.c_str(), "电台") == 0) {
                        mode = TankMode::kMedia;
                    } else if (strcasecmp(v.c_str(), "fish") == 0 || strcmp(v.c_str(), "鱼缸") == 0 ||
                               strcmp(v.c_str(), "热带鱼缸") == 0) {
                        mode = TankMode::kFish;
                    } else {
                        return std::string("不支持的界面，可选 fish、clock、media。");
                    }
                    auto& tc = TankController::GetInstance();
                    tc.RequestMode(mode);
                    for (int i = 0; i < 30 && tc.Mode() != mode; ++i) vTaskDelay(pdMS_TO_TICKS(10));
                    return std::string("已切换到") + TankController::ModeNameOf(mode) + "界面。";
                });

    // 4) 投喂鱼食
    mcp.AddTool("self.feed_fish", "给鱼缸里的热带鱼投喂鱼食。",
                PropertyList(), [](const PropertyList&) -> ReturnValue {
                    auto& tc = TankController::GetInstance();
                    if (tc.Mode() != TankMode::kFish) {
                        tc.RequestMode(TankMode::kFish);
                        for (int i = 0; i < 30 && tc.Mode() != TankMode::kFish; ++i) {
                            vTaskDelay(pdMS_TO_TICKS(10));
                        }
                    }
                    const int n = tc.RequestFeedAndWait(600);
                    if (n <= 0) return std::string("水里鱼食太多了，等它们吃完再喂吧。");
                    char buf[64];
                    snprintf(buf, sizeof(buf), "已投喂 %d 颗鱼食。", n);
                    return std::string(buf);
                });

    // 5) 播放电台
    mcp.AddTool("self.play_radio",
                "播放网络电台。station 填电台名称或序号（如 中国之声、经济之声、音乐之声、北京交通广播、1）；留空则返回可播放的电台列表。",
                PropertyList({
                    Property("station", kPropertyTypeString, std::string("")).SetMaxLength(40),
                }),
                [](const PropertyList& properties) -> ReturnValue {
                    const std::string q = properties["station"].value<std::string>();
                    const MediaCatalog cat = RadioCatalog();
                    if (q.empty()) return std::string("可播放的电台有：") + CatalogNamesText(cat);
                    int index = -1;
                    const MediaEntry* e = FindMediaByName(cat, q.c_str(), &index);
                    if (!e || index < 0) {
                        return std::string("没有找到电台“") + q + "”。可播放的电台有：" + CatalogNamesText(cat);
                    }
                    if (!MediaPlayer::GetInstance().PlayRadio(index)) {
                        return std::string("电台启动失败，请检查网络。");
                    }
                    TankController::GetInstance().RequestMode(TankMode::kMedia);
                    return std::string("正在播放电台：") + e->name + "。";
                });

    // 6) 播放音乐
    mcp.AddTool("self.play_music",
                "播放音乐。name 填音乐台名称或序号（如 怀旧音乐、清晨音乐、1）；也可以用 url 参数播放自定义的 MP3/AAC/FLAC 直链或 m3u8 地址。",
                PropertyList({
                    Property("name", kPropertyTypeString, std::string("")).SetMaxLength(40),
                    Property("url", kPropertyTypeString, std::string("")).SetMaxLength(240),
                }),
                [](const PropertyList& properties) -> ReturnValue {
                    const std::string name = properties["name"].value<std::string>();
                    const std::string url = properties["url"].value<std::string>();
                    auto& player = MediaPlayer::GetInstance();
                    if (!url.empty()) {
                        if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
                            return std::string("音乐链接需要以 http:// 或 https:// 开头。");
                        }
                        if (!player.PlayUrl(MediaKind::kMusic, url.c_str(), name.empty() ? "MY MUSIC" : name.c_str())) {
                            return std::string("音乐链接启动失败。");
                        }
                        TankController::GetInstance().RequestMode(TankMode::kMedia);
                        return std::string("正在播放音乐链接。");
                    }
                    const MediaCatalog cat = MusicCatalog();
                    if (name.empty()) return std::string("可播放的音乐台有：") + CatalogNamesText(cat);
                    int index = -1;
                    const MediaEntry* e = FindMediaByName(cat, name.c_str(), &index);
                    if (!e || index < 0) {
                        return std::string("没有找到音乐“") + name + "”。可播放的音乐台有：" + CatalogNamesText(cat);
                    }
                    if (!player.PlayMusic(index)) return std::string("音乐启动失败，请检查网络。");
                    TankController::GetInstance().RequestMode(TankMode::kMedia);
                    return std::string("正在播放音乐：") + e->name + "。";
                });

    // 7) 停止媒体
    mcp.AddTool("self.stop_media", "停止正在播放的音乐或电台。",
                PropertyList(), [](const PropertyList&) -> ReturnValue {
                    MediaPlayer::GetInstance().Stop();
                    return std::string("已停止播放。");
                });

    // 8) 调节音量/亮度
    mcp.AddTool("self.set_device",
                "调节设备音量或屏幕亮度。volume 为 0-100 的音量；brightness 为 0-100 的屏幕亮度；只传需要调整的参数即可。",
                PropertyList({
                    Property("volume", kPropertyTypeInteger, -1, -1, 100),
                    Property("brightness", kPropertyTypeInteger, -1, -1, 100),
                }),
                [](const PropertyList& properties) -> ReturnValue {
                    const int volume = properties["volume"].value<int>();
                    const int brightness = properties["brightness"].value<int>();
                    std::string out;
                    if (volume >= 0) {
                        if (auto codec = Board::GetInstance().GetAudioCodec()) {
                            codec->SetOutputVolume(volume);
                            out += "音量已调到 " + std::to_string(volume) + "%；";
                        } else {
                            out += "音频设备不可用；";
                        }
                    }
                    if (brightness >= 0) {
                        if (auto bl = Board::GetInstance().GetBacklight()) {
                            bl->SetBrightness(static_cast<uint8_t>(brightness), true);
                            out += "屏幕亮度已调到 " + std::to_string(brightness) + "%；";
                        } else {
                            out += "背光不可用；";
                        }
                    }
                    if (out.empty()) out = "请提供 volume 或 brightness（0-100）。";
                    return out;
                });

    ESP_LOGI(TAG, "8 XiaoZhi MCP voice tools registered");
}

}  // namespace

void RegisterVoiceTools() { RegisterOnce(); }

}  // namespace cyber
