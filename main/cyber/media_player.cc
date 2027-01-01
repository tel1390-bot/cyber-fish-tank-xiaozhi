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
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <strings.h>
#include <vector>

#include "application.h"
#include "audio_codec.h"
#include "audio_service.h"
#include "board.h"
#include "decoder/esp_audio_dec_default.h"
#include "simple_dec/esp_audio_simple_dec.h"
#include "simple_dec/esp_audio_simple_dec_default.h"

namespace cyber {
namespace {

// ---------------------------------------------------------------------------
// 实时频谱分析：16 个对数带通（RBJ biquad），喂屏幕频谱条 + 板载 LED
// 只对最终输出 PCM（24 kHz 单声道）抽样处理，隔点取一（12 kHz 分析率），
// 16 个二阶滤波器 × 12 kHz ≈ 1.9 M 乘加/秒，双核完全吃得下。
// ---------------------------------------------------------------------------
constexpr int kAnalysisRate = 12000;  // kOutRate(24 kHz) 隔点取一
constexpr float kBandFmin = 55.0f;
constexpr float kBandFmax = 5000.0f;

struct BandFilter {
    float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    float env = 0;
};

BandFilter g_bands[kVisBands];
bool g_bands_ready = false;
float g_smooth[kVisBands] = {0};
float g_peak = 0;
portMUX_TYPE g_vis_mux = portMUX_INITIALIZER_UNLOCKED;
MediaVisual g_vis;

void InitBands() {
    const float ratio = powf(kBandFmax / kBandFmin, 1.0f / static_cast<float>(kVisBands - 1));
    constexpr float kQ = 2.2f;
    float f = kBandFmin;
    for (int i = 0; i < kVisBands; ++i) {
        const float w0 = 2.0f * static_cast<float>(M_PI) * f / static_cast<float>(kAnalysisRate);
        const float sw = sinf(w0);
        const float cw = cosf(w0);
        const float alpha = sw / (2.0f * kQ);
        const float a0 = 1.0f + alpha;
        BandFilter& q = g_bands[i];
        q.b0 = alpha / a0;
        q.b1 = 0.0f;
        q.b2 = -alpha / a0;
        q.a1 = -2.0f * cw / a0;
        q.a2 = (1.0f - alpha) / a0;
        q.x1 = q.x2 = q.y1 = q.y2 = q.env = 0.0f;
        f *= ratio;
    }
    g_bands_ready = true;
}

void AnalyzePcm(const int16_t* data, size_t n) {
    if (!data || n < 64) return;
    if (!g_bands_ready) InitBands();
    float sum_sq = 0.0f;
    float band_env[kVisBands] = {0};
    size_t counted = 0;
    for (size_t k = 0; k < n; k += 2) {
        const float x = static_cast<float>(data[k]);
        sum_sq += x * x;
        ++counted;
        for (int b = 0; b < kVisBands; ++b) {
            BandFilter& q = g_bands[b];
            const float y = q.b0 * x + q.b1 * q.x1 + q.b2 * q.x2 - q.a1 * q.y1 - q.a2 * q.y2;
            q.x2 = q.x1;
            q.x1 = x;
            q.y2 = q.y1;
            q.y1 = y;
            const float a = fabsf(y);
            q.env = (a > q.env * 0.995f) ? a : q.env * 0.995f;
            if (q.env > band_env[b]) band_env[b] = q.env;
        }
    }
    if (counted == 0) return;

    MediaVisual out;
    float cx_num = 0.0f;
    float cx_den = 0.0f;
    for (int b = 0; b < kVisBands; ++b) {
        const float e = band_env[b];
        float v = 0.0f;
        if (e > 12.0f) {
            v = sqrtf(fminf(e / 32768.0f, 1.0f)) * 255.0f;
        }
        float& s = g_smooth[b];
        s = (v > s) ? v : s * 0.80f;  // 起得快、落得慢，看着像真频谱
        if (s < 1.0f) s = 0.0f;
        out.bands[b] = static_cast<uint8_t>(fminf(s, 255.0f));
        cx_num += s * static_cast<float>(b);
        cx_den += s;
    }
    const float rms = sqrtf(sum_sq / static_cast<float>(counted));
    const float lvl = fminf(rms / 9000.0f, 1.0f) * 255.0f;
    out.level = static_cast<uint8_t>(lvl);
    g_peak = (lvl > g_peak * 0.93f) ? lvl : g_peak * 0.93f;
    out.peak = static_cast<uint8_t>(fminf(g_peak, 255.0f));
    out.centroid = cx_den > 1.0f
                       ? static_cast<uint8_t>(
                             fminf((cx_num / cx_den) / static_cast<float>(kVisBands - 1), 1.0f) * 255.0f)
                       : 0;

    portENTER_CRITICAL(&g_vis_mux);
    g_vis = out;
    portEXIT_CRITICAL(&g_vis_mux);
}

void ClearVisual() {
    for (int b = 0; b < kVisBands; ++b) g_smooth[b] = 0.0f;
    g_peak = 0.0f;
    portENTER_CRITICAL(&g_vis_mux);
    g_vis = MediaVisual();
    portEXIT_CRITICAL(&g_vis_mux);
}

}  // namespace

MediaVisual GetVisual() {
    portENTER_CRITICAL(&g_vis_mux);
    MediaVisual v = g_vis;
    portEXIT_CRITICAL(&g_vis_mux);
    return v;
}

uint8_t VisualBar(const MediaVisual& v, int i, int n) {
    if (n <= 0 || i < 0 || i >= n) return 0;
    int lo = i * kVisBands / n;
    int hi = (i + 1) * kVisBands / n - 1;
    if (hi < lo) hi = lo;
    uint8_t m = 0;
    for (int b = lo; b <= hi && b < kVisBands; ++b) {
        if (v.bands[b] > m) m = v.bands[b];
    }
    return m;
}

namespace {

constexpr const char* kTag = "CyberMedia";
constexpr uint32_t kOutRate = 24000;
constexpr size_t kPlaylistCap = 8192;
constexpr size_t kIoCap = 4096;
constexpr size_t kTsPacketSize = 188;  // MPEG-TS 固定包长，喂解码器必须按包对齐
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
std::atomic<bool> g_force_error{false};
std::atomic<int64_t> g_state_ms{0};
bool g_task_caps = false;

// “一直 LOADING” 看门狗上限：连接 + 首包 + HLS 首分片最坏约十几秒，20 s 还没出声即判失败
constexpr int64_t kStuckTimeoutMs = 20000;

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
    g_state_ms.store(esp_timer_get_time() / 1000);
}

// 小智待机时 AudioService 的电源定时器会关掉 codec 输出（i2s_channel_disable），
// 而媒体播放复用它，所以必须自己把输出打开，否则写音频拿不到通道。
// 同时要告诉 AudioService“输出正被外部占用”，否则它的 1 s 定时器会把我们刚打开的输出
// 每隔一秒又关掉一次（表现为电台每秒一次断音/爆音）。
void AcquireOutput() {
    ::Application::GetInstance().GetAudioService().SetExternalOutputActive(true);
    AudioCodec* codec = Board::GetInstance().GetAudioCodec();
    if (codec && !codec->output_enabled()) {
        codec->EnableOutput(true);
        ESP_LOGI(kTag, "codec output enabled for media");
    }
}

void ReleaseOutput() {
    ::Application::GetInstance().GetAudioService().SetExternalOutputActive(false);
    AudioCodec* codec = Board::GetInstance().GetAudioCodec();
    if (codec && codec->output_enabled()) {
        codec->EnableOutput(false);
        ESP_LOGI(kTag, "codec output released by media");
    }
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
// 自己解 TS 复用（不用 esp_ts_dec）：
// 内置 ts_dec 对“块边界不在 TS 包边界 / PES 头跨包”的流处理不稳，会把 ES 错位，
// 解码器于是报 “AAC only support 1-2 channel / Failed to decode aac frame”。
// 这里自己解 PAT/PMT 找音频 PID，剥 PES 头拼出 ES，再按 ADTS 帧长切齐后喂解码器。
struct TsDemux {
    uint16_t pmt_pid = 0x1FFF;
    uint16_t audio_pid = 0x1FFF;
    esp_audio_simple_dec_type_t audio_type = ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
    bool type_known = false;
    std::vector<uint8_t> es;  // 已剥掉 TS/PES 的音频 ES（ADTS/MP3 字节流）
};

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
    bool dec_failed = false;  // 解码器注册/打开失败：直接结束播放，不要每片重试刷屏
    uint32_t dbg_pkt = 0;
    uint32_t dbg_feed = 0;
    uint32_t dbg_pcm = 0;
    uint8_t* out_buf = nullptr;
    size_t out_cap = 0;
    uint8_t* io_buf = nullptr;
    size_t io_cap = 0;
    TsDemux ts;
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
        // 两层注册缺一不可：esp_audio_dec_register_default() 注册底层解码器
        // （AAC/MP3/FLAC…），esp_audio_simple_dec_register_default() 注册容器解析
        // （TS/WAV/OGG/M4A）。只注册后者时 TS 里的 AAC 会报 “Decoder AAC not registered”。
        const esp_audio_err_t der = esp_audio_dec_register_default();
        if (der != ESP_AUDIO_ERR_OK) {
            ESP_LOGW(kTag, "register audio decoders failed: %d", static_cast<int>(der));
            ctx.dec_failed = true;
            return false;
        }
        const esp_audio_err_t er = esp_audio_simple_dec_register_default();
        if (er != ESP_AUDIO_ERR_OK) {
            ESP_LOGW(kTag, "register simple decoders failed: %d", static_cast<int>(er));
            ctx.dec_failed = true;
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
        ctx.dec_failed = true;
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
        AnalyzePcm(ctx.mono.data(), ctx.mono.size());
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
        if (!ctx.resamp.empty()) {
            AnalyzePcm(ctx.resamp.data(), ctx.resamp.size());
            ctx.codec->OutputData(ctx.resamp);
        }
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
        ++ctx.dbg_feed;
        if (ctx.dbg_feed % 200 == 0) {
            ESP_LOGW(kTag, "feed#%u er=%d consumed=%u pcm=%u es=%u pkt=%u",
                     static_cast<unsigned>(ctx.dbg_feed), static_cast<int>(er),
                     static_cast<unsigned>(raw.consumed), static_cast<unsigned>(out.decoded_size),
                     static_cast<unsigned>(ctx.ts.es.size()), static_cast<unsigned>(ctx.dbg_pkt));
        }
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

// ---------------------------------------------------------------------------
// TS 自解复用（PAT/PMT → 音频 PID → PES 头剥离 → ADTS 帧切齐）
// ---------------------------------------------------------------------------
void TsParsePat(const uint8_t* sec, size_t len, TsDemux* d) {
    if (len < 12 || sec[0] != 0x00) return;  // table_id：PAT
    const size_t slen = static_cast<size_t>(((sec[1] & 0x0F) << 8) | sec[2]);
    size_t end = 3 + slen;
    if (end > len) end = len;
    for (size_t i = 8; end >= 12 && i + 4 <= end - 4; i += 4) {
        const uint16_t prog = static_cast<uint16_t>((sec[i] << 8) | sec[i + 1]);
        const uint16_t pid = static_cast<uint16_t>(((sec[i + 2] & 0x1F) << 8) | sec[i + 3]);
        if (prog != 0 && pid != 0x1FFF) {
            d->pmt_pid = pid;
            return;
        }
    }
}

void TsParsePmt(const uint8_t* sec, size_t len, TsDemux* d) {
    if (len < 16 || sec[0] != 0x02) return;  // table_id：PMT
    const size_t slen = static_cast<size_t>(((sec[1] & 0x0F) << 8) | sec[2]);
    size_t end = 3 + slen;
    if (end > len) end = len;
    size_t i = 12;  // 表头 3 + 节目号 2 + 版本 1 + 段号 1 + 末段号 1 + PCR 2 + 节目信息长 2
    while (end >= 17 && i + 5 <= end - 4) {
        const uint8_t stype = sec[i];
        const uint16_t epid = static_cast<uint16_t>(((sec[i + 1] & 0x1F) << 8) | sec[i + 2]);
        const size_t esl = static_cast<size_t>(((sec[i + 3] & 0x0F) << 8) | sec[i + 4]);
        if (stype == 0x0F || stype == 0x11) {  // AAC (ADTS / LATM)
            d->audio_pid = epid;
            d->audio_type = ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
            d->type_known = true;
            return;
        }
        if (stype == 0x03 || stype == 0x04) {  // MPEG-1/2 Audio
            d->audio_pid = epid;
            d->audio_type = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
            d->type_known = true;
            return;
        }
        i += 5 + esl;
    }
}

void TsHandlePacket(PlayCtx& ctx, const uint8_t* pkt) {
    ++ctx.dbg_pkt;
    const uint16_t pid = static_cast<uint16_t>(((pkt[1] & 0x1F) << 8) | pkt[2]);
    const bool pusi = (pkt[1] & 0x40) != 0;
    const uint8_t afc = static_cast<uint8_t>((pkt[3] >> 4) & 0x3);
    size_t off = 4;
    if (afc & 0x2) {
        if (off >= kTsPacketSize) return;
        off += 1 + pkt[4];
    }
    if (!(afc & 0x1) || off >= kTsPacketSize) return;  // 无负载
    const uint8_t* payload = pkt + off;
    const size_t plen = kTsPacketSize - off;

    if (pid == 0x0000) {
        if (!pusi || plen < 9) return;
        const size_t skip = static_cast<size_t>(payload[0]) + 1;  // pointer_field
        if (skip + 8 < plen) TsParsePat(payload + skip, plen - skip, &ctx.ts);
        return;
    }
    if (pid == ctx.ts.pmt_pid) {
        if (!pusi || plen < 9) return;
        const size_t skip = static_cast<size_t>(payload[0]) + 1;
        if (skip + 8 < plen) TsParsePmt(payload + skip, plen - skip, &ctx.ts);
        return;
    }
    if (pid != ctx.ts.audio_pid) return;

    if (pusi) {
        if (plen < 9 || payload[0] != 0 || payload[1] != 0 || payload[2] != 1) return;
        const size_t hdr = 9 + static_cast<size_t>(payload[8]);
        if (hdr > plen) return;
        ctx.ts.es.insert(ctx.ts.es.end(), payload + hdr, payload + plen);
    } else {
        ctx.ts.es.insert(ctx.ts.es.end(), payload, payload + plen);
    }
}

// 从 ES 里切出完整 ADTS 帧（切不齐的留到下一块），再交给解码器
bool TsFlushFrames(PlayCtx& ctx) {
    auto& es = ctx.ts.es;
    if (es.empty()) return true;
    const bool adts = (ctx.ts.audio_type == ESP_AUDIO_SIMPLE_DEC_TYPE_AAC);
    size_t pos = 0;
    size_t batch = 0;
    size_t batch_start = 0;
    if (adts) {
        while (pos + 7 <= es.size()) {
            if (es[pos] != 0xFF || (es[pos + 1] & 0xF0) != 0xF0) {
                ++pos;
                continue;
            }
            const size_t flen = static_cast<size_t>(((es[pos + 3] & 0x3) << 11) |
                                                   (es[pos + 4] << 3) |
                                                   ((es[pos + 5] >> 5) & 0x7));
            if (flen < 7) {
                ++pos;
                continue;
            }
            if (pos + flen > es.size()) break;  // 半帧，等下一块
            if (batch == 0) batch_start = pos;
            batch += flen;
            pos += flen;
        }
    } else {
        batch_start = 0;
        batch = es.size();  // MP3 是连续码流，整块喂即可
        pos = es.size();
    }
    bool ok = true;
    static uint32_t last_dbg = 0;
    const uint32_t now = static_cast<uint32_t>(esp_log_timestamp());
    if (now - last_dbg > 2000) {
        last_dbg = now;
        ESP_LOGW(kTag, "tsdbg pkt=%u es=%u batch=%u type=%d pid=%u pmt=%u",
                 static_cast<unsigned>(ctx.dbg_pkt), static_cast<unsigned>(es.size()),
                 static_cast<unsigned>(batch), static_cast<int>(ctx.ts.audio_type),
                 static_cast<unsigned>(ctx.ts.audio_pid), static_cast<unsigned>(ctx.ts.pmt_pid));
    }
    if (batch > 0) {
        ok = FeedDecoder(ctx, es.data() + batch_start, batch, false);
    }
    if (pos > 0) es.erase(es.begin(), es.begin() + static_cast<ptrdiff_t>(pos));
    if (es.size() > 48 * 1024) es.clear();  // 异常数据保护，避免撑爆内存
    return ok;
}

bool PlaySegment(PlayCtx& ctx, const char* url) {
    StreamConn conn;
    if (!conn.Open(url)) return false;
    bool ok = false;
    bool first = true;
    int stall = 0;
    // TS 解析器只吃完整 188 字节包，而 HTTP 一次读到多少字节是随机的。
    // 不做对齐直接喂，包头会错位成垃圾数据，解码器就报
    // “AAC only support 1-2 channel / Failed to decode aac frame”。
    std::vector<uint8_t> carry;
    std::vector<uint8_t> work;
    carry.reserve(kTsPacketSize * 2);
    work.reserve(ctx.io_cap + kTsPacketSize);
    bool ts_aligned = false;
    bool synced = false;
    while (!g_stop.load()) {
        const int got = conn.Read(ctx.io_buf, static_cast<int>(ctx.io_cap));
        if (got > 0) {
            stall = 0;
            const uint8_t* data = ctx.io_buf;
            size_t len = static_cast<size_t>(got);
            if (first) {
                first = false;
                auto type = DetectType(data, len, url, conn.ctype);
                if (type == ESP_AUDIO_SIMPLE_DEC_TYPE_NONE) type = ESP_AUDIO_SIMPLE_DEC_TYPE_TS;
                ts_aligned = (type == ESP_AUDIO_SIMPLE_DEC_TYPE_TS);
                if (ts_aligned) {
                    // TS 走自解复用：等 PMT 解析出音频编码类型后再开解码器
                    ctx.ts.es.clear();
                } else if (!EnsureDecoder(ctx, type)) {
                    return false;
                }
                if (GetStatus().state != MediaState::kPlaying) SetState(MediaState::kBuffering);
            }
            if (ts_aligned) {
                size_t start = 0;
                if (!synced) {
                    while (start < len && data[start] != 0x47) ++start;
                    if (start == len) continue;  // 整块都没有同步字节，换下一块
                    synced = true;
                }
                work.clear();
                work.insert(work.end(), carry.begin(), carry.end());
                work.insert(work.end(), data + start, data + len);
                const size_t feed = (work.size() / kTsPacketSize) * kTsPacketSize;
                for (size_t p = 0; p + kTsPacketSize <= feed; p += kTsPacketSize) {
                    TsHandlePacket(ctx, work.data() + p);
                }
                carry.assign(work.begin() + static_cast<ptrdiff_t>(feed), work.end());
                if (carry.size() > kTsPacketSize * 2) carry.clear();  // 异常数据保护
                if (!ctx.ts.type_known) {
                    // PMT 还没到：先攒 ES，避免开错解码器
                    if (ctx.ts.es.size() > 48 * 1024) ctx.ts.es.clear();
                    continue;
                }
                if (ctx.dec_type != ctx.ts.audio_type && !EnsureDecoder(ctx, ctx.ts.audio_type)) {
                    return false;
                }
                if (!TsFlushFrames(ctx)) return false;
                ok = true;
            } else {
                if (!FeedDecoder(ctx, data, len, false)) return false;
                ok = true;
            }
        } else if (got == 0) {
            if (++stall > 400) break;
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            break;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// HLS 分片预取缓存
// 原来“取一片 → 边下边解码 → 取一片”在分片边界必然停 0.3~1.5 s（联网+重解析），
// 听起来就是每 10 秒卡一下。改成两个角色：
//   预取任务：只负责联网，把整片下到 PSRAM（保持 2 片 ≈ 20 s 提前量）
//   播放任务：只从内存读片、解码、写 I2S，完全不联网
// 两任务永远只有预取任务在联网，所以只需要一个 TLS 会话，内存不会爆。
// ---------------------------------------------------------------------------
constexpr size_t kSegCap = 320 * 1024;  // 单片上限：10 s AAC 约 160 KB
constexpr int kSegSlots = 3;            // 槽位数（最多缓存 3 片 ≈ 30 s）
constexpr int kSegPrefetch = 2;         // 保持提前量
constexpr size_t kSegStack = 8192;

struct HlsCache {
    uint8_t* data[kSegSlots] = {nullptr, nullptr, nullptr};
    size_t len[kSegSlots] = {0, 0, 0};
    bool busy[kSegSlots] = {false, false, false};  // 预取占用 / 正在播放
    std::deque<int> ready;                         // 待播槽位（按下载顺序）
    std::mutex m;
    std::string playlist_url;
    std::string media_url;
    std::string last_queued;
    bool endlist = false;
    bool eof = false;  // 点播列表已全部入队

    bool Alloc() {
        for (int i = 0; i < kSegSlots; ++i) {
            if (!data[i]) data[i] = static_cast<uint8_t*>(AllocPsram(kSegCap));
            if (!data[i]) return false;
        }
        return true;
    }
    void Free() {
        std::lock_guard<std::mutex> lk(m);
        for (int i = 0; i < kSegSlots; ++i) {
            if (data[i]) {
                heap_caps_free(data[i]);
                data[i] = nullptr;
            }
            len[i] = 0;
            busy[i] = false;
        }
        ready.clear();
    }
    void Reset(const char* url) {
        std::lock_guard<std::mutex> lk(m);
        ready.clear();
        for (int i = 0; i < kSegSlots; ++i) {
            len[i] = 0;
            busy[i] = false;
        }
        playlist_url = url ? url : "";
        media_url.clear();
        last_queued.clear();
        endlist = false;
        eof = false;
    }
    int FreeSlot() {  // 调用方持锁
        for (int i = 0; i < kSegSlots; ++i) {
            if (len[i] == 0 && !busy[i]) return i;
        }
        return -1;
    }
};

HlsCache g_hls;
std::atomic<uint32_t> g_hls_gen{0};      // 每次开播 +1，预取任务据此丢弃旧状态
std::atomic<bool> g_hls_task_run{false};
TaskHandle_t g_hls_task = nullptr;

size_t DownloadSegment(const char* url, uint8_t* dst, size_t cap) {
    StreamConn conn;
    if (!conn.Open(url)) return 0;
    size_t total = 0;
    int idle = 0;
    while (!g_stop.load()) {
        if (total + 256 >= cap) break;
        const size_t room = cap - total - 1;
        const int want = static_cast<int>(room < 4096 ? room : 4096);
        const int n = conn.Read(dst + total, want);
        if (n > 0) {
            total += static_cast<size_t>(n);
            idle = 0;
            continue;
        }
        if (n == 0) {
            if (++idle > 250) break;  // 5 s 没数据，放弃这一片
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        break;  // -1：结束/出错
    }
    return total;
}

void HlsPrefetchTask(void*) {
    char* body = static_cast<char*>(AllocPsram(kPlaylistCap));
    if (!body) {
        ESP_LOGE(kTag, "hls prefetch: no playlist buffer");
        g_hls_task_run.store(false);
        vTaskDelete(nullptr);
        return;
    }
    uint32_t my_gen = 0;
    std::string last;
    for (;;) {
        if (g_stop.load()) {
            vTaskDelay(pdMS_TO_TICKS(150));
            if (!g_hls_task_run.load()) break;
            continue;
        }
        const uint32_t gen = g_hls_gen.load();
        if (gen != my_gen) {
            my_gen = gen;
            last.clear();
        }
        std::string pl;
        bool full = false;
        bool eof = false;
        {
            std::lock_guard<std::mutex> lk(g_hls.m);
            pl = g_hls.media_url.empty() ? g_hls.playlist_url : g_hls.media_url;
            full = static_cast<int>(g_hls.ready.size()) >= kSegPrefetch;
            eof = g_hls.eof;
        }
        if (pl.empty() || full || eof) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        size_t n = 0;
        if (!HttpGetText(pl.c_str(), body, kPlaylistCap, &n, 6000)) {
            vTaskDelay(pdMS_TO_TICKS(800));
            continue;
        }
        std::vector<std::string> uris;
        bool master = false;
        bool endlist = false;
        ParsePlaylist(body, pl, &uris, &master, &endlist);
        if (master && !uris.empty()) {
            std::lock_guard<std::mutex> lk(g_hls.m);
            g_hls.media_url = uris[0];
            continue;
        }
        if (uris.empty()) {
            vTaskDelay(pdMS_TO_TICKS(600));
            continue;
        }

        // 找“已入队最后一支”的下一条；首次入队从最新一片开始（直播跟播）
        std::string next_url;
        if (last.empty()) {
            next_url = uris.back();
        } else {
            int found = -1;
            for (int i = 0; i < static_cast<int>(uris.size()); ++i) {
                if (uris[i] == last) {
                    found = i;
                    break;
                }
            }
            if (found < 0) {
                next_url = uris.back();  // 列表已滚动掉旧片：直接接最新
            } else if (found + 1 < static_cast<int>(uris.size())) {
                next_url = uris[static_cast<size_t>(found) + 1];
            } else {
                vTaskDelay(pdMS_TO_TICKS(400));  // 下一片还没生成，等直播推进
                continue;
            }
        }

        int slot = -1;
        {
            std::lock_guard<std::mutex> lk(g_hls.m);
            slot = g_hls.FreeSlot();
            if (slot >= 0) g_hls.busy[slot] = true;
        }
        if (slot < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        const size_t got = DownloadSegment(next_url.c_str(), g_hls.data[slot], kSegCap);
        {
            std::lock_guard<std::mutex> lk(g_hls.m);
            if (got > 0) {
                g_hls.len[slot] = got;
                g_hls.busy[slot] = false;
                g_hls.ready.push_back(slot);
                g_hls.last_queued = next_url;
                if (endlist) g_hls.eof = true;
            } else {
                g_hls.len[slot] = 0;
                g_hls.busy[slot] = false;
            }
        }
        if (got == 0) {
            ESP_LOGW(kTag, "hls segment download failed: %.90s", next_url.c_str());
            vTaskDelay(pdMS_TO_TICKS(600));
            continue;
        }
        last = next_url;
        ESP_LOGI(kTag, "hls segment queued: %u B (%.60s)", static_cast<unsigned>(got),
                 next_url.c_str());
    }
    heap_caps_free(body);
    g_hls_task_run.store(false);
    vTaskDelete(nullptr);
}

void EnsurePrefetchTask() {
    if (g_hls_task) return;
    g_hls_task_run.store(true);
    if (xTaskCreatePinnedToCore(HlsPrefetchTask, "hls_pref", kSegStack, nullptr, 4, &g_hls_task,
                                0) != pdPASS) {
        ESP_LOGE(kTag, "hls prefetch task create failed");
        g_hls_task = nullptr;
        g_hls_task_run.store(false);
    }
}

// 一整片 TS 数据（已在内存里）→ 自解复用 → AAC/MP3 解码 → I2S
bool PlaySegBuffer(PlayCtx& ctx, const uint8_t* data, size_t len) {
    if (!data || len < 2) return true;
    size_t start = 0;
    while (start + 2 * kTsPacketSize <= len && data[start] != 0x47) ++start;
    const bool looks_ts =
        (start + 2 * kTsPacketSize <= len) && data[start] == 0x47 && data[start + kTsPacketSize] == 0x47;
    if (!looks_ts) {  // 少数电台的分片是纯 ADTS/MP3，按直连处理
        const auto type = DetectType(data, len, "", "");
        if (type == ESP_AUDIO_SIMPLE_DEC_TYPE_NONE) return true;
        if (ctx.dec_type != type && !EnsureDecoder(ctx, type)) return false;
        return FeedDecoder(ctx, data, len, false);
    }
    for (size_t p = start; p + kTsPacketSize <= len; p += kTsPacketSize) {
        TsHandlePacket(ctx, data + p);
    }
    if (!ctx.ts.type_known) return true;  // 本片没带 PAT/PMT，等下一片
    if (ctx.dec_type != ctx.ts.audio_type && !EnsureDecoder(ctx, ctx.ts.audio_type)) return false;
    return TsFlushFrames(ctx);
}

bool PlayHls(PlayCtx& ctx, const char* url) {
    g_hls.Reset(url);
    if (!g_hls.Alloc()) {
        ESP_LOGW(kTag, "hls cache alloc failed");
        return false;
    }
    g_hls_gen.fetch_add(1);
    EnsurePrefetchTask();
    if (!g_hls_task) return false;

    SetState(MediaState::kBuffering);
    bool ok = false;
    bool got_any = false;
    int64_t first_ms = esp_timer_get_time() / 1000;
    int64_t last_ms = first_ms;
    for (;;) {
        if (g_stop.load()) break;
        int slot = -1;
        {
            std::lock_guard<std::mutex> lk(g_hls.m);
            if (!g_hls.ready.empty()) {
                slot = g_hls.ready.front();
                g_hls.ready.pop_front();
                g_hls.busy[slot] = true;
            }
        }
        const int64_t now = esp_timer_get_time() / 1000;
        if (slot < 0) {
            // 首片 25 s 还不到 / 播起来后断流 15 s，都判失败交给上层重连
            if (!got_any && now - first_ms > 25000) {
                ESP_LOGW(kTag, "hls first segment timeout");
                break;
            }
            if (got_any && now - last_ms > 15000) {
                ESP_LOGW(kTag, "hls underrun timeout");
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        size_t len = 0;
        const uint8_t* buf = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_hls.m);
            len = g_hls.len[slot];
            buf = g_hls.data[slot];
        }
        bool seg_ok = true;
        if (len > 0 && buf && !PlaySegBuffer(ctx, buf, len)) seg_ok = false;
        {
            std::lock_guard<std::mutex> lk(g_hls.m);
            g_hls.len[slot] = 0;  // 还槽
            g_hls.busy[slot] = false;
        }
        if (!seg_ok) {
            if (g_stop.load()) break;
            ESP_LOGW(kTag, "hls segment decode failed");
            break;
        }
        got_any = true;
        ok = true;
        last_ms = esp_timer_get_time() / 1000;
    }
    // 预取任务保持常驻：停止时它自己看到 g_stop 就睡，下次开播继续复用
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
        // 直播流会断（CDN 掉线、切网、列表空窗）：只要用户没按停止，就自动重连续播，
        // 不要因为一次超时就“自己停了”。
        constexpr int kMaxReconnect = 6;
        for (int attempt = 0;; ++attempt) {
            ok = hls ? PlayHls(ctx, url.c_str()) : PlayDirect(ctx, url.c_str());
            if (g_stop.load() || g_force_error.load()) break;
            if (attempt >= kMaxReconnect) break;
            ESP_LOGW(kTag, "playback interrupted, reconnecting (%d/%d)", attempt + 1, kMaxReconnect);
            SetState(MediaState::kConnecting);
            // 重连前清掉解码器/复用状态，避免把旧流的残包头当成新流
            if (ctx.dec) {
                esp_audio_simple_dec_close(ctx.dec);
                ctx.dec = nullptr;
                ctx.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_NONE;
            }
            ctx.ts = TsDemux();
            ctx.wrote_audio = false;
            vTaskDelay(pdMS_TO_TICKS(1200 + attempt * 800));
        }
    } else {
        ESP_LOGW(kTag, "media buffers unavailable (codec=%p io=%p out=%p)",
                 ctx.codec, ctx.io_buf, ctx.out_buf);
    }

    ClearVisual();
    if (g_force_error.exchange(false)) {
        SetState(MediaState::kError);
    } else if (g_stop.load()) {
        SetState(MediaState::kStopped);
    } else if (!ok) {
        SetState(MediaState::kError);
    } else {
        SetState(MediaState::kStopped);
    }
    CleanupContext(ctx);
    ReleaseOutput();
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
    g_state_ms.store(esp_timer_get_time() / 1000);

    g_stop.store(false);
    g_running.store(true);
    g_force_error.store(false);
    AcquireOutput();

    // 栈必须放在内部 RAM：Flash/NVS 写入时会关闭 cache 并校验栈指针，
    // 若栈在 PSRAM 会触发 esp_task_stack_is_sane_cache_disabled() 断言。
    BaseType_t rc = xTaskCreatePinnedToCore(MediaTask, "cyber_media", kTaskStack, nullptr, 4,
                                            nullptr, 1);
    g_task_caps = false;
    if (rc != pdPASS) {
        g_running.store(false);
        ReleaseOutput();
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

// 由 TankController 的调度循环周期调用：卡在 connecting/buffering 超过 kStuckTimeoutMs
// 就判失败并把任务踢出来，避免屏幕永远停在 LOADING 且用户无从恢复。
void MediaPlayer::Tick() {
    if (!g_running.load()) return;
    if (g_stop.load()) return;
    const MediaState st = GetStatus().state;
    // 小智的音频电源定时器可能在我们播放途中把输出关掉（它按自己的时间戳判断），
    // 播放中持续确认输出使能，被打断就立刻补开，避免“有状态没声音”。
    if (st == MediaState::kPlaying) {
        AcquireOutput();
        return;
    }
    if (st != MediaState::kConnecting && st != MediaState::kBuffering) return;
    const int64_t now = esp_timer_get_time() / 1000;
    if (now - g_state_ms.load() < kStuckTimeoutMs) return;
    ESP_LOGW(kTag, "media stuck in %s for %lld ms, aborting", StateName(st),
             static_cast<long long>(now - g_state_ms.load()));
    g_force_error.store(true);
    g_stop.store(true);
    SetState(MediaState::kError);
}

MediaStatus MediaPlayer::Status() const {
    return GetStatus();
}

}  // namespace cyber
