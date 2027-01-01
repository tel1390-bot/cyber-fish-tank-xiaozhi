#include "cyber/web_server.h"
#include "cyber/tank_controller.h"
#include "cyber/tank_display.h"
#include "cyber/web_pages.h"
#include "cyber/weather_service.h"
#include "cyber/media_catalog.h"
#include "cyber/media_player.h"

#include "application.h"
#include "audio/audio_codec.h"
#include "backlight.h"
#include "board.h"
#include "device_state.h"
#include "settings.h"

#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <wifi_manager.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace cyber {

namespace {

constexpr const char* kTag = "CyberWeb";
constexpr int kPreviewW = 120;
constexpr int kPreviewH = 120;
constexpr size_t kPreviewBytes = static_cast<size_t>(kPreviewW) * kPreviewH * sizeof(uint16_t);

struct JsonBuf {
    char* data;
    size_t cap;
    size_t len = 0;

    void appendf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (!data || len + 1 >= cap) return;
        va_list ap;
        va_start(ap, fmt);
        const int n = vsnprintf(data + len, cap - len, fmt, ap);
        va_end(ap);
        if (n < 0) return;
        len += static_cast<size_t>(n);
        if (len >= cap) len = cap - 1;
    }

    void appendEscaped(const char* s) {
        if (!s) s = "";
        for (; *s && len + 8 < cap; ++s) {
            const unsigned char c = static_cast<unsigned char>(*s);
            if (c == '"' || c == '\\') {
                data[len++] = '\\';
                data[len++] = static_cast<char>(c);
            } else if (c == '\n') {
                data[len++] = '\\';
                data[len++] = 'n';
            } else if (c == '\r') {
                data[len++] = '\\';
                data[len++] = 'r';
            } else if (c < 0x20) {
                len += static_cast<size_t>(snprintf(data + len, cap - len, "\\u%04x", c));
            } else {
                data[len++] = static_cast<char>(c);
            }
        }
        if (len < cap) data[len] = 0;
    }
};

esp_err_t SendJson(httpd_req_t* req, const char* status, const char* json) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool FormGet(const char* body, const char* key, char* out, size_t cap) {
    if (cap) out[0] = 0;
    if (!body || !key) return false;
    const size_t klen = strlen(key);
    const char* p = body;
    while (p && *p) {
        const char* amp = strchr(p, '&');
        const size_t seg = amp ? static_cast<size_t>(amp - p) : strlen(p);
        if (seg > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char* v = p + klen + 1;
            const size_t vlen = seg - klen - 1;
            size_t o = 0;
            for (size_t i = 0; i < vlen && o + 1 < cap; ++i) {
                char c = v[i];
                if (c == '+') {
                    c = ' ';
                } else if (c == '%' && i + 2 < vlen) {
                    const int hi = HexVal(v[i + 1]);
                    const int lo = HexVal(v[i + 2]);
                    if (hi >= 0 && lo >= 0) {
                        c = static_cast<char>((hi << 4) | lo);
                        i += 2;
                    }
                }
                out[o++] = c;
            }
            out[o] = 0;
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

int ReadBody(httpd_req_t* req, char* buf, size_t cap) {
    if (req->content_len <= 0 || static_cast<size_t>(req->content_len) >= cap) return -1;
    size_t total = 0;
    while (total < static_cast<size_t>(req->content_len)) {
        const int r = httpd_req_recv(req, buf + total, req->content_len - total);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) return -1;
        total += static_cast<size_t>(r);
    }
    buf[total] = 0;
    return static_cast<int>(total);
}

bool GetQueryParam(httpd_req_t* req, const char* key, char* out, size_t cap) {
    char query[1024] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) return false;
    return httpd_query_key_value(query, key, out, cap) == ESP_OK;
}

const char* StateName(DeviceState s) {
    switch (s) {
        case kDeviceStateStarting: return "启动中";
        case kDeviceStateWifiConfiguring: return "配网中";
        case kDeviceStateIdle: return "待机";
        case kDeviceStateConnecting: return "连接中";
        case kDeviceStateListening: return "聆听中";
        case kDeviceStateSpeaking: return "说话中";
        case kDeviceStateNotifying: return "通知中";
        case kDeviceStateUpgrading: return "升级中";
        case kDeviceStateActivating: return "激活中";
        case kDeviceStateAudioTesting: return "音频测试";
        case kDeviceStateFatalError: return "故障";
        default: return "未知";
    }
}

}  // namespace

WebServer& WebServer::GetInstance() {
    static WebServer instance;
    return instance;
}

bool WebServer::Start() {
    if (running_) return true;
    if (!mux_) mux_ = xSemaphoreCreateMutex();
    if (!preview_) {
        preview_ = static_cast<uint16_t*>(
            heap_caps_malloc(kPreviewBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (!preview_tx_) {
        preview_tx_ = static_cast<uint16_t*>(
            heap_caps_malloc(kPreviewBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (preview_) memset(preview_, 0, kPreviewBytes);
    if (preview_tx_) memset(preview_tx_, 0, kPreviewBytes);
    if (!status_buf_) {
        status_buf_ = static_cast<char*>(
            heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!status_buf_) status_buf_ = static_cast<char*>(malloc(4096));
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 24;
    cfg.max_open_sockets = 6;
    cfg.lru_purge_enable = true;
    cfg.core_id = 1;
    cfg.task_priority = 2;
    cfg.recv_wait_timeout = 6;
    cfg.send_wait_timeout = 6;

    httpd_handle_t server = nullptr;
    const esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "httpd_start failed: %s (will retry)", esp_err_to_name(err));
        return false;
    }
    server_ = server;
    running_ = true;

    httpd_uri_t uri = {};
    uri.method = HTTP_GET;
    uri.uri = "/";
    uri.handler = RootHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_GET;
    uri.uri = "/api/status";
    uri.handler = StatusHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_POST;
    uri.uri = "/api/feed";
    uri.handler = FeedHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_GET;
    uri.uri = "/api/mode";
    uri.handler = ModeHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_GET;
    uri.uri = "/api/location";
    uri.handler = LocationHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_GET;
    uri.uri = "/api/frame";
    uri.handler = FrameHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_GET;
    uri.uri = "/api/media";
    uri.handler = MediaHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_POST;
    uri.uri = "/api/xiaozhi/toggle";
    uri.handler = XiaozhiToggleHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_POST;
    uri.uri = "/api/xiaozhi/volume";
    uri.handler = XiaozhiVolumeHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_POST;
    uri.uri = "/api/xiaozhi/brightness";
    uri.handler = XiaozhiBrightnessHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_POST;
    uri.uri = "/api/xiaozhi/ota_url";
    uri.handler = XiaozhiOtaUrlHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_POST;
    uri.uri = "/api/xiaozhi/reboot";
    uri.handler = XiaozhiRebootHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_POST;
    uri.uri = "/api/wifi/reset";
    uri.handler = WifiResetHandler;
    httpd_register_uri_handler(server, &uri);

    uri.method = HTTP_GET;
    uri.uri = "/favicon.ico";
    uri.handler = FaviconHandler;
    httpd_register_uri_handler(server, &uri);

    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, NotFoundHandler);
    ESP_LOGI(kTag, "HTTP server started on :80 | internal_free=%u B",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
    return true;
}

void WebServer::Stop() {
    if (!running_ || !server_) return;
    ESP_LOGI(kTag, "Stopping HTTP server");
    httpd_stop(server_);
    server_ = nullptr;
    running_ = false;
}

void WebServer::PublishPreview(const uint16_t* frame_240x240) {
    if (!frame_240x240 || !preview_ || !mux_) return;
    xSemaphoreTake(mux_, portMAX_DELAY);
    for (int y = 0; y < kPreviewH; ++y) {
        const uint16_t* src = frame_240x240 + (y * 2) * 240;
        uint16_t* dst = preview_ + y * kPreviewW;
        for (int x = 0; x < kPreviewW; ++x) dst[x] = src[x * 2];
    }
    xSemaphoreGive(mux_);
}

esp_err_t WebServer::RootHandler(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    return httpd_resp_send(req, pages::kIndexHtml, HTTPD_RESP_USE_STRLEN);
}

esp_err_t WebServer::StatusHandler(httpd_req_t* req) {
    TankController& tc = TankController::GetInstance();
    const WeatherSnapshot wx = WeatherService::GetInstance().Snapshot();
    WifiManager& wm = WifiManager::GetInstance();
    Application& app = Application::GetInstance();
    const DeviceState state = app.GetDeviceState();
    const uint32_t uptime_s = static_cast<uint32_t>(esp_timer_get_time() / 1000000);

    int weather_age = -1;
    if (wx.last_ok_ms != 0) {
        const uint32_t now = WeatherService::UptimeMs();
        weather_age = now >= wx.last_ok_ms ? static_cast<int>((now - wx.last_ok_ms) / 1000) : 0;
    }
    int volume = 0;
    if (auto codec = Board::GetInstance().GetAudioCodec()) volume = codec->output_volume();
    int brightness = 0;
    if (auto bl = Board::GetInstance().GetBacklight()) brightness = bl->brightness();

    Settings wifi_settings("wifi", false);
    std::string ota_url = wifi_settings.GetString("ota_url");
    if (ota_url.empty()) {
        ota_url = CONFIG_OTA_URL;
    }
    std::string status, emotion, user_text, assistant_text, system_text, notice;
    if (auto* disp = static_cast<TankDisplay*>(Board::GetInstance().GetDisplay())) {
        disp->GetChatTexts(status, emotion, user_text, assistant_text, system_text);
        notice = disp->GetLastNotice();
    }

    WebServer& self = WebServer::GetInstance();
    char* buf = self.status_buf_;
    if (!buf) return SendJson(req, "500 Internal Server Error", "{\"error\":\"no buffer\"}");
    JsonBuf jb{buf, 4096};
    jb.appendf("{\"tank\":{\"mode\":%d,\"modeName\":\"%s\",\"shown\":%s},",
               static_cast<int>(tc.Mode()), TankController::ModeNameOf(tc.Mode()),
               tc.IsTankShown() ? "true" : "false");
    jb.appendf("\"xiaozhi\":{\"state\":%d,\"stateName\":\"%s\",\"status\":\"", static_cast<int>(state),
               StateName(state));
    jb.appendEscaped(status.c_str());
    jb.appendf("\",\"emotion\":\"");
    jb.appendEscaped(emotion.c_str());
    jb.appendf("\",\"userText\":\"");
    jb.appendEscaped(user_text.c_str());
    jb.appendf("\",\"assistantText\":\"");
    jb.appendEscaped(assistant_text.c_str());
    jb.appendf("\",\"systemText\":\"");
    jb.appendEscaped(system_text.c_str());
    jb.appendf("\",\"notice\":\"");
    jb.appendEscaped(notice.c_str());
    jb.appendf("\",\"volume\":%d,\"brightness\":%d,\"version\":\"%s\",\"otaUrl\":\"", volume,
               brightness, esp_app_get_description()->version);
    jb.appendEscaped(ota_url.c_str());
    jb.appendf("\"},");

    const bool connected = wm.IsConnected() && !wm.IsConfigMode();
    jb.appendf("\"wifi\":{\"connected\":%s,\"ssid\":\"", connected ? "true" : "false");
    jb.appendEscaped(wm.GetSsid().c_str());
    jb.appendf("\",\"rssi\":%d,\"ip\":\"", wm.GetRssi());
    jb.appendEscaped(wm.GetIpAddress().c_str());
    jb.appendf("\"},");

    jb.appendf("\"weather\":{\"locName\":\"");
    jb.appendEscaped(wx.location_name);
    jb.appendf("\",\"locLabel\":\"");
    jb.appendEscaped(wx.location_label);
    jb.appendf("\",\"source\":\"");
    jb.appendEscaped(wx.source);
    jb.appendf("\",\"lat\":%.4f,\"lon\":%.4f,\"locValid\":%s,\"locating\":%s,"
               "\"weatherValid\":%s,\"temp\":%.1f,\"hum\":%d,"
               "\"tmax\":%.1f,\"tmin\":%.1f,\"code\":%d,\"weather\":\"%s\",\"weatherAge\":%d},",
               wx.lat, wx.lon,
               wx.location_valid ? "true" : "false", wx.locating ? "true" : "false",
               wx.weather_valid ? "true" : "false", wx.temp, wx.humidity, wx.tmax, wx.tmin, wx.code,
               WeatherService::WeatherLabel(wx.code), weather_age);

    const MediaStatus md = MediaPlayer::GetInstance().Status();
    jb.appendf("\"media\":{\"kind\":%d,\"kindName\":\"%s\",\"state\":%d,\"stateName\":\"%s\","
               "\"active\":%s,\"index\":%d,\"title\":\"",
               static_cast<int>(md.kind), MediaPlayer::KindName(md.kind), static_cast<int>(md.state),
               MediaPlayer::StateName(md.state), MediaPlayer::GetInstance().IsActive() ? "true" : "false",
               md.index);
    jb.appendEscaped(md.title);
    jb.appendf("\",\"subtitle\":\"");
    jb.appendEscaped(md.subtitle);
    jb.appendf("\"},\"heap\":%u,\"psram\":%u,\"uptime\":%u}",
               static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
               static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
               static_cast<unsigned>(uptime_s));
    return SendJson(req, "200 OK", buf);
}

esp_err_t WebServer::FeedHandler(httpd_req_t* req) {
    const int n = TankController::GetInstance().RequestFeedAndWait(300);
    char buf[48];
    snprintf(buf, sizeof(buf), "{\"fed\":%d}", n);
    return SendJson(req, "200 OK", buf);
}

esp_err_t WebServer::ModeHandler(httpd_req_t* req) {
    char val[8] = {0};
    if (!GetQueryParam(req, "m", val, sizeof(val))) {
        return SendJson(req, "400 Bad Request", "{\"error\":\"missing m\"}");
    }
    const int m = atoi(val);
    if (m < 0 || m > 2) {
        return SendJson(req, "400 Bad Request", "{\"error\":\"bad mode\"}");
    }
    const auto mode = static_cast<TankMode>(m);
    TankController& tc = TankController::GetInstance();
    tc.RequestMode(mode);
    for (int i = 0; i < 20 && tc.Mode() != mode; ++i) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    char buf[96];
    snprintf(buf, sizeof(buf), "{\"mode\":\"%s\",\"modeId\":%d}", TankController::ModeNameOf(mode), m);
    return SendJson(req, "200 OK", buf);
}

namespace {
bool DecodeUrlParam(const char* in, char* out, size_t cap) {
    if (!in || cap == 0) return false;
    size_t o = 0;
    for (size_t i = 0; in[i]; ++i) {
        char c = in[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%' && in[i + 1] && in[i + 2]) {
            const int hi = HexVal(in[i + 1]);
            const int lo = HexVal(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                c = static_cast<char>((hi << 4) | lo);
                i += 2;
            }
        }
        if (o + 1 >= cap) return false;
        out[o++] = c;
    }
    out[o] = 0;
    return true;
}

void AppendCatalogJson(std::string& out, const MediaCatalog& cat) {
    for (int i = 0; i < cat.count; ++i) {
        if (i) out += ",";
        out += "{\"name\":\"";
        out += cat.items[i].name;
        out += "\",\"ascii\":\"";
        out += cat.items[i].ascii;
        out += "\",\"desc\":\"";
        out += cat.items[i].desc;
        out += "\"}";
    }
}
}  // namespace

esp_err_t WebServer::MediaHandler(httpd_req_t* req) {
    char action[16] = {0};
    if (!GetQueryParam(req, "action", action, sizeof(action))) {
        return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing action\"}");
    }
    auto& player = MediaPlayer::GetInstance();
    auto& tc = TankController::GetInstance();

    if (strcmp(action, "list") == 0) {
        std::string out = "{\"ok\":true,\"radio\":[";
        AppendCatalogJson(out, RadioCatalog());
        out += "],\"music\":[";
        AppendCatalogJson(out, MusicCatalog());
        out += "]}";
        return SendJson(req, "200 OK", out.c_str());
    }
    if (strcmp(action, "stop") == 0) {
        player.Stop();
        return SendJson(req, "200 OK", "{\"ok\":true,\"stopped\":true}");
    }
    if (strcmp(action, "play") == 0) {
        char kind[16] = {0};
        char idx_s[12] = {0};
        GetQueryParam(req, "kind", kind, sizeof(kind));
        if (!GetQueryParam(req, "index", idx_s, sizeof(idx_s))) {
            return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing index\"}");
        }
        const int idx = atoi(idx_s);
        bool ok = false;
        if (strcmp(kind, "radio") == 0) {
            ok = player.PlayRadio(idx);
        } else if (strcmp(kind, "music") == 0) {
            ok = player.PlayMusic(idx);
        } else {
            return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"bad kind\"}");
        }
        if (!ok) {
            return SendJson(req, "500 Internal Server Error",
                            "{\"ok\":false,\"error\":\"failed to start playback\"}");
        }
        tc.RequestMode(TankMode::kMedia);
        return SendJson(req, "200 OK", "{\"ok\":true}");
    }
    if (strcmp(action, "play_url") == 0) {
        char raw_url[700] = {0};
        char raw_title[200] = {0};
        char kind[16] = {0};
        if (!GetQueryParam(req, "url", raw_url, sizeof(raw_url))) {
            return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing url\"}");
        }
        char url[300] = {0};
        if (!DecodeUrlParam(raw_url, url, sizeof(url))) {
            return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"url too long\"}");
        }
        char title[64] = {0};
        if (GetQueryParam(req, "title", raw_title, sizeof(raw_title))) {
            DecodeUrlParam(raw_title, title, sizeof(title));
        }
        GetQueryParam(req, "kind", kind, sizeof(kind));
        const MediaKind k = (strcmp(kind, "radio") == 0) ? MediaKind::kRadio : MediaKind::kMusic;
        if (!player.PlayUrl(k, url, title[0] ? title : nullptr)) {
            return SendJson(req, "400 Bad Request",
                            "{\"ok\":false,\"error\":\"invalid url (need http/https)\"}");
        }
        tc.RequestMode(TankMode::kMedia);
        return SendJson(req, "200 OK", "{\"ok\":true}");
    }
    if (strcmp(action, "next") == 0 || strcmp(action, "prev") == 0) {
        const MediaStatus cur = player.Status();
        MediaKind kind = cur.kind;
        if (kind == MediaKind::kNone) kind = MediaKind::kRadio;
        const int count = (kind == MediaKind::kRadio) ? MediaPlayer::RadioCount()
                                                     : MediaPlayer::MusicCount();
        if (count <= 0) {
            return SendJson(req, "404 Not Found", "{\"ok\":false,\"error\":\"empty catalog\"}");
        }
        int idx = cur.index < 0 ? 0 : cur.index + (strcmp(action, "next") == 0 ? 1 : -1);
        if (idx >= count) idx = 0;
        if (idx < 0) idx = count - 1;
        const bool ok = (kind == MediaKind::kRadio) ? player.PlayRadio(idx) : player.PlayMusic(idx);
        if (!ok) {
            return SendJson(req, "500 Internal Server Error",
                            "{\"ok\":false,\"error\":\"failed to start playback\"}");
        }
        tc.RequestMode(TankMode::kMedia);
        char buf[48];
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"index\":%d}", idx);
        return SendJson(req, "200 OK", buf);
    }
    if (strcmp(action, "toggle") == 0) {
        if (player.IsActive()) {
            player.Stop();
            return SendJson(req, "200 OK", "{\"ok\":true,\"playing\":false}");
        }
        const MediaStatus cur = player.Status();
        const MediaKind kind = (cur.kind == MediaKind::kNone) ? MediaKind::kRadio : cur.kind;
        const int count = (kind == MediaKind::kRadio) ? MediaPlayer::RadioCount()
                                                     : MediaPlayer::MusicCount();
        if (count <= 0) {
            return SendJson(req, "404 Not Found", "{\"ok\":false,\"error\":\"empty catalog\"}");
        }
        int idx = cur.index;
        if (idx < 0 || idx >= count) idx = 0;
        const bool ok = (kind == MediaKind::kRadio) ? player.PlayRadio(idx) : player.PlayMusic(idx);
        if (!ok) {
            return SendJson(req, "500 Internal Server Error",
                            "{\"ok\":false,\"error\":\"failed to start playback\"}");
        }
        tc.RequestMode(TankMode::kMedia);
        char buf[48];
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"playing\":true,\"index\":%d}", idx);
        return SendJson(req, "200 OK", buf);
    }
    return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"unknown action\"}");
}

esp_err_t WebServer::LocationHandler(httpd_req_t* req) {
    char val[16] = {0};
    if (!GetQueryParam(req, "mode", val, sizeof(val))) {
        return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing mode\"}");
    }
    if (strcmp(val, "auto") == 0) {
        const bool ok = WeatherService::GetInstance().RequestRelocateAndWait(24000);
        if (!ok) {
            return SendJson(req, "500 Internal Server Error",
                            "{\"ok\":false,\"error\":\"IP location failed\"}");
        }
    } else if (strcmp(val, "manual") == 0) {
        char raw[160] = {0};
        if (!GetQueryParam(req, "city", raw, sizeof(raw))) {
            return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing city\"}");
        }
        // URL 百分号解码（网页用 encodeURIComponent 传入中文/空格）
        char city[80];
        size_t o = 0;
        for (size_t i = 0; raw[i] && o + 1 < sizeof(city); ++i) {
            char c = raw[i];
            if (c == '+') {
                c = ' ';
            } else if (c == '%' && raw[i + 1] && raw[i + 2]) {
                const int hi = HexVal(raw[i + 1]);
                const int lo = HexVal(raw[i + 2]);
                if (hi >= 0 && lo >= 0) {
                    c = static_cast<char>((hi << 4) | lo);
                    i += 2;
                }
            }
            city[o++] = c;
        }
        city[o] = 0;
        char* start = city;
        while (*start == ' ') ++start;
        size_t len = strlen(start);
        while (len > 0 && start[len - 1] == ' ') start[--len] = 0;
        if (start[0] == 0) {
            return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"empty city\"}");
        }
        if (!WeatherService::GetInstance().SetCityAndWait(start, 18000)) {
            return SendJson(req, "404 Not Found",
                            "{\"ok\":false,\"error\":\"city not found or network error\"}");
        }
    } else if (strcmp(val, "coords") == 0) {
        char lat_s[24] = {0};
        char lon_s[24] = {0};
        char raw_name[160] = {0};
        if (!GetQueryParam(req, "lat", lat_s, sizeof(lat_s)) ||
            !GetQueryParam(req, "lon", lon_s, sizeof(lon_s))) {
            return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing lat/lon\"}");
        }
        const float lat = static_cast<float>(atof(lat_s));
        const float lon = static_cast<float>(atof(lon_s));
        char name[48] = {0};
        if (GetQueryParam(req, "name", raw_name, sizeof(raw_name))) {
            DecodeUrlParam(raw_name, name, sizeof(name));
        }
        if (!WeatherService::GetInstance().SetCoordsAndWait(lat, lon, name[0] ? name : nullptr,
                                                            20000)) {
            return SendJson(req, "400 Bad Request",
                            "{\"ok\":false,\"error\":\"set coords failed (check value or wifi)\"}");
        }
    } else {
        return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"bad mode\"}");
    }
    const WeatherSnapshot wx = WeatherService::GetInstance().Snapshot();
    char buf[384];
    JsonBuf jb{buf, sizeof(buf)};
    jb.appendf("{\"ok\":true,\"name\":\"");
    jb.appendEscaped(wx.location_name);
    jb.appendf("\",\"label\":\"");
    jb.appendEscaped(wx.location_label);
    jb.appendf("\"}");
    return SendJson(req, "200 OK", buf);
}

esp_err_t WebServer::FrameHandler(httpd_req_t* req) {
    WebServer& self = WebServer::GetInstance();
    if (!self.preview_ || !self.preview_tx_ || !self.mux_) {
        return SendJson(req, "503 Service Unavailable", "{\"error\":\"preview unavailable\"}");
    }
    xSemaphoreTake(self.mux_, portMAX_DELAY);
    memcpy(self.preview_tx_, self.preview_, kPreviewBytes);
    xSemaphoreGive(self.mux_);

    char size_str[8];
    snprintf(size_str, sizeof(size_str), "%d", kPreviewW);
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "X-Preview-Size", size_str);
    return httpd_resp_send(req, reinterpret_cast<const char*>(self.preview_tx_),
                           static_cast<ssize_t>(kPreviewBytes));
}

esp_err_t WebServer::XiaozhiToggleHandler(httpd_req_t* req) {
    Application::GetInstance().ToggleChatState();
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"state\":%d}",
             static_cast<int>(Application::GetInstance().GetDeviceState()));
    return SendJson(req, "200 OK", buf);
}

esp_err_t WebServer::XiaozhiVolumeHandler(httpd_req_t* req) {
    char body[96];
    char val[8] = {0};
    if (ReadBody(req, body, sizeof(body)) < 0 || !FormGet(body, "v", val, sizeof(val))) {
        return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing v\"}");
    }
    int v = atoi(val);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if (auto codec = Board::GetInstance().GetAudioCodec()) {
        codec->SetOutputVolume(v);
    } else {
        return SendJson(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"no codec\"}");
    }
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"volume\":%d}", v);
    return SendJson(req, "200 OK", buf);
}

esp_err_t WebServer::XiaozhiBrightnessHandler(httpd_req_t* req) {
    char body[96];
    char val[8] = {0};
    if (ReadBody(req, body, sizeof(body)) < 0 || !FormGet(body, "v", val, sizeof(val))) {
        return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing v\"}");
    }
    int v = atoi(val);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if (auto bl = Board::GetInstance().GetBacklight()) {
        bl->SetBrightness(static_cast<uint8_t>(v), true);
    } else {
        return SendJson(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"no backlight\"}");
    }
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"brightness\":%d}", v);
    return SendJson(req, "200 OK", buf);
}

esp_err_t WebServer::XiaozhiOtaUrlHandler(httpd_req_t* req) {
    char body[384];
    char url[256] = {0};
    if (ReadBody(req, body, sizeof(body)) < 0) {
        return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"bad request\"}");
    }
    FormGet(body, "url", url, sizeof(url));
    const size_t len = strlen(url);
    if (len > 255) {
        return SendJson(req, "400 Bad Request",
                        "{\"ok\":false,\"error\":\"URL too long (max 255)\"}");
    }
    if (len > 0 && strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) {
        return SendJson(req, "400 Bad Request",
                        "{\"ok\":false,\"error\":\"must start with http:// or https://\"}");
    }
    Settings settings("wifi", true);
    if (len == 0) {
        settings.EraseKey("ota_url");
    } else {
        settings.SetString("ota_url", url);
    }
    return SendJson(req, "200 OK", "{\"ok\":true}");
}

esp_err_t WebServer::XiaozhiRebootHandler(httpd_req_t* req) {
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t err = httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
    xTaskCreate(RebootTask, "web_reboot", 2048, nullptr, 2, nullptr);
    return err;
}

void WebServer::RebootTask(void* /*arg*/) {
    vTaskDelay(pdMS_TO_TICKS(400));
    Application::GetInstance().Reboot();
    vTaskDelete(nullptr);
}

esp_err_t WebServer::WifiResetHandler(httpd_req_t* req) {
    TankController::GetInstance().RequestWifiConfig();
    return SendJson(req, "200 OK", "{\"ok\":true}");
}

esp_err_t WebServer::FaviconHandler(httpd_req_t* req) {
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, "", 0);
}

esp_err_t WebServer::NotFoundHandler(httpd_req_t* req, httpd_err_code_t error) {
    (void)error;
    httpd_resp_set_status(req, "404 Not Found");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_send(req, "Not found", HTTPD_RESP_USE_STRLEN);
}

}  // namespace cyber
