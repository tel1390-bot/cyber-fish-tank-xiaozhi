#include "cyber/media_player.h"

#include <esp_crt_bundle.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <time.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <strings.h>
#include <vector>

#include "audio_codec.h"
#include "board.h"
#include "simple_dec/esp_audio_simple_dec.h"
#include "simple_dec/esp_audio_simple_dec_default.h"

namespace cyber {

namespace {

constexpr const char* kTag = "CyberMedia";
constexpr uint32_t kOutRate = 24000;
constexpr size_t kPlaylistCap = 8192;
constexpr size_t kIoCap = 4096;
constexpr size_t kOutCapInit = 4096;
constexpr size_t kTaskStack = 14336;

struct StartReq {
    MediaKind kind = MediaKind::kNone;
    int index = -1;
    char title[64] = {0};
    char ascii_title[48] = {0};
    char subtitle[48] = {0};
    char url[384] = {0};
};

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
MediaStatus g_status;
StartReq g_req;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_running{false};
bool g_task_caps = false;

MediaStatus GetStatus() {
    portENTER_CRITICAL(&g_mux);
    MediaStatus s = g_status;
    portEXIT_CRITICAL(&g_mux);
    return s;
}

void SetState(MediaState st) {
    portENTER_CRITICAL(&g_mux);
    g_status.state = st;
    portEXIT_CRITICAL(&g_mux);
}

bool TimeValidForTls() {
    return time(nullptr) > 1735689600;
}

void* AllocPsram(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

bool EndsWithIgnoreCase(const std::string& s, const char* suffix) {
    const size_t n = strlen(suffix);
    if (s.size() < n) return false;
    return strcasecmp(s.c_str() + s.size() - n, suffix) == 0;
}

void SanitizeAscii(const char* in, char* out, size_t cap, const char* fallback) {
    if (cap == 0) return;
    out[0] = 0;
    if (in) {
        size_t o = 0;
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(in);
             *p && o + 1 < cap; ++p) {
            if (*p >= 0x80) {
                o = 0;
                break;  // 非 ASCII：改用 fallback
            }
            char c = static_cast<char>(*p);
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            out[o++] = c;
        }
        out[o] = 0;
    }
    if (out[0] == 0) {
        size_t o = 0;
        for (const char* p = fallback ? fallback : "ONLINE AUDIO"; *p && o + 1 < cap; ++p) {
            char c = *p;
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            out[o++] = c;
        }
        out[o] = 0;
    }
}

// ---------------------------------------------------------------------------
// 小工具：从 URL 里取 host（用于自定义链接的屏幕标题）
// ---------------------------------------------------------------------------
std::string HostFromUrl(const char* url) {
    if (!url) return {};
    const char* p = strstr(url, "://");
    p = p ? p + 3 : url;
    const char* end = p;
    while (*end && *end != '/' && *end != '?' && *end != ':') ++end;
    return std::string(p, static_cast<size_t>(end - p));
}

// ---------------------------------------------------------------------------
// HTTP 文本获取（播放列表 / 小文件）
// ---------------------------------------------------------------------------
struct HttpTextCtx {
    char* buf = nullptr;
    size_t cap = 0;
    size_t len = 0;
};

esp_err_t HttpTextEvent(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        auto* ctx = static_cast<HttpTextCtx*>(evt->user_data);
        if (ctx && ctx->buf && ctx->len + 1 < ctx->cap) {
            const size_t room = ctx->cap - 1 - ctx->len;
            const size_t n = static_cast<size_t>(evt->data_len) < room
                                 ? static_cast<size_t>(evt->data_len)
                                 : room;
            memcpy(ctx->buf + ctx->len, evt->data, n);
            ctx->len += n;
            ctx->buf[ctx->len] = 0;
        }
    }
    return ESP_OK;
}

bool HttpGetText(const char* url, char* out, size_t cap, size_t* out_len, uint32_t timeout_ms) {
    if (!out || cap < 2) return false;
    out[0] = 0;
    if (out_len) *out_len = 0;
    HttpTextCtx ctx;
    ctx.buf = out;
    ctx.cap = cap;

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = static_cast<int>(timeout_ms);
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 512;
    cfg.max_redirection_count = 4;
    cfg.event_handler = HttpTextEvent;
    cfg.user_data = &ctx;
    cfg.crt_bundle_attach = TimeValidForTls() ? esp_crt_bundle_attach : nullptr;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;
    esp_http_client_set_header(client, "User-Agent", "Mozilla/5.0 (CyberTank)");
    const esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK || status != 200 || ctx.len == 0) {
        ESP_LOGW(kTag, "playlist GET failed: %s status=%d err=%s", url, status, esp_err_to_name(err));
        return false;
    }
    if (out_len) *out_len = ctx.len;
    return true;
}

// ---------------------------------------------------------------------------
// 流式 HTTP 连接（支持重定向、HTTPS、可选 ICY 元数据剥离）
// ---------------------------------------------------------------------------
struct StreamConn {
    esp_http_client_handle_t client = nullptr;
    int metaint = 0;
    int audio_left = 0;
    bool complete = false;
    char ctype[48] = {0};

    bool Open(const char* url) {
        // 直播流偶发首次连接超时/5xx：最多重试 3 次，每次回到原始 URL 重新走重定向
        for (int attempt = 0; attempt < 3 && !g_stop.load(); ++attempt) {
            if (attempt > 0) {
                ESP_LOGW(kTag, "retry media connect (%d/3)", attempt + 1);
                vTaskDelay(pdMS_TO_TICKS(400));
            }
            std::string current(url ? url : "");
            for (int redir = 0; redir < 5; ++redir) {
                if (current.empty()) break;
                esp_http_client_config_t cfg = {};
                cfg.url = current.c_str();
                cfg.method = HTTP_METHOD_GET;
                cfg.timeout_ms = 3500;  // 国内直播流首次 DNS/TCP/首包常超过 1s
                cfg.buffer_size = 2048;
                cfg.buffer_size_tx = 512;
                cfg.max_redirection_count = 4;
                cfg.crt_bundle_attach = TimeValidForTls() ? esp_crt_bundle_attach : nullptr;
                client = esp_http_client_init(&cfg);
                if (!client) return false;
                esp_http_client_set_header(client, "User-Agent", "Mozilla/5.0 (CyberTank)");
                esp_http_client_set_header(client, "Accept", "*/*");
                if (esp_http_client_open(client, 0) != ESP_OK) {
                    ESP_LOGW(kTag, "media connect failed: %.100s", current.c_str());
                    Close();
                    break;  // 外层 attempt 重试
                }
                esp_http_client_fetch_headers(client);
                const int code = esp_http_client_get_status_code(client);
                if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
                    char* loc = nullptr;
                    std::string next;
                    if (esp_http_client_get_header(client, "Location", &loc) == ESP_OK && loc) {
                        next = ResolveUrl(current, loc);
                    }
                    Close();
                    current = next;
                    continue;
                }
                if (code != 200 && code != 206) {
                    ESP_LOGW(kTag, "media HTTP status=%d: %.100s", code, current.c_str());
                    Close();
                    if (code >= 400 && code < 500) return false;  // 4xx 为永久错误，不重试
                    break;  // 5xx 等可恢复错误，外层 attempt 重试
                }
                char* ct = nullptr;
                if (esp_http_client_get_header(client, "Content-Type", &ct) == ESP_OK && ct) {
                    strlcpy(ctype, ct, sizeof(ctype));
                }
                char* mi = nullptr;
                if (esp_http_client_get_header(client, "icy-metaint", &mi) == ESP_OK && mi) {
                    metaint = atoi(mi);
                    audio_left = metaint;
                }
                return true;
            }
        }
        return false;
    }

    static std::string ResolveUrl(const std::string& base, const std::string& ref) {
        if (ref.rfind("http://", 0) == 0 || ref.rfind("https://", 0) == 0) return ref;
        const size_t scheme = base.find("://");
        if (scheme == std::string::npos) return ref;
        const size_t host_start = scheme + 3;
        if (!ref.empty() && ref[0] == '/') {
            const size_t slash = base.find('/', host_start);
            const std::string origin = slash == std::string::npos ? base : base.substr(0, slash);
            return origin + ref;
        }
        const size_t slash = base.rfind('/');
        if (slash == std::string::npos || slash < host_start) return ref;
        return base.substr(0, slash + 1) + ref;
    }

    int ReadRaw(uint8_t* dst, int cap) {
        if (!client) return -1;
        const int n = esp_http_client_read(client, reinterpret_cast<char*>(dst), cap);
        if (n > 0) return n;
        if (n == -ESP_ERR_HTTP_EAGAIN) return 0;
        if (n == 0) {
            if (esp_http_client_is_complete_data_received(client)) {
                complete = true;
                return -1;
            }
            return 0;
        }
        if (esp_http_client_is_complete_data_received(client)) complete = true;
        return -1;
    }

    // 返回 >0 字节数；0 超时；-1 结束/错误
    int Read(uint8_t* dst, int cap) {
        if (!client || cap <= 0) return -1;
        if (metaint <= 0) {
            const int n = ReadRaw(dst, cap);
            if (n == 0) return 0;
            return n;
        }
        int total = 0;
        while (total < cap) {
            if (g_stop.load()) return -1;
            if (audio_left <= 0) {
                // 跳过 ICY 元数据块：1 字节长度（单位 16 字节）+ 数据
                uint8_t lb = 0;
                const int r = ReadRaw(&lb, 1);
                if (r <= 0) return total > 0 ? total : r;
                int skip = static_cast<int>(lb) * 16;
                uint8_t tmp[64];
                while (skip > 0) {
                    const int want = skip > static_cast<int>(sizeof(tmp)) ? static_cast<int>(sizeof(tmp)) : skip;
                    const int n = ReadRaw(tmp, want);
                    if (n <= 0) return total > 0 ? total : n;
                    skip -= n;
                }
                audio_left = metaint;
                continue;
            }
            int want = cap - total;
            if (audio_left < want) want = audio_left;
            const int r = ReadRaw(dst + total, want);
            if (r <= 0) return total > 0 ? total : r;
            total += r;
            audio_left -= r;
            break;  // 每次返回一批，方便及时检查 stop
        }
        return total;
    }

    void Close() {
        if (client) {
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            client = nullptr;
        }
    }

    ~StreamConn() { Close(); }
};

// ---------------------------------------------------------------------------
// 解码 + 重采样输出
// ---------------------------------------------------------------------------
struct PlayCtx {
    AudioCodec* codec = nullptr;
    esp_audio_simple_dec_handle_t dec = nullptr;
    esp_audio_simple_dec_type_t dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_NONE;
    uint32_t dec_rate = 0;
    uint8_t dec_ch = 0;
    double rs_pos = 0.0;
    int16_t rs_prev = 0;
    uint32_t rs_in_rate = 0;
    bool wrote_audio = false;
    uint8_t* out_buf = nullptr;
    size_t out_cap = 0;
    uint8_t* io_buf = nullptr;
    size_t io_cap = 0;
    std::vector<int16_t> mono;
    std::vector<int16_t> resamp;
};

void CleanupContext(PlayCtx& ctx) {
    if (ctx.dec) {
        esp_audio_simple_dec_close(ctx.dec);
        ctx.dec = nullptr;
    }
    if (ctx.out_buf) {
        heap_caps_free(ctx.out_buf);
        ctx.out_buf = nullptr;
    }
    if (ctx.io_buf) {
        heap_caps_free(ctx.io_buf);
        ctx.io_buf = nullptr;
    }
}

bool ResizeOut(PlayCtx& ctx, size_t need) {
    if (need < ctx.out_cap) return true;
    uint8_t* nb = static_cast<uint8_t*>(heap_caps_realloc(ctx.out_buf, need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!nb) nb = static_cast<uint8_t*>(realloc(ctx.out_buf, need));
    if (!nb) return false;
    ctx.out_buf = nb;
    ctx.out_cap = need;
    return true;
}

bool EnsureDecoder(PlayCtx& ctx, esp_audio_simple_dec_type_t type) {
    if (ctx.dec && ctx.dec_type == type) return true;
    if (ctx.dec) {
        esp_audio_simple_dec_close(ctx.dec);
        ctx.dec = nullptr;
    }
    static bool registered = false;
    if (!registered) {
        const esp_audio_err_t er = esp_audio_simple_dec_register_default();
        if (er != ESP_AUDIO_ERR_OK) {
            ESP_LOGW(kTag, "register audio decoders failed: %d", static_cast<int>(er));
            return false;
        }
        registered = true;
    }
    esp_audio_simple_dec_cfg_t cfg = {};
    cfg.dec_type = type;
    cfg.dec_cfg = nullptr;
    cfg.cfg_size = 0;
    cfg.use_frame_dec = false;
    const esp_audio_err_t er = esp_audio_simple_dec_open(&cfg, &ctx.dec);
    if (er != ESP_AUDIO_ERR_OK) {
        ESP_LOGW(kTag, "open decoder type=%d failed: %d", static_cast<int>(type), static_cast<int>(er));
        ctx.dec = nullptr;
        return false;
    }
    ctx.dec_type = type;
    ctx.dec_rate = 0;
    ctx.dec_ch = 0;
    ctx.rs_pos = 0.0;
    ctx.rs_prev = 0;
    ctx.rs_in_rate = 0;
    ESP_LOGI(kTag, "decoder opened type=%d", static_cast<int>(type));
    return true;
}

bool OutputPcm(PlayCtx& ctx, const uint8_t* pcm, size_t bytes) {
    if (!ctx.codec || bytes < sizeof(int16_t)) return true;
    const int ch = ctx.dec_ch ? ctx.dec_ch : 1;
    const size_t bpf = sizeof(int16_t) * static_cast<size_t>(ch);
    const size_t frames = bytes / bpf;
    if (frames == 0) return true;
    const auto* src = reinterpret_cast<const int16_t*>(pcm);
    ctx.mono.resize(frames);
    if (ch == 1) {
        memcpy(ctx.mono.data(), src, frames * sizeof(int16_t));
    } else {
        for (size_t i = 0; i < frames; ++i) {
            int32_t acc = 0;
            for (int c = 0; c < ch; ++c) acc += src[i * static_cast<size_t>(ch) + static_cast<size_t>(c)];
            ctx.mono[i] = static_cast<int16_t>(acc / ch);
        }
    }

    const uint32_t rate = ctx.dec_rate ? ctx.dec_rate : kOutRate;
    if (rate == kOutRate) {
        ctx.codec->OutputData(ctx.mono);
    } else {
        if (ctx.rs_in_rate != rate) {
            ctx.rs_in_rate = rate;
            ctx.rs_pos = 0.0;
            ctx.rs_prev = 0;
        }
        const double step = static_cast<double>(rate) / static_cast<double>(kOutRate);
        ctx.resamp.clear();
        ctx.resamp.reserve(static_cast<size_t>(static_cast<double>(frames) / step) + 4);
        double pos = ctx.rs_pos;
        while (pos < static_cast<double>(frames)) {
            const size_t i0 = static_cast<size_t>(pos);
            const double frac = pos - static_cast<double>(i0);
            const int16_t a = (i0 == 0) ? ctx.rs_prev : ctx.mono[i0 - 1];
            const int16_t b = ctx.mono[i0 < frames ? i0 : frames - 1];
            const double v = static_cast<double>(a) + (static_cast<double>(b) - static_cast<double>(a)) * frac;
            ctx.resamp.push_back(static_cast<int16_t>(v));
            pos += step;
        }
        pos -= static_cast<double>(frames);
        if (pos < 0.0) pos = 0.0;
        ctx.rs_pos = pos;
        ctx.rs_prev = ctx.mono[frames - 1];
        if (!ctx.resamp.empty()) ctx.codec->OutputData(ctx.resamp);
    }

    if (!ctx.wrote_audio) {
        ctx.wrote_audio = true;
        SetState(MediaState::kPlaying);
    }
    return true;
}

bool FeedDecoder(PlayCtx& ctx, const uint8_t* data, size_t len, bool eos) {
    if (!ctx.dec) return false;
    uint8_t dummy = 0;
    esp_audio_simple_dec_raw_t raw = {};
    raw.buffer = data ? const_cast<uint8_t*>(data) : &dummy;
    raw.len = static_cast<uint32_t>(len);
    raw.eos = eos;
    bool first = true;
    while (!g_stop.load()) {
        if (raw.len == 0 && !(eos && first)) break;
        first = false;
        esp_audio_simple_dec_out_t out = {};
        out.buffer = ctx.out_buf;
        out.len = static_cast<uint32_t>(ctx.out_cap);
        const esp_audio_err_t er = esp_audio_simple_dec_process(ctx.dec, &raw, &out);
        if (er == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            const size_t need = out.needed_size ? out.needed_size : ctx.out_cap * 2;
            if (!ResizeOut(ctx, need)) return false;
            continue;
        }
        if (out.decoded_size > 0) {
            esp_audio_simple_dec_info_t info = {};
            if (esp_audio_simple_dec_get_info(ctx.dec, &info) == ESP_AUDIO_ERR_OK && info.sample_rate > 0) {
                ctx.dec_rate = info.sample_rate;
                ctx.dec_ch = info.channel ? info.channel : 1;
            }
            if (!OutputPcm(ctx, ctx.out_buf, out.decoded_size)) return false;
        }
        if (raw.consumed == 0) break;
        raw.buffer += raw.consumed;
        raw.len -= raw.consumed;
        if (raw.len == 0) break;
    }
    return true;
}

esp_audio_simple_dec_type_t DetectType(const uint8_t* p, size_t n, const char* url, const char* ctype) {
    if (n >= 4 && memcmp(p, "fLaC", 4) == 0) return ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC;
    if (n >= 4 && memcmp(p, "OggS", 4) == 0) return ESP_AUDIO_SIMPLE_DEC_TYPE_OGG;
    if (n >= 4 && memcmp(p, "RIFF", 4) == 0) return ESP_AUDIO_SIMPLE_DEC_TYPE_WAV;
    if (n >= 3 && memcmp(p, "ID3", 3) == 0) return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
    if (n >= 2 && p[0] == 0xFF && (p[1] & 0xE0) == 0xE0) {
        if ((p[1] & 0xF6) == 0xF0) return ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
        return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
    }
    if (n >= 2 && p[0] == 0x47 && (n < 189 || p[188] == 0x47)) return ESP_AUDIO_SIMPLE_DEC_TYPE_TS;

    const std::string u(url ? url : "");
    const std::string ct(ctype ? ctype : "");
    if (EndsWithIgnoreCase(u, ".ts") || ct.find("mp2t") != std::string::npos) return ESP_AUDIO_SIMPLE_DEC_TYPE_TS;
    if (EndsWithIgnoreCase(u, ".mp3") || strcasestr(ct.c_str(), "mpeg") != nullptr) return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
    if (EndsWithIgnoreCase(u, ".aac") || strcasestr(ct.c_str(), "aac") != nullptr) return ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
    if (EndsWithIgnoreCase(u, ".flac") || strcasestr(ct.c_str(), "flac") != nullptr) return ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC;
    if (EndsWithIgnoreCase(u, ".m4a") || strcasestr(ct.c_str(), "mp4") != nullptr) return ESP_AUDIO_SIMPLE_DEC_TYPE_M4A;
    if (EndsWithIgnoreCase(u, ".ogg") || strcasestr(ct.c_str(), "ogg") != nullptr) return ESP_AUDIO_SIMPLE_DEC_TYPE_OGG;
    if (EndsWithIgnoreCase(u, ".wav") || strcasestr(ct.c_str(), "wav") != nullptr) return ESP_AUDIO_SIMPLE_DEC_TYPE_WAV;
    return ESP_AUDIO_SIMPLE_DEC_TYPE_NONE;
}

// ---------------------------------------------------------------------------
// 直连流
// ---------------------------------------------------------------------------
bool PlayDirect(PlayCtx& ctx, const char* url) {
    StreamConn conn;
    if (!conn.Open(url)) return false;
    int n = conn.Read(ctx.io_buf, static_cast<int>(ctx.io_cap));
    int tries = 0;
    while (n == 0 && !g_stop.load() && ++tries < 700) {
        vTaskDelay(pdMS_TO_TICKS(5));
        n = conn.Read(ctx.io_buf, static_cast<int>(ctx.io_cap));
    }
    if (n <= 0) return false;
    const auto type = DetectType(ctx.io_buf, static_cast<size_t>(n), url, conn.ctype);
    if (type == ESP_AUDIO_SIMPLE_DEC_TYPE_NONE) {
        ESP_LOGW(kTag, "unsupported stream type: ctype=%s", conn.ctype);
        return false;
    }
    // 直播 MP3 通常从帧中间开始下发，跳过到下一个帧同步头，避免开播爆音/解码器长时间 resync
    if (type == ESP_AUDIO_SIMPLE_DEC_TYPE_MP3 && n > 2) {
        int sync = -1;
        for (int i = 0; i + 1 < n; ++i) {
            if (ctx.io_buf[i] == 0xFF && (ctx.io_buf[i + 1] & 0xE0) == 0xE0 &&
                (ctx.io_buf[i + 1] & 0xF6) != 0xF0) {
                sync = i;
                break;
            }
        }
        if (sync > 0) {
            memmove(ctx.io_buf, ctx.io_buf + sync, static_cast<size_t>(n - sync));
            n -= sync;
        }
    }
    SetState(MediaState::kBuffering);
    if (!EnsureDecoder(ctx, type)) return false;
    if (!FeedDecoder(ctx, ctx.io_buf, static_cast<size_t>(n), false)) return false;

    int stalls = 0;
    while (!g_stop.load()) {
        const int got = conn.Read(ctx.io_buf, static_cast<int>(ctx.io_cap));
        if (got > 0) {
            stalls = 0;
            if (!FeedDecoder(ctx, ctx.io_buf, static_cast<size_t>(got), false)) break;
        } else if (got == 0) {
            if (++stalls > 600) {
                ESP_LOGW(kTag, "stream stalled, closing");
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            if (conn.complete && !g_stop.load()) {
                FeedDecoder(ctx, nullptr, 0, true);
            }
            break;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// HLS
// ---------------------------------------------------------------------------
std::string ResolveRef(const std::string& base, const std::string& ref) {
    return StreamConn::ResolveUrl(base, ref);
}

void ParsePlaylist(const char* body, const std::string& base, std::vector<std::string>* uris,
                   bool* is_master, bool* endlist) {
    uris->clear();
    *is_master = false;
    *endlist = false;
    const char* p = body;
    while (p && *p) {
        const char* eol = strchr(p, '\n');
        size_t len = eol ? static_cast<size_t>(eol - p) : strlen(p);
        while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t')) --len;
        if (len > 0) {
            if (len >= 17 && strncmp(p, "#EXT-X-STREAM-INF", 17) == 0) {
                *is_master = true;
            } else if (len >= 14 && strncmp(p, "#EXT-X-ENDLIST", 14) == 0) {
                *endlist = true;
            } else if (p[0] != '#') {
                uris->push_back(ResolveRef(base, std::string(p, len)));
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
}

bool PlaySegment(PlayCtx& ctx, const char* url) {
    StreamConn conn;
    if (!conn.Open(url)) return false;
    bool ok = false;
    bool first = true;
    int stall = 0;
    while (!g_stop.load()) {
        const int got = conn.Read(ctx.io_buf, static_cast<int>(ctx.io_cap));
        if (got > 0) {
            stall = 0;
            if (first) {
                first = false;
                auto type = DetectType(ctx.io_buf, static_cast<size_t>(got), url, conn.ctype);
                if (type == ESP_AUDIO_SIMPLE_DEC_TYPE_NONE) type = ESP_AUDIO_SIMPLE_DEC_TYPE_TS;
                if (!EnsureDecoder(ctx, type)) return false;
                SetState(MediaState::kBuffering);
            }
            if (!FeedDecoder(ctx, ctx.io_buf, static_cast<size_t>(got), false)) return false;
            ok = true;
        } else if (got == 0) {
            if (++stall > 400) break;
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            break;
        }
    }
    return ok;
}

bool PlayHls(PlayCtx& ctx, const char* url) {
    char* body = static_cast<char*>(AllocPsram(kPlaylistCap));
    if (!body) return false;
    std::string playlist_url(url);
    std::string last_seg;
    bool have_last = false;
    bool ok = false;
    int empty_loops = 0;

    for (;;) {
        if (g_stop.load()) break;
        std::vector<std::string> uris;
        bool endlist = false;
        bool got_media = false;
        for (int depth = 0; depth < 4; ++depth) {
            size_t len = 0;
            if (!HttpGetText(playlist_url.c_str(), body, kPlaylistCap, &len, 6000)) break;
            bool master = false;
            ParsePlaylist(body, playlist_url, &uris, &master, &endlist);
            if (master && !uris.empty()) {
                playlist_url = uris[0];
                continue;
            }
            if (!master) got_media = true;
            break;
        }
        if (!got_media || uris.empty()) {
            if (g_stop.load()) break;
            if (!have_last && ++empty_loops > 3) break;
            vTaskDelay(pdMS_TO_TICKS(800));
            continue;
        }

        size_t start = 0;
        if (have_last) {
            bool found = false;
            for (size_t i = 0; i < uris.size(); ++i) {
                if (uris[i] == last_seg) {
                    start = i + 1;
                    found = true;
                    break;
                }
            }
            if (!found) start = uris.size() > 1 ? uris.size() - 1 : 0;
        }

        bool played = false;
        for (size_t i = start; i < uris.size() && !g_stop.load(); ++i) {
            last_seg = uris[i];
            have_last = true;
            played = true;
            if (!PlaySegment(ctx, uris[i].c_str())) {
                if (g_stop.load()) break;
                ESP_LOGW(kTag, "HLS segment failed, refreshing playlist");
                break;
            }
            ok = true;
        }
        if (endlist && start >= uris.size()) break;  // 点播列表已播完
        if (endlist && played && start == uris.size()) break;
        if (!played) vTaskDelay(pdMS_TO_TICKS(600));
    }
    free(body);
    return ok;
}

void MediaTask(void*) {
    PlayCtx ctx;
    ctx.codec = Board::GetInstance().GetAudioCodec();
    ctx.io_cap = kIoCap;
    ctx.io_buf = static_cast<uint8_t*>(AllocPsram(ctx.io_cap));
    ctx.out_cap = kOutCapInit;
    ctx.out_buf = static_cast<uint8_t*>(AllocPsram(ctx.out_cap));

    bool ok = false;
    if (ctx.codec && ctx.io_buf && ctx.out_buf) {
        const std::string url(g_req.url);
        const bool hls = url.find("m3u8") != std::string::npos;
        ESP_LOGI(kTag, "play %s: %.80s -> %.120s", MediaPlayer::KindName(g_req.kind),
                 g_req.title, url.c_str());
        if (hls) {
            ok = PlayHls(ctx, url.c_str());
        } else {
            ok = PlayDirect(ctx, url.c_str());
        }
    } else {
        ESP_LOGW(kTag, "media buffers unavailable (codec=%p io=%p out=%p)",
                 ctx.codec, ctx.io_buf, ctx.out_buf);
    }

    if (g_stop.load()) {
        SetState(MediaState::kStopped);
    } else if (!ok) {
        SetState(MediaState::kError);
    } else {
        SetState(MediaState::kStopped);
    }
    CleanupContext(ctx);
    g_running.store(false);
    if (g_task_caps) {
        vTaskDeleteWithCaps(nullptr);
    } else {
        vTaskDelete(nullptr);
    }
}

bool StartInternal(MediaKind kind, int index, const char* url, const char* title,
                   const char* ascii_title, const char* subtitle) {
    if (!url || !url[0]) return false;
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) return false;
    MediaPlayer::GetInstance().Stop();

    portENTER_CRITICAL(&g_mux);
    MediaStatus st;
    st.kind = kind;
    st.state = MediaState::kConnecting;
    st.index = index;
    strlcpy(st.title, title ? title : "ONLINE AUDIO", sizeof(st.title));
    strlcpy(st.ascii_title, ascii_title ? ascii_title : "ONLINE AUDIO", sizeof(st.ascii_title));
    strlcpy(st.subtitle, subtitle ? subtitle : "", sizeof(st.subtitle));
    g_status = st;
    g_req.kind = kind;
    g_req.index = index;
    strlcpy(g_req.title, st.title, sizeof(g_req.title));
    strlcpy(g_req.ascii_title, st.ascii_title, sizeof(g_req.ascii_title));
    strlcpy(g_req.subtitle, st.subtitle, sizeof(g_req.subtitle));
    strlcpy(g_req.url, url, sizeof(g_req.url));
    portEXIT_CRITICAL(&g_mux);

    g_stop.store(false);
    g_running.store(true);
    BaseType_t rc = xTaskCreatePinnedToCoreWithCaps(MediaTask, "cyber_media", kTaskStack, nullptr, 4,
                                                   nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (rc == pdPASS) {
        g_task_caps = true;
    } else {
        g_task_caps = false;
        rc = xTaskCreatePinnedToCore(MediaTask, "cyber_media", kTaskStack, nullptr, 4, nullptr, 1);
    }
    if (rc != pdPASS) {
        g_running.store(false);
        SetState(MediaState::kError);
        ESP_LOGW(kTag, "create media task failed");
        return false;
    }
    return true;
}

}  // namespace

MediaPlayer& MediaPlayer::GetInstance() {
    static MediaPlayer instance;
    return instance;
}

int MediaPlayer::RadioCount() { return RadioCatalog().count; }

const MediaEntry& MediaPlayer::RadioAt(int index) {
    const MediaCatalog cat = RadioCatalog();
    if (index < 0 || index >= cat.count) index = 0;
    return cat.items[index];
}

int MediaPlayer::MusicCount() { return MusicCatalog().count; }

const MediaEntry& MediaPlayer::MusicAt(int index) {
    const MediaCatalog cat = MusicCatalog();
    if (index < 0 || index >= cat.count) index = 0;
    return cat.items[index];
}

const char* MediaPlayer::KindName(MediaKind kind) {
    switch (kind) {
        case MediaKind::kRadio: return "radio";
        case MediaKind::kMusic: return "music";
        default: return "none";
    }
}

const char* MediaPlayer::StateName(MediaState state) {
    switch (state) {
        case MediaState::kStopped: return "stopped";
        case MediaState::kConnecting: return "connecting";
        case MediaState::kBuffering: return "buffering";
        case MediaState::kPlaying: return "playing";
        case MediaState::kError: return "error";
        default: return "stopped";
    }
}

bool MediaPlayer::PlayRadio(int index) {
    const MediaCatalog cat = RadioCatalog();
    if (index < 0 || index >= cat.count) return false;
    const MediaEntry& e = cat.items[index];
    return StartInternal(MediaKind::kRadio, index, e.url, e.name, e.ascii, "RADIO");
}

bool MediaPlayer::PlayMusic(int index) {
    const MediaCatalog cat = MusicCatalog();
    if (index < 0 || index >= cat.count) return false;
    const MediaEntry& e = cat.items[index];
    return StartInternal(MediaKind::kMusic, index, e.url, e.name, e.ascii, "MUSIC");
}

bool MediaPlayer::PlayUrl(MediaKind kind, const char* url, const char* title) {
    if (kind != MediaKind::kRadio && kind != MediaKind::kMusic) kind = MediaKind::kMusic;
    const std::string host = HostFromUrl(url);
    char display[64] = {0};
    if (title && title[0]) {
        strlcpy(display, title, sizeof(display));
    } else if (!host.empty()) {
        strlcpy(display, host.c_str(), sizeof(display));
    } else {
        strlcpy(display, "ONLINE AUDIO", sizeof(display));
    }
    char ascii[48] = {0};
    SanitizeAscii(title, ascii, sizeof(ascii), host.empty() ? "ONLINE AUDIO" : host.c_str());
    return StartInternal(kind, -1, url, display, ascii, kind == MediaKind::kRadio ? "RADIO URL" : "MUSIC URL");
}

void MediaPlayer::Stop() {
    if (!g_running.load()) return;
    g_stop.store(true);
    const int64_t t0 = esp_timer_get_time();
    while (g_running.load() && (esp_timer_get_time() - t0) < 3500000) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (g_running.load()) {
        ESP_LOGW(kTag, "media task did not stop within 3.5s");
    }
}

bool MediaPlayer::IsActive() const {
    return g_running.load() && !g_stop.load();
}

MediaStatus MediaPlayer::Status() const {
    return GetStatus();
}

}  // namespace cyber
