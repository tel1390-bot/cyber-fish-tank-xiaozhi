#include "clock_screen.h"
#include "font5x7.h"
#include "font_cn12.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <esp_random.h>

#include "cyber/media_player.h"  // 真实频谱 / 电平均取自播放器分析结果

namespace gfx {

namespace {

constexpr int kW = 240;
constexpr int kH = 240;

// LovyanGFX / Adafruit 常见 RGB565 颜色
constexpr uint16_t kBlack = 0x0000;
constexpr uint16_t kWhite = 0xFFFF;
constexpr uint16_t kCyan = 0x07FF;
constexpr uint16_t kYellow = 0xFFE0;
constexpr uint16_t kOrange = 0xFD20;
constexpr uint16_t kLightGrey = 0xC618;

inline void PutPixel(uint16_t* fb, int x, int y, uint16_t c) {
    if (static_cast<unsigned>(x) < kW && static_cast<unsigned>(y) < kH) {
        fb[y * kW + x] = c;
    }
}

// 地点标签用 scale=2 居中绘制：最多 18 字符（18*12-2=214px），过长截断避免超出屏幕
void DrawLocationLabel(uint16_t* fb, int y, const char* label) {
    char buf[19];
    snprintf(buf, sizeof(buf), "%.18s", (label && label[0]) ? label : "AUTO");
    ClockScreen::DrawTextCentered(fb, 120, y, buf, 2, kLightGrey);
}

const char* WeekdayName(int wd) {
    static const char* kNames[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    return (wd >= 0 && wd < 7) ? kNames[wd] : "---";
}

const char* WeatherLabel(int code) {
    if (code == 0) return "CLEAR";
    if (code <= 2) return "PARTLY CLOUDY";
    if (code == 3) return "CLOUDY";
    if (code == 45 || code == 48) return "FOG";
    if (code >= 51 && code <= 57) return "DRIZZLE";
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "RAIN";
    if ((code >= 71 && code <= 77) || (code >= 85 && code <= 86)) return "SNOW";
    if (code >= 95) return "THUNDERSTORM";
    return "WEATHER";
}

// 屏上天气状况用中文（"多云" 而不是 CLOUDY），尽量短，一行 12px 中文字放得下
const char* WeatherLabelCn(int code) {
    if (code == 0) return "晴";
    if (code == 1 || code == 2) return "多云";
    if (code == 3) return "阴";
    if (code == 45 || code == 48) return "雾";
    if (code >= 51 && code <= 57) return "小雨";
    if (code >= 61 && code <= 67) return "雨";
    if (code >= 80 && code <= 82) return "阵雨";
    if (code >= 71 && code <= 77) return "雪";
    if (code >= 85 && code <= 86) return "阵雪";
    if (code >= 95) return "雷雨";
    return "未知";
}

bool IsRainCode(int code) {
    return (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
}

bool IsSnowCode(int code) {
    return (code >= 71 && code <= 77) || (code >= 85 && code <= 86);
}

// 按 UTF-8 字符数截断，避免中文被从中间切断
void TruncateUtf8(char* dst, size_t cap, const char* src, int max_chars) {
    size_t i = 0, out = 0;
    int count = 0;
    if (!src) src = "";
    while (src[i] && count < max_chars) {
        unsigned char c = static_cast<unsigned char>(src[i]);
        size_t len = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0) ? 2 : ((c & 0xF0) == 0xE0) ? 3 : 1;
        if (out + len + 1 > cap) break;
        for (size_t k = 0; k < len && src[i]; ++k, ++i) dst[out++] = src[i];
        ++count;
    }
    dst[out] = 0;
}

void DrawSun(uint16_t* fb, int x, int y) {
    ClockScreen::FillCircle(fb, x, y, 12, kYellow);
    for (int i = 0; i < 8; ++i) {
        const float a = i * 0.785398f;
        const int x1 = x + static_cast<int>(cosf(a) * 17.0f);
        const int y1 = y + static_cast<int>(sinf(a) * 17.0f);
        const int x2 = x + static_cast<int>(cosf(a) * 22.0f);
        const int y2 = y + static_cast<int>(sinf(a) * 22.0f);
        ClockScreen::DrawLine(fb, x1, y1, x2, y2, kOrange);
    }
}

void DrawCloud(uint16_t* fb, int x, int y) {
    ClockScreen::FillCircle(fb, x - 14, y + 2, 10, kLightGrey);
    ClockScreen::FillCircle(fb, x + 14, y + 2, 11, kLightGrey);
    ClockScreen::FillCircle(fb, x, y - 7, 14, kLightGrey);
    ClockScreen::FillRect(fb, x - 24, y + 2, 48, 12, kLightGrey);
}

void DrawWeatherIcon(uint16_t* fb, int x, int y, int code) {
    if (code == 0) {
        DrawSun(fb, x, y);
        return;
    }
    if (code == 1 || code == 2) {
        DrawSun(fb, x + 10, y - 10);
        DrawCloud(fb, x, y + 4);
        return;
    }
    DrawCloud(fb, x, y);
    if (code == 45 || code == 48) {
        for (int i = -2; i <= 2; ++i) {
            ClockScreen::DrawLine(fb, x - 22, y + 22 + i * 5, x + 22, y + 22 + i * 5, kLightGrey);
        }
    } else if ((code >= 51 && code <= 57) || (code >= 61 && code <= 67) ||
               (code >= 80 && code <= 82)) {
        for (int i = -12; i <= 12; i += 12) {
            ClockScreen::DrawLine(fb, x + i, y + 20, x + i - 3, y + 30, kCyan);
        }
    } else if ((code >= 71 && code <= 77) || (code >= 85 && code <= 86)) {
        for (int i = -12; i <= 12; i += 12) {
            ClockScreen::FillCircle(fb, x + i, y + 22, 2, kWhite);
            ClockScreen::FillCircle(fb, x + i, y + 29, 2, kWhite);
        }
    } else if (code >= 95) {
        ClockScreen::FillTriangle(fb, x - 6, y + 18, x + 6, y + 18, x - 2, y + 28, kYellow);
        ClockScreen::FillTriangle(fb, x - 2, y + 28, x + 6, y + 28, x + 2, y + 39, kYellow);
    }
}

}  // namespace

void ClockScreen::Fill(uint16_t* fb, uint16_t color) {
    for (int i = 0; i < kW * kH; ++i) fb[i] = color;
}

void ClockScreen::FillRect(uint16_t* fb, int x, int y, int w, int h, uint16_t color) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > kW ? kW : x + w;
    int y1 = y + h > kH ? kH : y + h;
    for (int j = y0; j < y1; ++j) {
        uint16_t* row = fb + j * kW;
        for (int i = x0; i < x1; ++i) row[i] = color;
    }
}

void ClockScreen::DrawLine(uint16_t* fb, int x0, int y0, int x1, int y1, uint16_t color) {
    int dx = x1 - x0;
    int dy = y1 - y0;
    int sx = dx >= 0 ? 1 : -1;
    int sy = dy >= 0 ? 1 : -1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = dx - dy;
    int guard = 0;
    while (guard++ < 1024) {
        PutPixel(fb, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = err * 2;
        if (e2 > -dy) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void ClockScreen::FillCircle(uint16_t* fb, int cx, int cy, int r, uint16_t color) {
    if (r <= 0) return;
    for (int dy = -r; dy <= r; ++dy) {
        const int y = cy + dy;
        if (static_cast<unsigned>(y) >= kH) continue;
        const int span = static_cast<int>(sqrtf(static_cast<float>(r * r - dy * dy)));
        FillRect(fb, cx - span, y, span * 2 + 1, 1, color);
    }
}

void ClockScreen::FillTriangle(uint16_t* fb, int x0, int y0, int x1, int y1, int x2, int y2,
                               uint16_t color) {
    const int min_x = std::min({x0, x1, x2, 0});
    const int max_x = std::max({x0, x1, x2, kW - 1});
    const int min_y = std::min({y0, y1, y2, 0});
    const int max_y = std::max({y0, y1, y2, kH - 1});
    const int area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (area == 0) return;
    const int sign = area > 0 ? 1 : -1;
    for (int y = min_y; y <= max_y; ++y) {
        for (int x = min_x; x <= max_x; ++x) {
            const int w0 = (x1 - x0) * (y - y0) - (x - x0) * (y1 - y0);
            const int w1 = (x2 - x1) * (y - y1) - (x - x1) * (y2 - y1);
            const int w2 = (x0 - x2) * (y - y2) - (x - x2) * (y0 - y2);
            if (w0 * sign >= 0 && w1 * sign >= 0 && w2 * sign >= 0) {
                PutPixel(fb, x, y, color);
            }
        }
    }
}

int ClockScreen::TextWidth(const char* text, int scale) {
    const int n = text ? static_cast<int>(strlen(text)) : 0;
    if (n <= 0) return 0;
    return ((n * font5x7::kAdvance) - 1) * scale;
}

int ClockScreen::DrawText(uint16_t* fb, int x, int y, const char* text, int scale, uint16_t color) {
    if (!text || scale <= 0) return x;
    int pen = x;
    for (const char* p = text; *p; ++p) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        const int idx = static_cast<unsigned char>(c) - font5x7::kFirstChar;
        if (idx >= 0 && idx <= (font5x7::kLastChar - font5x7::kFirstChar)) {
            const uint8_t* glyph = font5x7::kGlyphs[idx];
            for (int col = 0; col < font5x7::kGlyphWidth; ++col) {
                const uint8_t bits = glyph[col];
                for (int row = 0; row < font5x7::kGlyphHeight; ++row) {
                    if (bits & (1u << row)) {
                        FillRect(fb, pen + col * scale, y + row * scale, scale, scale, color);
                    }
                }
            }
        }
        pen += font5x7::kAdvance * scale;
    }
    return pen;
}

int ClockScreen::DrawTextCentered(uint16_t* fb, int cx, int y, const char* text, int scale,
                                  uint16_t color) {
    const int w = TextWidth(text, scale);
    return DrawText(fb, cx - w / 2, y, text, scale, color);
}

int ClockScreen::ChineseTextWidth(const char* utf8, int scale) {
    int width = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); p && *p;) {
        if (*p < 0x80) {
            width += (p[0] >= ' ') ? font5x7::kAdvance * scale : 0;
            ++p;
        } else {
            uint32_t cp = 0;
            int len = 0;
            if ((*p & 0xE0) == 0xC0 && p[1]) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); len = 2; }
            else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
                cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); len = 3;
            } else { ++p; continue; }
            width += (font_cn12::Find(cp) ? font_cn12::kWidth : 6) * scale + scale;
            p += len;
        }
    }
    return width > 0 ? width - scale : 0;
}

int ClockScreen::DrawChinese(uint16_t* fb, int x, int y, const char* utf8, int scale,
                             uint16_t color) {
    if (!utf8 || scale <= 0) return x;
    int pen = x;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p;) {
        if (*p < 0x80) {
            char buf[2] = {static_cast<char>(*p), 0};
            if (*p >= ' ') DrawText(fb, pen, y + (font_cn12::kHeight - font5x7::kGlyphHeight) * scale / 2,
                                    buf, scale, color);
            pen += font5x7::kAdvance * scale;
            ++p;
            continue;
        }
        uint32_t cp = 0;
        int len = 0;
        if ((*p & 0xE0) == 0xC0 && p[1]) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); len = 2; }
        else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); len = 3;
        } else { ++p; continue; }
        const auto* g = font_cn12::Find(cp);
        if (g) {
            for (int row = 0; row < font_cn12::kHeight; ++row) {
                const uint16_t bits = g->rows[row];
                for (int col = 0; col < font_cn12::kWidth; ++col) {
                    if (bits & (1u << col)) {
                        FillRect(fb, pen + col * scale, y + row * scale, scale, scale, color);
                    }
                }
            }
            pen += (font_cn12::kWidth + 1) * scale;
        } else {
            pen += 6 * scale;
        }
        p += len;
    }
    return pen;
}

int ClockScreen::DrawChineseCentered(uint16_t* fb, int cx, int y, const char* utf8, int scale,
                                     uint16_t color) {
    return DrawChinese(fb, cx - ChineseTextWidth(utf8, scale) / 2, y, utf8, scale, color);
}

void ClockScreen::InitDrops() {
    for (int i = 0; i < kMaxDrops; ++i) {
        drops_[i].x = static_cast<int16_t>(esp_random() % kW);
        drops_[i].y = static_cast<int16_t>(static_cast<int>(esp_random() % 260) - 20);
        drops_[i].len = static_cast<int16_t>(6 + esp_random() % 9);
        drops_[i].speed = static_cast<int16_t>(4 + esp_random() % 6);
    }
    drops_ready_ = true;
}

void ClockScreen::DrawPrecipitation(uint16_t* fb, bool snow, bool heavy) {
    if (!drops_ready_) InitDrops();
    const int count = heavy ? 80 : (snow ? 55 : 38);
    const uint16_t rain_color = heavy ? kCyan : static_cast<uint16_t>(0x1B74);
    for (int i = 0; i < count; ++i) {
        RainDrop& d = drops_[i];
        if (snow) {
            d.y += 1;
            if (d.y > 242) {
                d.y = static_cast<int16_t>(-(esp_random() % 20));
                d.x = static_cast<int16_t>(esp_random() % kW);
            }
            FillCircle(fb, d.x, d.y, 1, kWhite);
        } else {
            d.y += d.speed;
            if (i % 3 == 0) d.x -= 1;
            if (d.x < -2) d.x = static_cast<int16_t>(d.x + 244);
            if (d.y > 245) {
                d.y = static_cast<int16_t>(-(esp_random() % 25));
                d.x = static_cast<int16_t>(esp_random() % kW);
            }
            DrawLine(fb, d.x, d.y, d.x - 2, d.y + d.len, rain_color);
        }
    }
}

bool ClockScreen::DrawHome(uint16_t* fb, const ClockWeather& weather, const struct tm& tm,
                           bool time_valid, const HomeRadio& radio, float phase) {
    constexpr uint16_t kNeonCyan = 0x07FF;
    constexpr uint16_t kNeonPink = 0xF81F;
    constexpr uint16_t kNeonGreen = 0x07E0;
    constexpr uint16_t kDim = 0x7BEF;
    Fill(fb, kBlack);
    FillRect(fb, 0, 0, kW, 2, kNeonCyan);
    FillRect(fb, 0, 2, kW, 1, kNeonPink);

    if (!time_valid) {
        DrawWaitingTime(fb);
        return false;
    }

    const bool snow = IsSnowCode(weather.code);
    const bool rain = IsRainCode(weather.code);
    const bool precip = weather.valid && weather.location_valid && (rain || snow);
    if (precip) DrawPrecipitation(fb, snow, weather.code >= 61);

    // --- 上半屏：日期 + 时钟 + 城市天气 ---
    char date_buf[40];
    snprintf(date_buf, sizeof(date_buf), "%04d-%02d-%02d %s", tm.tm_year + 1900, tm.tm_mon + 1,
             tm.tm_mday, WeekdayName(tm.tm_wday));
    DrawTextCentered(fb, 120, 9, date_buf, 2, kLightGrey);

    char time_buf[8];
    strftime(time_buf, sizeof(time_buf), "%H:%M", &tm);
    DrawTextCentered(fb, 120, 27, time_buf, 5, kNeonCyan);

    // 天气区（y 62..122）：左侧图标 + 右侧四行文字，逐行留足高度，避免字体重叠
    //   城市名 y64（12px 中文）、温度 y80（scale4 → 28px）、状况 y90、高低温湿度 y113（7px）
    if (weather.valid) {
        DrawWeatherIcon(fb, 34, 90, weather.code);
        char city[32];
        TruncateUtf8(city, sizeof(city), weather.location_name[0] ? weather.location_name
                                                                  : weather.location_label, 11);
        DrawChinese(fb, 68, 64, city, 1, kLightGrey);

        char temp_buf[16];
        snprintf(temp_buf, sizeof(temp_buf), "%.0f", weather.temp);
        const int temp_w = TextWidth(temp_buf, 4);
        DrawText(fb, 68, 78, temp_buf, 4, kWhite);
        // 单位用中文字模的 ℃（ASCII 字库没有这个符号，之前显示成 "-2C"）
        DrawChinese(fb, 68 + temp_w + 2, 82, "℃", 2, kWhite);
        const int unit_w = ChineseTextWidth("℃", 2) + 2;

        char cond[16];
        snprintf(cond, sizeof(cond), "%s", WeatherLabelCn(weather.code));
        const int cond_w = ChineseTextWidth(cond, 1);
        const int cond_x = 234 - cond_w;
        const int city_w = ChineseTextWidth(city, 1);
        if (cond_x > 68 + city_w + 6) {  // 与城市名同一行右对齐，不压温度
            DrawChinese(fb, cond_x, 66, cond, 1, kNeonCyan);
        } else if (68 + temp_w + unit_w + 6 + cond_w <= 234) {
            DrawChinese(fb, 68 + temp_w + unit_w + 6, 86, cond, 1, kNeonCyan);
        }

        // 高低温 + 湿度：先试完整中文，超宽则退成短写
        char hilo[48];
        snprintf(hilo, sizeof(hilo), "最高%.0f℃ 最低%.0f℃ 湿度%d%%", weather.tmax, weather.tmin,
                 weather.humidity);
        if (ChineseTextWidth(hilo, 1) > 166) {
            snprintf(hilo, sizeof(hilo), "高%.0f℃ 低%.0f℃ 湿%d%%", weather.tmax, weather.tmin,
                     weather.humidity);
        }
        DrawChinese(fb, 68, 108, hilo, 1, kLightGrey);
    } else {
        DrawTextCentered(fb, 120, 88, "WEATHER NOT READY", 2, kLightGrey);
    }

    // --- 分隔线 ---
    FillRect(fb, 8, 126, 224, 1, kDim);

    // --- 下半屏：网络收音机 ---
    DrawText(fb, 10, 131, "NET RADIO", 1, kNeonCyan);
    if (radio.total > 0) {
        char idx[24];
        snprintf(idx, sizeof(idx), "%02d/%02d", radio.index > 0 ? radio.index : 1, radio.total);
        DrawText(fb, 184, 131, idx, 1, kLightGrey);
    }

    // 中文电台名（scale=2：每字 24px，最多 8~9 字）
    char name[32];
    TruncateUtf8(name, sizeof(name), radio.name[0] ? radio.name : "中国之声", 8);
    DrawChineseCentered(fb, 120, 145, name, 2, kWhite);

    if (radio.subtitle[0]) {
        char sub[26];
        snprintf(sub, sizeof(sub), "%.22s", radio.subtitle);
        DrawTextCentered(fb, 120, 172, sub, 1, kDim);
    }

    // 播放状态 + 频谱
    const char* state_text = "STOPPED";
    uint16_t state_color = kDim;
    if (radio.error) { state_text = "PLAY ERR"; state_color = 0xF800; }
    else if (radio.buffering) { state_text = "LOADING"; state_color = kYellow; }
    else if (radio.playing) { state_text = "ON AIR"; state_color = kNeonGreen; }
    DrawText(fb, 182, 188, state_text, 1, state_color);

    // 播放/暂停图标
    if (radio.playing) {
        FillRect(fb, 14, 187, 4, 16, kNeonGreen);
        FillRect(fb, 22, 187, 4, 16, kNeonGreen);
    } else {
        FillTriangle(fb, 14, 187, 14, 203, 27, 195, radio.buffering ? kYellow : kNeonPink);
    }

    // 频谱条：真实音频分析（16 段映射到 11 根柱），基准线 204、最高 22px
    constexpr int kBars = 11;
    constexpr int kBarBaseY = 204;
    const cyber::MediaVisual vis = cyber::GetVisual();
    for (int i = 0; i < kBars; ++i) {
        int h = 3;
        if (radio.playing) {
            const float lv = static_cast<float>(cyber::VisualBar(vis, i, kBars)) / 255.0f;
            h = 3 + static_cast<int>(lv * 21.0f);
            if (h > 21) h = 21;
        } else if (radio.buffering) {
            h = 4 + static_cast<int>(fabsf(sinf(phase * 0.6f + i * 0.5f)) * 8.0f);
        }
        const int x = 38 + i * 12;
        // 越高的柱越亮（低段青 → 高段粉），像真频谱灯
        const uint16_t c = (i % 3 == 0) ? kNeonPink : ((i % 3 == 1) ? kNeonCyan : kNeonGreen);
        FillRect(fb, x, kBarBaseY - h, 8, h, c);
        if (h >= 16) {  // 顶端加一像素高光，动起来更明显
            FillRect(fb, x, kBarBaseY - h, 8, 2, 0xFFFF);
        }
    }

    // 按键手势提示
    DrawTextCentered(fb, 120, 222, "1:PLAY 2:NEXT 3:PREV HOLD:BAND", 1, kDim);
    return precip;
}

bool ClockScreen::DrawClock(uint16_t* fb, const ClockWeather& weather, const struct tm& tm,
                            bool time_valid, float dt_sec) {
    (void)dt_sec;
    Fill(fb, kBlack);
    if (!time_valid) {
        DrawWaitingTime(fb);
        return false;
    }

    const bool snow = IsSnowCode(weather.code);
    const bool rain = IsRainCode(weather.code);
    const bool precip = weather.valid && weather.location_valid && (rain || snow);
    if (precip) {
        DrawPrecipitation(fb, snow, weather.code >= 61);
    }

    char date_buf[40];
    snprintf(date_buf, sizeof(date_buf), "%04d-%02d-%02d %s", tm.tm_year + 1900, tm.tm_mon + 1,
             tm.tm_mday, WeekdayName(tm.tm_wday));
    DrawTextCentered(fb, 120, 10, date_buf, 2, kLightGrey);

    char time_buf[8];
    strftime(time_buf, sizeof(time_buf), "%H:%M", &tm);
    DrawTextCentered(fb, 120, 30, time_buf, 5, kCyan);

    if (!weather.valid) {
        DrawTextCentered(fb, 120, 150, "WEATHER NOT READY", 2, kLightGrey);
        DrawLocationLabel(fb, 206, weather.location_label);
        return precip;
    }

    DrawWeatherIcon(fb, 56, 130, weather.code);

    char temp_buf[16];
    snprintf(temp_buf, sizeof(temp_buf), "%.0f", weather.temp);
    const int temp_w = TextWidth(temp_buf, 4);
    const int unit_w = ChineseTextWidth("℃", 2) + 2;
    const int temp_x = 160 - (temp_w + unit_w) / 2;
    DrawText(fb, temp_x, 104, temp_buf, 4, kWhite);
    DrawChinese(fb, temp_x + temp_w + 2, 108, "℃", 2, kWhite);

    DrawChineseCentered(fb, 120, 158, WeatherLabelCn(weather.code), 2, kWhite);

    char hilo[40];
    snprintf(hilo, sizeof(hilo), "最高%.0f℃ 最低%.0f℃", weather.tmax, weather.tmin);
    DrawChineseCentered(fb, 120, 182, hilo, 1, kWhite);

    char hum[32];
    snprintf(hum, sizeof(hum), "湿度 %d%%", weather.humidity);
    DrawChineseCentered(fb, 120, 198, hum, 1, kLightGrey);

    DrawLocationLabel(fb, 222, weather.location_label);
    return precip;
}

void ClockScreen::DrawMedia(uint16_t* fb, const char* title, const char* subtitle,
                            const char* state, bool active, float phase) {
    Fill(fb, kBlack);
    constexpr uint16_t kNeonPink = 0xF81F;
    constexpr uint16_t kNeonCyan = 0x07FF;
    constexpr uint16_t kDim = 0x7BEF;

    // 顶部霓虹条 + 标识
    FillRect(fb, 0, 0, kW, 3, kNeonPink);
    FillRect(fb, 0, 3, kW, 2, kNeonCyan);
    DrawText(fb, 10, 12, "CYBER TANK // MEDIA", 1, kNeonCyan);
    if (active) {
        DrawText(fb, 184, 12, "ON AIR", 1, kNeonPink);
    }

    // 中央标题：按长度自动选字号，保证 240px 内居中可读
    char tbuf[24];
    snprintf(tbuf, sizeof(tbuf), "%.18s", (title && title[0]) ? title : "ONLINE AUDIO");
    const int n = static_cast<int>(strlen(tbuf));
    int tscale = 4;
    if (n > 10) tscale = 3;
    if (n > 13) tscale = 2;
    DrawTextCentered(fb, 120, 54, tbuf, tscale, kWhite);

    if (subtitle && subtitle[0]) {
        DrawTextCentered(fb, 120, 104, subtitle, 1, kDim);
    }

    // 状态胶囊
    const bool playing = active && state && strcmp(state, "playing") == 0;
    const bool error = state && strcmp(state, "error") == 0;
    const bool busy = state && (strcmp(state, "connecting") == 0 || strcmp(state, "buffering") == 0);
    const char* line = "STOPPED";
    uint16_t state_color = kDim;
    if (playing) {
        line = "PLAYING";
        state_color = 0x07E0;  // neon green
    } else if (busy) {
        line = "BUFFERING...";
        state_color = kYellow;
    } else if (error) {
        line = "PLAY ERROR";
        state_color = 0xF800;
    }
    DrawTextCentered(fb, 120, 126, line, 2, state_color);

    // 霓虹频谱条（真实音频分析，播放时随声音跳动，停止时低平）
    constexpr int kBars = 14;
    const int total_w = 200;
    const int bar_w = 8;
    const int gap = (total_w - kBars * bar_w) / (kBars - 1);
    const int base_y = 190;
    const cyber::MediaVisual vis = cyber::GetVisual();
    for (int i = 0; i < kBars; ++i) {
        int h = 4;
        if (playing) {
            const float lv = static_cast<float>(cyber::VisualBar(vis, i, kBars)) / 255.0f;
            h = 4 + static_cast<int>(lv * 54.0f);
            if (h > 56) h = 56;
        } else if (busy) {
            h = 6 + static_cast<int>(fabsf(sinf(phase * 0.6f + i * 0.5f)) * 10.0f);
        }
        const int x = 20 + i * (bar_w + gap);
        const uint16_t c = (i % 3 == 0) ? kNeonPink : ((i % 3 == 1) ? kNeonCyan : 0x07E0);
        FillRect(fb, x, base_y - h, bar_w, h, c);
        if (h >= 40) FillRect(fb, x, base_y - h, bar_w, 2, 0xFFFF);
    }

    DrawTextCentered(fb, 120, 218, "WEB: CYBERTANK.LOCAL", 1, kDim);
    return;
}

void ClockScreen::DrawMessage(uint16_t* fb, const char* line1, const char* line2) {
    Fill(fb, kBlack);
    DrawTextCentered(fb, 120, 98, line1, 2, kCyan);
    DrawTextCentered(fb, 120, 124, line2, 2, kLightGrey);
}

void ClockScreen::DrawWaitingTime(uint16_t* fb) {
    Fill(fb, kBlack);
    DrawTextCentered(fb, 120, 56, "CYBER TANK", 3, kCyan);
    DrawTextCentered(fb, 120, 104, "WAITING FOR", 2, kLightGrey);
    DrawTextCentered(fb, 120, 126, "TIME SYNC", 2, kLightGrey);
    DrawTextCentered(fb, 120, 164, "CHECK WIFI / HOTSPOT", 2, kLightGrey);
}

void ClockScreen::DrawSetupInfo(uint16_t* fb, const char* ap_ssid) {
    Fill(fb, kBlack);
    DrawTextCentered(fb, 120, 34, "WIFI SETUP", 3, kCyan);
    char ap_line[48];
    snprintf(ap_line, sizeof(ap_line), "AP: %s", ap_ssid ? ap_ssid : "CYBERTANK-SETUP");
    DrawTextCentered(fb, 120, 82, ap_line, 2, kWhite);
    DrawTextCentered(fb, 120, 114, "HTTP://192.168.4.1", 2, 0xAFE5 /* green-yellow */);
    DrawTextCentered(fb, 120, 152, "2.4GHZ WIFI ONLY", 2, kLightGrey);
    DrawTextCentered(fb, 120, 186, "OPEN IN PHONE", 2, kLightGrey);
    DrawTextCentered(fb, 120, 210, "BROWSER", 2, kLightGrey);
}

void ClockScreen::DrawConnecting(uint16_t* fb, const char* ssid) {
    Fill(fb, kBlack);
    DrawTextCentered(fb, 120, 56, "CYBER TANK", 3, kCyan);
    DrawTextCentered(fb, 120, 104, "CONNECTING WIFI", 2, kWhite);
    if (ssid && ssid[0]) {
        // 屏幕上每行最多 18 个字符（scale=2 时 18*12-2=214px）
        char shown[24];
        snprintf(shown, sizeof(shown), "%s", ssid);
        if (strlen(shown) > 18) {
            shown[16] = '.';
            shown[17] = '.';
            shown[18] = 0;
        }
        DrawTextCentered(fb, 120, 132, shown, 2, kLightGrey);
    }
    DrawTextCentered(fb, 120, 180, "PLEASE WAIT...", 2, kLightGrey);
}

void ClockScreen::DrawNetworkInfo(uint16_t* fb, bool ok, const char* ip, const char* host) {
    Fill(fb, kBlack);
    DrawTextCentered(fb, 120, 40, "CYBER TANK", 3, kCyan);
    if (ok) {
        DrawTextCentered(fb, 120, 84, "WIFI OK", 3, kWhite);
        DrawTextCentered(fb, 120, 124, ip ? ip : "0.0.0.0", 2, 0xAFE5);
        DrawTextCentered(fb, 120, 152, host ? host : "CYBERTANK.LOCAL", 2, kLightGrey);
        DrawTextCentered(fb, 120, 184, "OPEN IN PHONE", 2, kLightGrey);
        DrawTextCentered(fb, 120, 206, "BROWSER", 2, kLightGrey);
    } else {
        DrawTextCentered(fb, 120, 92, "WIFI FAILED", 3, kOrange);
        DrawTextCentered(fb, 120, 134, "OFFLINE FISH MODE", 2, kLightGrey);
    }
}

}  // namespace gfx
