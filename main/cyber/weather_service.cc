#include "cyber/weather_service.h"

#include <wifi_manager.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <ctime>

#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/task.h>
#include <nvs.h>

namespace cyber {

namespace {

constexpr const char* kTag = "CyberWx";
constexpr const char* kNvsNs = "tank_cfg";
constexpr size_t kRespCap = 6144;
constexpr uint32_t kWeatherRefreshMs = 15UL * 60UL * 1000UL;
constexpr uint32_t kRetryGuardMs = 60UL * 1000UL;
// 首次开机（NVS 里没有历史位置）时使用的默认城市：本机常驻江苏丹阳，
// 直接用本地城市出天气，避免运营商 IP 库把丹阳判成“南京”。
constexpr const char* kDefaultCity = "丹阳";
constexpr const char* kDefaultCityEn = "DANYANG";
constexpr float kDefaultLat = 32.0000f;  // 丹阳市中心
constexpr float kDefaultLon = 119.6000f;
// 位置缓存版本：改动定位策略时递增，旧缓存自动作废重新定位
constexpr uint8_t kLocVer = 2;

struct ProvinceMap {
    const char* zh;
    const char* en;
    float lat;  // 省会坐标：IP 库缺少经纬度时作为兜底
    float lon;
};

const ProvinceMap kProvinces[] = {
    {"北京", "BEIJING", 39.9042f, 116.4074f},
    {"天津", "TIANJIN", 39.0842f, 117.2010f},
    {"上海", "SHANGHAI", 31.2304f, 121.4737f},
    {"重庆", "CHONGQING", 29.5630f, 106.5516f},
    {"河北", "HEBEI", 38.0428f, 114.5149f},
    {"山西", "SHANXI", 37.8706f, 112.5489f},
    {"辽宁", "LIAONING", 41.8057f, 123.4315f},
    {"吉林", "JILIN", 43.8868f, 125.3245f},
    {"黑龙江", "HEILONGJIANG", 45.8038f, 126.5349f},
    {"江苏", "JIANGSU", 32.0603f, 118.7969f},
    {"浙江", "ZHEJIANG", 30.2741f, 120.1551f},
    {"安徽", "ANHUI", 31.8206f, 117.2272f},
    {"福建", "FUJIAN", 26.0745f, 119.2965f},
    {"江西", "JIANGXI", 28.6820f, 115.8579f},
    {"山东", "SHANDONG", 36.6512f, 117.1201f},
    {"河南", "HENAN", 34.7466f, 113.6254f},
    {"湖北", "HUBEI", 30.5928f, 114.3055f},
    {"湖南", "HUNAN", 28.2282f, 112.9388f},
    {"广东", "GUANGDONG", 23.1291f, 113.2644f},
    {"海南", "HAINAN", 20.0440f, 110.1999f},
    {"四川", "SICHUAN", 30.5728f, 104.0668f},
    {"贵州", "GUIZHOU", 26.6470f, 106.6302f},
    {"云南", "YUNNAN", 25.0389f, 102.7183f},
    {"陕西", "SHAANXI", 34.3416f, 108.9398f},
    {"甘肃", "GANSU", 36.0611f, 103.8343f},
    {"青海", "QINGHAI", 36.6171f, 101.7782f},
    {"台湾", "TAIWAN", 25.0330f, 121.5654f},
    {"内蒙古", "INNER MONGOLIA", 40.8424f, 111.7490f},
    {"广西", "GUANGXI", 22.8170f, 108.3665f},
    {"西藏", "TIBET", 29.6520f, 91.1721f},
    {"宁夏", "NINGXIA", 38.4872f, 106.2309f},
    {"新疆", "XINJIANG", 43.8256f, 87.6168f},
    {"香港", "HONG KONG", 22.3193f, 114.1694f},
    {"澳门", "MACAU", 22.1987f, 113.5439f},
};

const ProvinceMap* FindProvince(const char* region) {
    if (!region || !region[0]) return nullptr;
    for (const auto& p : kProvinces) {
        if (strstr(region, p.zh) != nullptr) return &p;
    }
    for (const auto& p : kProvinces) {
        if (strcasestr(region, p.en) != nullptr) return &p;
    }
    return nullptr;
}

const char* ProvinceLabelFromRegion(const char* region) {
    const ProvinceMap* p = FindProvince(region);
    return p ? p->en : "CHINA";
}

const char* SkipWs(const char* p) {
    while (p && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
    return p;
}

// key 需带双引号，例如 "\"latitude\""；返回冒号后第一个非空白字符
const char* FindKey(const char* begin, const char* end, const char* key) {
    if (!begin || !key) return nullptr;
    const size_t klen = strlen(key);
    for (const char* p = begin; *p; ++p) {
        if (end && p >= end) break;
        if (*p == '"' && (!end || p + klen <= end) && strncmp(p, key, klen) == 0) {
            const char* q = SkipWs(p + klen);
            if (*q == ':') return SkipWs(q + 1);
        }
    }
    return nullptr;
}

// 从 open_brace 开始找到匹配的右花括号之后的位置（跳过字符串内的括号）
const char* ObjectEnd(const char* open_brace, const char* limit) {
    if (!open_brace || *open_brace != '{') return nullptr;
    int depth = 0;
    bool in_str = false;
    for (const char* p = open_brace; *p; ++p) {
        if (limit && p >= limit) break;
        const char c = *p;
        if (in_str) {
            if (c == '\\' && p[1]) {
                ++p;
            } else if (c == '"') {
                in_str = false;
            }
        } else if (c == '"') {
            in_str = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            if (--depth == 0) return p + 1;
        }
    }
    return nullptr;
}

const char* FindObject(const char* json, const char* end, const char* key, const char** out_end) {
    const char* v = FindKey(json, end, key);
    if (!v || *v != '{') return nullptr;
    const char* e = ObjectEnd(v, end);
    if (!e) return nullptr;
    if (out_end) *out_end = e;
    return v;
}

bool JsonGetString(const char* begin, const char* end, const char* key, char* out, size_t out_cap) {
    const char* v = FindKey(begin, end, key);
    if (!v || *v != '"') return false;
    ++v;
    size_t o = 0;
    while (*v && *v != '"' && (!end || v < end)) {
        char c = 0;
        if (*v == '\\' && v[1]) {
            const char esc = v[1];
            v += 2;
            switch (esc) {
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'u': {
                    unsigned cp = 0;
                    bool ok = true;
                    for (int i = 0; i < 4; ++i) {
                        const char h = v[i];
                        if (!h) { ok = false; break; }
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                        else { ok = false; break; }
                    }
                    if (!ok) return false;
                    v += 4;
                    // 跳过代理对低半部
                    if (cp >= 0xD800 && cp <= 0xDBFF && v[0] == '\\' && v[1] == 'u') {
                        unsigned lo = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = v[2 + i];
                            lo <<= 4;
                            if (h >= '0' && h <= '9') lo |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') lo |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') lo |= static_cast<unsigned>(h - 'A' + 10);
                        }
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            v += 6;
                        }
                    }
                    if (cp < 0x80) {
                        c = static_cast<char>(cp);
                    } else if (cp < 0x800) {
                        if (o + 2 >= out_cap) break;
                        out[o++] = static_cast<char>(0xC0 | (cp >> 6));
                        c = static_cast<char>(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000) {
                        if (o + 3 >= out_cap) break;
                        out[o++] = static_cast<char>(0xE0 | (cp >> 12));
                        out[o++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        c = static_cast<char>(0x80 | (cp & 0x3F));
                    } else {
                        if (o + 4 >= out_cap) break;
                        out[o++] = static_cast<char>(0xF0 | (cp >> 18));
                        out[o++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                        out[o++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        c = static_cast<char>(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default: c = esc; break;
            }
        } else {
            c = *v++;
        }
        if (o + 1 < out_cap) out[o++] = c;
    }
    if (out_cap) out[o] = 0;
    return true;
}

bool JsonGetNumber(const char* begin, const char* end, const char* key, float* out) {
    const char* v = FindKey(begin, end, key);
    if (!v) return false;
    if (*v == '[') v = SkipWs(v + 1);
    char* endp = nullptr;
    const float f = strtof(v, &endp);
    if (endp == v) return false;
    *out = f;
    return true;
}

bool JsonGetBool(const char* begin, const char* end, const char* key, bool* out) {
    const char* v = FindKey(begin, end, key);
    if (!v) return false;
    if (strncmp(v, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (strncmp(v, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

struct HttpCtx {
    char* buf = nullptr;
    size_t cap = 0;
    size_t len = 0;
};

esp_err_t HttpEventHandler(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        auto* ctx = static_cast<HttpCtx*>(evt->user_data);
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

bool TimeValidForTls() {
    return time(nullptr) > 1735689600;  // 2025-01-01 之后才认为 SNTP 已对时
}

bool HttpGetText(const char* url, char* out, size_t cap, size_t* out_len,
                 uint32_t timeout_ms = 8000) {
    if (!out || cap < 2) return false;
    out[0] = 0;
    if (out_len) *out_len = 0;

    HttpCtx ctx;
    ctx.buf = out;
    ctx.cap = cap;

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = static_cast<int>(timeout_ms);
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 1024;
    cfg.event_handler = HttpEventHandler;
    cfg.user_data = &ctx;
    // 已对时后用证书包校验证书；未对时（证书有效期校验会失败）退化为不校验证书
    cfg.crt_bundle_attach = TimeValidForTls() ? esp_crt_bundle_attach : nullptr;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;
    const esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "HTTP GET failed: %s (%s)", esp_err_to_name(err), url);
        return false;
    }
    if (status != 200) {
        ESP_LOGW(kTag, "HTTP GET status=%d (%s)", status, url);
        return false;
    }
    if (out_len) *out_len = ctx.len;
    return ctx.len > 0;
}

struct GeoResult {
    float lat = 0.0f;
    float lon = 0.0f;
    char region[64] = {0};
    char city[48] = {0};
    char district[48] = {0};  // 国内库能给到区县级（如“丹阳市”），用于纠正到实际所在地
    char ip[40] = {0};        // 本次探测到的公网 IP，供下一步择优细化
};

bool GeoCoordsValid(float lat, float lon) {
    if (lat < -90.0f || lat > 90.0f || lon < -180.0f || lon > 180.0f) return false;
    return !(lat == 0.0f && lon == 0.0f);
}

void PickGeoRegion(const char* buf, const char* end, GeoResult* out) {
    if (!JsonGetString(buf, end, "\"region\"", out->region, sizeof(out->region)) ||
        out->region[0] == 0) {
        if (!JsonGetString(buf, end, "\"regionName\"", out->region, sizeof(out->region)) ||
            out->region[0] == 0) {
            if (!JsonGetString(buf, end, "\"city\"", out->region, sizeof(out->region)) ||
                out->region[0] == 0) {
                JsonGetString(buf, end, "\"country\"", out->region, sizeof(out->region));
            }
        }
    }
}

// ip-api.com: {"status":"success","country":"中国","regionName":"江苏","city":"...","lat":..,"lon":..}
bool ParseGeoIpApi(const char* buf, size_t len, GeoResult* out) {
    const char* end = buf + len;
    char status[16] = {0};
    if (!JsonGetString(buf, end, "\"status\"", status, sizeof(status)) ||
        strcmp(status, "success") != 0) {
        return false;
    }
    JsonGetNumber(buf, end, "\"lat\"", &out->lat);
    JsonGetNumber(buf, end, "\"lon\"", &out->lon);
    JsonGetString(buf, end, "\"city\"", out->city, sizeof(out->city));
    PickGeoRegion(buf, end, out);
    return out->region[0] != 0;
}

// ipwho.is: {"success":true,"country":"中国","region":"江苏省","city":"...","latitude":..,"longitude":..}
bool ParseGeoIpWho(const char* buf, size_t len, GeoResult* out) {
    const char* end = buf + len;
    bool success = false;
    if (!JsonGetBool(buf, end, "\"success\"", &success) || !success) return false;
    JsonGetNumber(buf, end, "\"latitude\"", &out->lat);
    JsonGetNumber(buf, end, "\"longitude\"", &out->lon);
    JsonGetString(buf, end, "\"city\"", out->city, sizeof(out->city));
    PickGeoRegion(buf, end, out);
    return out->region[0] != 0;
}

// ipinfo.io: {"region":"Jiangsu","city":"...","loc":"32.06,118.77",...}
bool ParseGeoIpInfo(const char* buf, size_t len, GeoResult* out) {
    const char* end = buf + len;
    char loc[48] = {0};
    if (JsonGetString(buf, end, "\"loc\"", loc, sizeof(loc))) {
        float lat = 0.0f, lon = 0.0f;
        if (sscanf(loc, "%f,%f", &lat, &lon) == 2) {
            out->lat = lat;
            out->lon = lon;
        }
    }
    JsonGetString(buf, end, "\"city\"", out->city, sizeof(out->city));
    PickGeoRegion(buf, end, out);
    return out->region[0] != 0;
}

// api.vore.top: {"ipdata":{"info1":"江苏省","info2":"镇江市","info3":"丹阳市"},"ipinfo":{"lng":"119.58","lat":"31.99"}}
// 该站点已长期不可用（返回 4xx/连接失败），保留解析器仅作历史参考，主管道不再调用。
[[maybe_unused]] bool ParseGeoVore(const char* buf, size_t len, GeoResult* out) {
    const char* end = buf + len;
    char lng[24] = {0};
    char lat[24] = {0};
    if (JsonGetString(buf, end, "\"info1\"", out->region, sizeof(out->region))) {
        JsonGetString(buf, end, "\"info2\"", out->city, sizeof(out->city));
        JsonGetString(buf, end, "\"info3\"", out->district, sizeof(out->district));
    }
    if (JsonGetString(buf, end, "\"lng\"", lng, sizeof(lng)) &&
        JsonGetString(buf, end, "\"lat\"", lat, sizeof(lat))) {
        out->lat = strtof(lat, nullptr);
        out->lon = strtof(lng, nullptr);
    }
    return out->region[0] != 0;
}

// qifu-api.baidubce.com: {"data":{"province":"江苏省","city":"镇江市","district":"丹阳市","location":"119.58,31.99"}}
// 接口路径已失效（404），改为 ipip.net + 百度 open data，解析器保留备用。
[[maybe_unused]] bool ParseGeoBaiduQifu(const char* buf, size_t len, GeoResult* out) {
    const char* end = buf + len;
    char loc[40] = {0};
    JsonGetString(buf, end, "\"province\"", out->region, sizeof(out->region));
    JsonGetString(buf, end, "\"city\"", out->city, sizeof(out->city));
    JsonGetString(buf, end, "\"district\"", out->district, sizeof(out->district));
    if (JsonGetString(buf, end, "\"location\"", loc, sizeof(loc))) {
        float lat = 0.0f, lon = 0.0f;
        if (sscanf(loc, "%f,%f", &lon, &lat) == 2) {  // 百度返回 "经度,纬度"
            out->lat = lat;
            out->lon = lon;
        }
    }
    return out->region[0] != 0 || out->city[0] != 0;
}

struct GeoProvider {
    const char* url;
    bool (*parse)(const char*, size_t, GeoResult*);
};

// 把“江苏省镇江市丹阳市”这类整串中文地名切成 省 / 市 / 区县
void SplitCnRegion(char* s, GeoResult* out) {
    char* sp = strchr(s, ' ');
    if (sp) *sp = 0;  // 空格后面多是运营商名（移动/联通），直接丢掉
    char* p = s;
    char* sh = strstr(p, "省");
    if (sh) {
        const size_t n = static_cast<size_t>(sh - p) + 3;  // “省”为 3 字节
        if (n < sizeof(out->region)) {
            memcpy(out->region, p, n);
            out->region[n] = 0;
        }
        p = sh + 3;
    }
    char* ci = strstr(p, "市");
    if (ci) {
        const size_t n = static_cast<size_t>(ci - p) + 3;
        if (n < sizeof(out->city)) {
            memcpy(out->city, p, n);
            out->city[n] = 0;
        }
        p = ci + 3;
    }
    if (*p) {
        char* dq = strpbrk(p, "区县");
        const size_t off = dq ? static_cast<size_t>(dq - p) : 0;
        if (dq && off + 3 < sizeof(out->district)) {
            const size_t n = off + 3;
            memcpy(out->district, p, n);
            out->district[n] = 0;
        } else if (!out->city[0]) {
            strlcpy(out->city, p, sizeof(out->city));
        }
    }
    if (!out->city[0] && out->region[0]) strlcpy(out->city, out->region, sizeof(out->city));
}

// myip.ipip.net: "当前 IP：183.211.189.157  来自于：中国 江苏 镇江  移动"
// 明文 HTTP，不依赖证书包/系统时间，且国内移动宽带也不会把它判到省会（正午开机即可用）
bool ParseGeoIpip(const char* buf, size_t len, GeoResult* out) {
    const char* end = buf + len;
    const char* p = strstr(buf, "IP");
    if (p) {
        p += 2;
        while (p < end && !(*p >= '0' && *p <= '9')) ++p;
        size_t n = 0;
        while (p < end && ((*p >= '0' && *p <= '9') || *p == '.') && n + 1 < sizeof(out->ip)) {
            out->ip[n++] = *p++;
        }
        out->ip[n] = 0;
    }

    const char* q = strstr(buf, "来自于");
    if (!q) return false;
    q += strlen("来自于");
    const unsigned char* u = reinterpret_cast<const unsigned char*>(q);
    const unsigned char* uend = reinterpret_cast<const unsigned char*>(end);
    // 跳过全角“：”等非汉字分隔符，落到第一个汉字（0xE4~0xE9 开头）
    while (u < uend && !(*u >= 0xE4 && *u <= 0xE9)) ++u;

    char tmp[128] = {0};
    size_t n = 0;
    for (const unsigned char* r = u; r < uend && *r && *r != '\n' && *r != '\r' &&
                                     n + 1 < sizeof(tmp); ++r) {
        tmp[n++] = static_cast<char>(*r);
    }
    tmp[n] = 0;

    char* tokens[6] = {nullptr};
    int cnt = 0;
    char* s = tmp;
    while (*s && cnt < 6) {
        while (*s == ' ' || *s == '\t') ++s;
        if (!*s) break;
        tokens[cnt++] = s;
        while (*s && *s != ' ' && *s != '\t') ++s;
        if (*s) *s++ = 0;
    }
    if (cnt < 2) return false;
    // tokens[0]=国家（中国），tokens[1]=省，tokens[2]=市，tokens[3]=运营商
    strlcpy(out->region, tokens[1], sizeof(out->region));
    if (cnt >= 3) strlcpy(out->city, tokens[2], sizeof(out->city));
    return out->region[0] != 0;
}

// opendata.baidu.com: {"status":"0","data":[{"location":"江苏省镇江市 移动",...}]}
bool ParseGeoBaiduOpendata(const char* buf, size_t len, GeoResult* out) {
    const char* end = buf + len;
    char loc[96] = {0};
    if (!JsonGetString(buf, end, "\"location\"", loc, sizeof(loc)) || !loc[0]) return false;
    SplitCnRegion(loc, out);
    return out->region[0] != 0 || out->city[0] != 0;
}

// 国内网络环境先走国内明文库（能分辨镇江/丹阳这种同省异市，避免被判到省会），
// 再依次退回境外库。
const GeoProvider kGeoProviders[] = {
    {"http://ip-api.com/json/?lang=zh-CN&fields=status,country,regionName,city,lat,lon",
     ParseGeoIpApi},
    {"http://ipwho.is/?lang=zh-CN", ParseGeoIpWho},
    {"https://ipwho.is/?lang=zh-CN", ParseGeoIpWho},
    {"https://ipinfo.io/json", ParseGeoIpInfo},
};

void ToUpperAscii(char* s) {
    for (char* p = s; *p; ++p) {
        if (*p >= 'a' && *p <= 'z') *p = static_cast<char>(*p - 'a' + 'A');
    }
}

// 用英文 locale 再查一次当前 IP 的英文城市名（供 240x240 时钟屏显示，如 ZHENJIANG）
bool FetchEnglishLabel(char* resp, size_t resp_cap, char* out, size_t out_cap) {
    static const char* kEnUrls[] = {
        "http://ip-api.com/json/?lang=en&fields=status,regionName,city",
        "http://ipwho.is/?lang=en",
    };
    for (int i = 0; i < 2; ++i) {
        size_t len = 0;
        if (!HttpGetText(kEnUrls[i], resp, resp_cap, &len, 5000)) continue;
        const char* end = resp + len;
        char city[48] = {0};
        if (i == 0) {
            char status[16] = {0};
            if (!JsonGetString(resp, end, "\"status\"", status, sizeof(status)) ||
                strcmp(status, "success") != 0) {
                continue;
            }
            if (!JsonGetString(resp, end, "\"city\"", city, sizeof(city)) || city[0] == 0) {
                JsonGetString(resp, end, "\"regionName\"", city, sizeof(city));
            }
        } else {
            bool ok = false;
            if (!JsonGetBool(resp, end, "\"success\"", &ok) || !ok) continue;
            if (!JsonGetString(resp, end, "\"city\"", city, sizeof(city)) || city[0] == 0) {
                JsonGetString(resp, end, "\"region\"", city, sizeof(city));
            }
        }
        char* suffix = strstr(city, " Sheng");
        if (suffix) *suffix = 0;
        suffix = strstr(city, " Shi");
        if (suffix) *suffix = 0;
        if (city[0] == 0) continue;
        ToUpperAscii(city);
        strlcpy(out, city, out_cap);
        return true;
    }
    return false;
}

struct CityPinyin {
    const char* zh;
    const char* en;
};

// 中文城市名 → 大写拼音（时钟屏 5x7 字体只能显示 ASCII）；未收录的城市回退到省份英文名
const CityPinyin kCityPinyin[] = {
    {"北京", "BEIJING"},
    {"上海", "SHANGHAI"},
    {"天津", "TIANJIN"},
    {"重庆", "CHONGQING"},
    {"广州", "GUANGZHOU"},
    {"深圳", "SHENZHEN"},
    {"珠海", "ZHUHAI"},
    {"佛山", "FOSHAN"},
    {"东莞", "DONGGUAN"},
    {"中山", "ZHONGSHAN"},
    {"惠州", "HUIZHOU"},
    {"汕头", "SHANTOU"},
    {"湛江", "ZHANJIANG"},
    {"江门", "JIANGMEN"},
    {"肇庆", "ZHAOQING"},
    {"茂名", "MAOMING"},
    {"揭阳", "JIEYANG"},
    {"梅州", "MEIZHOU"},
    {"杭州", "HANGZHOU"},
    {"宁波", "NINGBO"},
    {"温州", "WENZHOU"},
    {"嘉兴", "JIAXING"},
    {"湖州", "HUZHOU"},
    {"绍兴", "SHAOXING"},
    {"金华", "JINHUA"},
    {"台州", "TAIZHOU"},
    {"丽水", "LISHUI"},
    {"衢州", "QUZHOU"},
    {"舟山", "ZHOUSHAN"},
    {"义乌", "YIWU"},
    {"南京", "NANJING"},
    {"苏州", "SUZHOU"},
    {"无锡", "WUXI"},
    {"常州", "CHANGZHOU"},
    {"南通", "NANTONG"},
    {"徐州", "XUZHOU"},
    {"扬州", "YANGZHOU"},
    {"镇江", "ZHENJIANG"},
    // 江苏区县（镇江市域及周边），IP 库给到区县级时可显示准确拼音
    {"丹阳", "DANYANG"},
    {"扬中", "YANGZHONG"},
    {"句容", "JURONG"},
    {"金坛", "JINTAN"},
    {"溧阳", "LIYANG"},
    {"宜兴", "YIXING"},
    {"江阴", "JIANGYIN"},
    {"张家港", "ZHANGJIAGANG"},
    {"常熟", "CHANGSHU"},
    {"太仓", "TAICANG"},
    {"昆山", "KUNSHAN"},
    {"靖江", "JINGJIANG"},
    {"泰兴", "TAIXING"},
    {"兴化", "XINGHUA"},
    {"如皋", "RUGAO"},
    {"海门", "HAIMEN"},
    {"启东", "QIDONG"},
    {"邳州", "PIZHOU"},
    {"新沂", "XINYI"},
    {"东台", "DONGTAI"},
    {"高邮", "GAOYOU"},
    {"仪征", "YIZHENG"},
    {"泰州", "TAIZHOU"},
    {"盐城", "YANCHENG"},
    {"淮安", "HUAIAN"},
    {"连云港", "LIANYUNGANG"},
    {"宿迁", "SUQIAN"},
    {"合肥", "HEFEI"},
    {"芜湖", "WUHU"},
    {"黄山", "HUANGSHAN"},
    {"安庆", "ANQING"},
    {"阜阳", "FUYANG"},
    {"蚌埠", "BENGBU"},
    {"马鞍山", "MAANSHAN"},
    {"福州", "FUZHOU"},
    {"厦门", "XIAMEN"},
    {"泉州", "QUANZHOU"},
    {"漳州", "ZHANGZHOU"},
    {"莆田", "PUTIAN"},
    {"宁德", "NINGDE"},
    {"南昌", "NANCHANG"},
    {"赣州", "GANZHOU"},
    {"九江", "JIUJIANG"},
    {"景德镇", "JINGDEZHEN"},
    {"上饶", "SHANGRAO"},
    {"济南", "JINAN"},
    {"青岛", "QINGDAO"},
    {"烟台", "YANTAI"},
    {"威海", "WEIHAI"},
    {"潍坊", "WEIFANG"},
    {"淄博", "ZIBO"},
    {"济宁", "JINING"},
    {"临沂", "LINYI"},
    {"聊城", "LIAOCHENG"},
    {"菏泽", "HEZE"},
    {"泰安", "TAIAN"},
    {"郑州", "ZHENGZHOU"},
    {"洛阳", "LUOYANG"},
    {"新乡", "XINXIANG"},
    {"开封", "KAIFENG"},
    {"南阳", "NANYANG"},
    {"信阳", "XINYANG"},
    {"武汉", "WUHAN"},
    {"宜昌", "YICHANG"},
    {"襄阳", "XIANGYANG"},
    {"荆州", "JINGZHOU"},
    {"黄石", "HUANGSHI"},
    {"十堰", "SHIYAN"},
    {"长沙", "CHANGSHA"},
    {"株洲", "ZHUZHOU"},
    {"岳阳", "YUEYANG"},
    {"常德", "CHANGDE"},
    {"衡阳", "HENGYANG"},
    {"海口", "HAIKOU"},
    {"三亚", "SANYA"},
    {"南宁", "NANNING"},
    {"桂林", "GUILIN"},
    {"成都", "CHENGDU"},
    {"绵阳", "MIANYANG"},
    {"乐山", "LESHAN"},
    {"宜宾", "YIBIN"},
    {"泸州", "LUZHOU"},
    {"贵阳", "GUIYANG"},
    {"遵义", "ZUNYI"},
    {"昆明", "KUNMING"},
    {"大理", "DALI"},
    {"丽江", "LIJIANG"},
    {"曲靖", "QUJING"},
    {"玉溪", "YUXI"},
    {"拉萨", "LHASA"},
    {"日喀则", "SHIGATSE"},
    {"西安", "XIAN"},
    {"咸阳", "XIANYANG"},
    {"宝鸡", "BAOJI"},
    {"汉中", "HANZHONG"},
    {"延安", "YANAN"},
    {"榆林", "YULIN"},
    {"兰州", "LANZHOU"},
    {"天水", "TIANSHUI"},
    {"酒泉", "JIUQUAN"},
    {"西宁", "XINING"},
    {"银川", "YINCHUAN"},
    {"乌鲁木齐", "URUMQI"},
    {"喀什", "KASHI"},
    {"克拉玛依", "KARAMAY"},
    {"吐鲁番", "TURPAN"},
    {"呼和浩特", "HOHHOT"},
    {"包头", "BAOTOU"},
    {"鄂尔多斯", "ORDOS"},
    {"太原", "TAIYUAN"},
    {"大同", "DATONG"},
    {"运城", "YUNCHENG"},
    {"临汾", "LINFEN"},
    {"石家庄", "SHIJIAZHUANG"},
    {"唐山", "TANGSHAN"},
    {"保定", "BAODING"},
    {"邯郸", "HANDAN"},
    {"秦皇岛", "QINHUANGDAO"},
    {"张家口", "ZHANGJIAKOU"},
    {"承德", "CHENGDE"},
    {"沧州", "CANGZHOU"},
    {"廊坊", "LANGFANG"},
    {"邢台", "XINGTAI"},
    {"沈阳", "SHENYANG"},
    {"大连", "DALIAN"},
    {"鞍山", "ANSHAN"},
    {"抚顺", "FUSHUN"},
    {"锦州", "JINZHOU"},
    {"营口", "YINGKOU"},
    {"盘锦", "PANJIN"},
    {"长春", "CHANGCHUN"},
    {"吉林", "JILIN"},
    {"延吉", "YANJI"},
    {"哈尔滨", "HARBIN"},
    {"齐齐哈尔", "QIQIHAR"},
    {"大庆", "DAQING"},
    {"牡丹江", "MUDANJIANG"},
    {"佳木斯", "JIAMUSI"},
    {"香港", "HONG KONG"},
    {"澳门", "MACAU"},
    {"台北", "TAIPEI"},
    {"高雄", "KAOHSIUNG"},
    {"台中", "TAICHUNG"},
};

const CityPinyin* FindCityPinyin(const char* zh) {
    if (!zh || !zh[0]) return nullptr;
    for (const auto& c : kCityPinyin) {
        if (strcmp(zh, c.zh) == 0) return &c;
    }
    return nullptr;
}

// 去掉 UTF-8 末尾的“市”（E5 B8 82）
void StripCitySuffix(char* s) {
    const size_t n = strlen(s);
    if (n >= 3 && static_cast<unsigned char>(s[n - 3]) == 0xE5 &&
        static_cast<unsigned char>(s[n - 2]) == 0xB8 &&
        static_cast<unsigned char>(s[n - 1]) == 0x82) {
        s[n - 3] = 0;
    }
}

}  // namespace

WeatherService& WeatherService::GetInstance() {
    static WeatherService instance;
    return instance;
}

uint32_t WeatherService::UptimeMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

const char* WeatherService::WeatherLabel(int code) {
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

bool WeatherService::IsRainCode(int code) {
    return (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
}

bool WeatherService::IsSnowCode(int code) {
    return (code >= 71 && code <= 77) || (code >= 85 && code <= 86);
}

void WeatherService::LoadLocationFromNvs() {
    WeatherSnapshot s = Snapshot();
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNs, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t ver = 0;
    if (nvs_get_u8(h, "loc_ver", &ver) != ESP_OK || ver != kLocVer) {
        nvs_close(h);
        ESP_LOGI(kTag, "Cached location version %u != %u, will re-locate by default city",
                 static_cast<unsigned>(ver), static_cast<unsigned>(kLocVer));
        return;
    }
    uint8_t valid = 0;
    float lat = 0.0f, lon = 0.0f;
    size_t sz = sizeof(float);
    if (nvs_get_u8(h, "loc_valid", &valid) == ESP_OK && valid == 1 &&
        nvs_get_blob(h, "loc_lat", &lat, &sz) == ESP_OK && sz == sizeof(float)) {
        sz = sizeof(float);
        if (nvs_get_blob(h, "loc_lon", &lon, &sz) == ESP_OK && sz == sizeof(float)) {
            char name[40] = {0};
            char label[24] = {0};
            char city[40] = {0};
            size_t nlen = sizeof(name);
            size_t llen = sizeof(label);
            size_t clen = sizeof(city);
            // 旧版缓存只有省份级 loc_name/loc_label；没有 loc_city 说明是旧的省份级缓存，丢弃并重新按城市定位
            if (nvs_get_str(h, "loc_city", city, &clen) != ESP_OK || city[0] == 0) {
                nvs_close(h);
                ESP_LOGI(kTag, "Cached location is province-level, will re-locate at city level");
                return;
            }
            if (nvs_get_str(h, "loc_name", name, &nlen) != ESP_OK) name[0] = 0;
            if (nvs_get_str(h, "loc_label", label, &llen) != ESP_OK) label[0] = 0;
            char source[12] = {0};
            size_t slen = sizeof(source);
            if (nvs_get_str(h, "loc_source", source, &slen) != ESP_OK || source[0] == 0) {
                strlcpy(source, "缓存", sizeof(source));
            }
            s.lat = lat;
            s.lon = lon;
            s.location_valid = true;
            strlcpy(s.city, city, sizeof(s.city));
            strlcpy(s.source, source, sizeof(s.source));
            if (name[0]) strlcpy(s.location_name, name, sizeof(s.location_name));
            if (label[0]) strlcpy(s.location_label, label, sizeof(s.location_label));
            Publish(s);
            ESP_LOGI(kTag, "Loaded cached location: %s (%s) %.2f, %.2f", s.location_name,
                     s.location_label, s.lat, s.lon);
        }
    }
    nvs_close(h);
}

void WeatherService::SaveLocationToNvs(const WeatherSnapshot& s) const {
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "loc_ver", kLocVer);
    nvs_set_u8(h, "loc_valid", s.location_valid ? 1 : 0);
    nvs_set_blob(h, "loc_lat", &s.lat, sizeof(float));
    nvs_set_blob(h, "loc_lon", &s.lon, sizeof(float));
    nvs_set_str(h, "loc_city", s.city);
    nvs_set_str(h, "loc_name", s.location_name);
    nvs_set_str(h, "loc_label", s.location_label);
    nvs_set_str(h, "loc_source", s.source);
    nvs_commit(h);
    nvs_close(h);
}

void WeatherService::Publish(const WeatherSnapshot& s) {
    portENTER_CRITICAL(&mux_);
    state_ = s;
    portEXIT_CRITICAL(&mux_);
}

WeatherSnapshot WeatherService::Snapshot() const {
    WeatherSnapshot s;
    portENTER_CRITICAL(const_cast<portMUX_TYPE*>(&mux_));
    s = state_;
    portEXIT_CRITICAL(const_cast<portMUX_TYPE*>(&mux_));
    return s;
}

void WeatherService::Init() {
    if (inited_) return;
    inited_ = true;
    resp_buf_ = static_cast<char*>(heap_caps_malloc(kRespCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!resp_buf_) resp_buf_ = static_cast<char*>(malloc(kRespCap));
    LoadLocationFromNvs();
    // 天气任务会在 IP 定位/手动设城市时写 NVS；Flash 写入期间会关闭 cache 并校验
    // esp_task_stack_is_sane_cache_disabled()，栈必须位于内部 RAM，不能放 PSRAM。
    xTaskCreatePinnedToCore(TaskEntry, "cyber_wx", 10240, this, 2,
                            reinterpret_cast<TaskHandle_t*>(&task_), 1);
    ESP_LOGI(kTag, "Weather service started (resp_buf=%s)", resp_buf_ ? "OK" : "OOM");
}

void WeatherService::TaskEntry(void* arg) {
    static_cast<WeatherService*>(arg)->TaskLoop();
}

void WeatherService::TaskLoop() {
    const WeatherSnapshot initial = Snapshot();
    ESP_LOGI(kTag, "Task loop start, cached location valid=%d", initial.location_valid ? 1 : 0);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));

        const uint32_t cseq = coords_req_seq_.load();
        if (cseq != coords_done_seq_.load()) {
            const float lat = coords_lat_.load();
            const float lon = coords_lon_.load();
            char nm[40] = {0};
            portENTER_CRITICAL(&mux_);
            strlcpy(nm, coords_name_, sizeof(nm));
            portEXIT_CRITICAL(&mux_);
            const bool ok = ::WifiManager::GetInstance().IsConnected() &&
                            ApplyCoords(lat, lon, nm);
            if (ok) coords_ok_seq_.store(cseq);
            coords_done_seq_.store(cseq);
            if (ok) FetchWeather();
            continue;
        }

        const uint32_t mseq = manual_req_seq_.load();
        if (mseq != manual_done_seq_.load()) {
            char q[64] = {0};
            portENTER_CRITICAL(&mux_);
            strlcpy(q, manual_city_, sizeof(q));
            portEXIT_CRITICAL(&mux_);
            const bool ok = ::WifiManager::GetInstance().IsConnected() && ResolveCity(q);
            if (ok) manual_ok_seq_.store(mseq);
            manual_done_seq_.store(mseq);
            if (ok) FetchWeather();
            continue;
        }

        const uint32_t seq = relocate_req_seq_.load();
        if (seq != relocate_done_seq_.load()) {
            bool ok = false;
            if (::WifiManager::GetInstance().IsConnected()) {
                ok = LocateByIP();
            } else {
                ESP_LOGW(kTag, "Relocate requested but WiFi not connected");
            }
            if (ok) relocate_ok_seq_.store(seq);
            relocate_done_seq_.store(seq);
            if (ok) FetchWeather();
            continue;
        }

        if (!::WifiManager::GetInstance().IsConnected()) continue;
        const WeatherSnapshot snap = Snapshot();
        const uint32_t now = UptimeMs();
        if (!snap.location_valid) {
            if (last_locate_attempt_ms_ == 0 || now - last_locate_attempt_ms_ >= kRetryGuardMs) {
                last_locate_attempt_ms_ = now;
                // 首次开机先用内置默认城市（丹阳）出天气：运营商 IP 库对移动宽带
                // 只给到省会（“南京”），一上来按 IP 定位必然显示错城市。
                ESP_LOGI(kTag, "No cached city, applying default city: %s", kDefaultCity);
                if (ApplyDefaultCity()) {
                    FetchWeather();
                } else if (LocateByIP()) {
                    // 理论上不会走到这里，留作兜底
                    FetchWeather();
                }
            }
            continue;
        }
        const bool stale = !snap.weather_valid ||
                           (snap.last_ok_ms != 0 && now - snap.last_ok_ms > kWeatherRefreshMs);
        if (stale && (snap.last_attempt_ms == 0 || now - snap.last_attempt_ms >= kRetryGuardMs)) {
            FetchWeather();
        }
    }
}

bool WeatherService::ApplyDefaultCity() {
    WeatherSnapshot s = Snapshot();
    s.lat = kDefaultLat;
    s.lon = kDefaultLon;
    s.location_valid = true;
    s.weather_valid = false;
    s.locating = false;
    s.last_attempt_ms = 0;
    strlcpy(s.city, kDefaultCity, sizeof(s.city));
    strlcpy(s.location_name, kDefaultCity, sizeof(s.location_name));
    const CityPinyin* cp = FindCityPinyin(kDefaultCity);
    strlcpy(s.location_label, cp ? cp->en : kDefaultCityEn, sizeof(s.location_label));
    strlcpy(s.source, "默认", sizeof(s.source));
    Publish(s);
    SaveLocationToNvs(s);
    ESP_LOGI(kTag, "Default city applied: %s (%s) %.3f, %.3f", s.location_name,
             s.location_label, s.lat, s.lon);
    return true;
}

bool WeatherService::LocateByIP() {
    if (!::WifiManager::GetInstance().IsConnected()) return false;
    if (!resp_buf_) return false;

    WeatherSnapshot s = Snapshot();
    s.locating = true;
    Publish(s);

    const uint32_t started_ms = UptimeMs();
    GeoResult geo;
    bool found = false;
    size_t len = 0;

    // 第一优先：myip.ipip.net（国内明文 HTTP，不依赖证书/系统时间；
    // 中国移动宽带在境外库里常被判成“南京”，这里能正确给出“江苏 镇江”）
    if (HttpGetText("http://myip.ipip.net", resp_buf_, kRespCap, &len, 6000) &&
        ParseGeoIpip(resp_buf_, len, &geo)) {
        found = true;
        ESP_LOGI(kTag, "Geo ipip OK: %s / %s ip=%s", geo.region, geo.city, geo.ip);
        // 第二优先：用同一个 IP 再问百度，能补到区县（“丹阳市”）时更贴近实际所在地
        if (geo.ip[0]) {
            char url[192];
            snprintf(url, sizeof(url),
                     "http://opendata.baidu.com/api.php?query=%s&resource_id=6006&oe=utf8",
                     geo.ip);
            size_t len2 = 0;
            if (HttpGetText(url, resp_buf_, kRespCap, &len2, 6000)) {
                GeoResult fine;
                if (ParseGeoBaiduOpendata(resp_buf_, len2, &fine)) {
                    if (fine.district[0] && !geo.district[0]) {
                        strlcpy(geo.district, fine.district, sizeof(geo.district));
                    }
                    if (fine.city[0] && !geo.city[0]) strlcpy(geo.city, fine.city, sizeof(geo.city));
                    if (fine.region[0] && !geo.region[0]) {
                        strlcpy(geo.region, fine.region, sizeof(geo.region));
                    }
                    ESP_LOGI(kTag, "Geo baidu refine: %s %s %s", geo.region, geo.city,
                             geo.district);
                }
            }
        }
    }

    // 兜底：境外库
    if (!found) {
        for (const auto& provider : kGeoProviders) {
            if (UptimeMs() - started_ms > 22000) {
                ESP_LOGW(kTag, "Geo locate time budget exceeded");
                break;
            }
            if (!HttpGetText(provider.url, resp_buf_, kRespCap, &len, 6500)) {
                ESP_LOGW(kTag, "Geo provider unreachable: %s", provider.url);
                continue;
            }
            GeoResult attempt;
            if (!provider.parse(resp_buf_, len, &attempt)) {
                ESP_LOGW(kTag, "Geo provider parse failed: %s", provider.url);
                continue;
            }
            geo = attempt;
            found = true;
            ESP_LOGI(kTag, "Geo provider OK: %s -> %s (%.3f, %.3f)", provider.url, geo.region,
                     geo.lat, geo.lon);
            break;
        }
    }

    if (!found) {
        ESP_LOGW(kTag, "All IP geo providers failed");
        s.locating = false;
        Publish(s);
        last_locate_attempt_ms_ = UptimeMs();
        return false;
    }

    const ProvinceMap* prov = FindProvince(geo.region);
    if (!GeoCoordsValid(geo.lat, geo.lon)) {
        // ipip.net 只给省市名不给经纬度：先用地理编码把城市中心算出来
        GeoPlace city_place;
        const char* q = geo.city[0] ? geo.city : geo.region;
        if (q[0] && GeocodePlace(q, &city_place) && GeoCoordsValid(city_place.lat, city_place.lon)) {
            geo.lat = city_place.lat;
            geo.lon = city_place.lon;
            ESP_LOGI(kTag, "Geo coords from geocode: %s (%.4f, %.4f)", q, geo.lat, geo.lon);
        } else if (prov) {
            // 兜底：省会坐标
            geo.lat = prov->lat;
            geo.lon = prov->lon;
            ESP_LOGI(kTag, "Geo coords missing, fallback to province center: %s", prov->en);
        } else {
            ESP_LOGW(kTag, "Geo coords invalid and region unknown: %s", geo.region);
            s.locating = false;
            Publish(s);
            last_locate_attempt_ms_ = UptimeMs();
            return false;
        }
    }

    // 区县级（如“丹阳市”）比市级更贴近实际所在地：用地理编码把坐标精确到区县中心，
    // 否则 IP 库给的常是运营商出口所在城市中心（几十公里偏差，正是“位置不对”的来源）。
    bool refined = false;
    GeoPlace place;
    if (geo.district[0] && strcmp(geo.district, geo.city) != 0 &&
        GeocodePlace(geo.district, &place)) {
        geo.lat = place.lat;
        geo.lon = place.lon;
        refined = true;
        ESP_LOGI(kTag, "Refined to district: %s (%.4f, %.4f)", geo.district, geo.lat, geo.lon);
    }

    // 城市级展示名：中文为“省+市”（如“江苏镇江市”），精确到区县时为“市+区县”
    char display[40] = {0};
    if (refined) {
        // 限长避免 -Werror=format-truncation：市名+区县名各取前 10 字节（约 3 个汉字）
        snprintf(display, sizeof(display), "%.10s%.10s", geo.city, geo.district);
    } else if (geo.city[0] && geo.region[0] && strstr(geo.region, geo.city) == nullptr &&
        strstr(geo.city, geo.region) == nullptr) {
        bool region_ascii = true;
        for (const char* p = geo.region; *p; ++p) {
            if (static_cast<unsigned char>(*p) >= 0x80) {
                region_ascii = false;
                break;
            }
        }
        snprintf(display, sizeof(display), region_ascii ? "%s %s" : "%s%s", geo.region, geo.city);
    } else if (geo.city[0]) {
        strlcpy(display, geo.city, sizeof(display));
    } else {
        strlcpy(display, geo.region, sizeof(display));
    }

    // 时钟屏英文城市名：先查内置拼音表（精确到区县），再查英文 locale，最后回退省份
    char en_label[48] = {0};
    const CityPinyin* cp = nullptr;
    if (geo.district[0]) {
        char base[48];
        strlcpy(base, geo.district, sizeof(base));
        StripCitySuffix(base);
        cp = FindCityPinyin(base);
    }
    if (!cp && geo.city[0]) {
        char base[48];
        strlcpy(base, geo.city, sizeof(base));
        StripCitySuffix(base);
        cp = FindCityPinyin(base);
    }
    if (cp) {
        strlcpy(en_label, cp->en, sizeof(en_label));
    } else if (!FetchEnglishLabel(resp_buf_, kRespCap, en_label, sizeof(en_label))) {
        strlcpy(en_label, prov ? prov->en : ProvinceLabelFromRegion(geo.region),
                sizeof(en_label));
    }

    s.lat = geo.lat;
    s.lon = geo.lon;
    strlcpy(s.city, geo.city[0] ? geo.city : display, sizeof(s.city));
    strlcpy(s.location_name, display, sizeof(s.location_name));
    strlcpy(s.location_label, en_label, sizeof(s.location_label));
    strlcpy(s.source, "IP", sizeof(s.source));
    s.location_valid = true;
    s.weather_valid = false;
    s.locating = false;
    Publish(s);
    SaveLocationToNvs(s);
    last_locate_attempt_ms_ = UptimeMs();
    ESP_LOGI(kTag, "IP location: %s (%s) %.2f, %.2f", s.location_name, s.location_label, s.lat, s.lon);
    return true;
}

// Open-Meteo 地理编码：城市名/区县名 → 经纬度（只做网络与解析，不改动当前状态）
bool WeatherService::GeocodePlace(const char* query, GeoPlace* out) {
    if (!query || !query[0] || !out || !resp_buf_) return false;

    // URL 编码（UTF-8 原字节）
    char enc[3 * 64 + 1];
    size_t eo = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(query);
         *p && eo + 4 < sizeof(enc); ++p) {
        const unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            enc[eo++] = static_cast<char>(c);
        } else {
            eo += static_cast<size_t>(snprintf(enc + eo, sizeof(enc) - eo, "%%%02X", c));
        }
    }
    enc[eo] = 0;
    if (eo == 0) return false;

    char url[320];
    size_t len = 0;
    // 取多条候选：国内重名地名很多（福建也有“丹阳”），必须按省份挑正确的那条
    snprintf(url, sizeof(url),
             "http://geocoding-api.open-meteo.com/v1/search?name=%s&count=6&language=zh&format=json",
             enc);
    if (!HttpGetText(url, resp_buf_, kRespCap, &len, 8000)) {
        snprintf(url, sizeof(url),
                 "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=6&language=zh&format=json",
                 enc);
        if (!HttpGetText(url, resp_buf_, kRespCap, &len, 9000)) {
            ESP_LOGW(kTag, "Geocode failed for %s", query);
            return false;
        }
    }

    const char* end = resp_buf_ + len;
    const char* results = FindKey(resp_buf_, end, "\"results\"");
    const char* arr = results ? SkipWs(results) : nullptr;
    if (!arr || *arr != '[') {
        ESP_LOGW(kTag, "City not found: %s", query);
        return false;
    }

    // 命中内置江苏区县表时优先江苏结果（例如“丹阳”应取镇江丹阳，而不是福建福州的丹阳镇）
    char base[48];
    strlcpy(base, query, sizeof(base));
    StripCitySuffix(base);
    const bool want_jiangsu = FindCityPinyin(base) != nullptr;

    GeoPlace first;
    bool have_first = false;
    const char* p = SkipWs(arr + 1);
    while (p && p < end && *p == '{') {
        const char* obj_end = ObjectEnd(p, end);
        if (!obj_end) break;
        GeoPlace cand;
        if (JsonGetNumber(p, obj_end, "\"latitude\"", &cand.lat) &&
            JsonGetNumber(p, obj_end, "\"longitude\"", &cand.lon) &&
            GeoCoordsValid(cand.lat, cand.lon) &&
            JsonGetString(p, obj_end, "\"name\"", cand.name, sizeof(cand.name)) &&
            cand.name[0] != 0) {
            JsonGetString(p, obj_end, "\"admin1\"", cand.admin1, sizeof(cand.admin1));
            JsonGetString(p, obj_end, "\"admin2\"", cand.admin2, sizeof(cand.admin2));
            if (!have_first) {
                first = cand;
                have_first = true;
            }
            if (want_jiangsu && strstr(cand.admin1, "江苏") != nullptr) {
                *out = cand;
                ESP_LOGI(kTag, "Geocode %s -> %s %s (%.4f, %.4f)", query, cand.admin1,
                         cand.name, cand.lat, cand.lon);
                return true;
            }
        }
        p = SkipWs(obj_end);
        if (*p == ',') p = SkipWs(p + 1);
    }

    if (have_first) {
        *out = first;
        ESP_LOGI(kTag, "Geocode %s -> %s %s (%.4f, %.4f)", query, first.admin1, first.name,
                 first.lat, first.lon);
        return true;
    }

    ESP_LOGW(kTag, "Geocode parse failed: %s", query);
    return false;
}

bool WeatherService::ResolveCity(const char* query) {
    if (!query || !query[0] || !resp_buf_) return false;

    WeatherSnapshot s = Snapshot();
    s.locating = true;
    Publish(s);
    auto fail = [&s, this]() {
        s.locating = false;
        Publish(s);
        return false;
    };

    // 城市名/区县名 → 经纬度（网络 + 解析）
    GeoPlace place;
    if (!GeocodePlace(query, &place)) return fail();

    float lat = place.lat;
    float lon = place.lon;
    char name[48] = {0};
    char admin1[48] = {0};
    char admin2[48] = {0};
    strlcpy(name, place.name, sizeof(name));
    strlcpy(admin1, place.admin1, sizeof(admin1));
    strlcpy(admin2, place.admin2, sizeof(admin2));

    // 展示名优先用更完整的市级名称（如“镇江市”）
    char display[40] = {0};
    if (admin2[0] && strcmp(admin2, admin1) != 0) {
        strlcpy(display, admin2, sizeof(display));
    } else {
        strlcpy(display, name, sizeof(display));
    }

    // 时钟屏英文标签：纯英文/拼音输入直接用输入值大写；中文输入回退到所属省份英文名
    bool ascii = true;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(query); *p; ++p) {
        if (*p >= 0x80) {
            ascii = false;
            break;
        }
    }
    char label[24] = {0};
    if (ascii) {
        strlcpy(label, query, sizeof(label));
        ToUpperAscii(label);
    } else {
        // 中文城市名：优先查内置常用城市拼音表，未收录则回退到所属省份英文名
        char base[48];
        strlcpy(base, name, sizeof(base));
        StripCitySuffix(base);
        const CityPinyin* cp = FindCityPinyin(base);
        if (!cp && admin2[0]) {
            strlcpy(base, admin2, sizeof(base));
            StripCitySuffix(base);
            cp = FindCityPinyin(base);
        }
        if (!cp) {
            const ProvinceMap* prov = FindProvince(admin1);
            if (!prov) prov = FindProvince(display);
            if (!prov) prov = FindProvince(name);
            strlcpy(label, prov ? prov->en : "CITY", sizeof(label));
        } else {
            strlcpy(label, cp->en, sizeof(label));
        }
    }

    s.lat = lat;
    s.lon = lon;
    strlcpy(s.city, display, sizeof(s.city));
    strlcpy(s.location_name, display, sizeof(s.location_name));
    strlcpy(s.location_label, label, sizeof(s.location_label));
    strlcpy(s.source, "城市", sizeof(s.source));
    s.location_valid = true;
    s.weather_valid = false;
    s.last_ok_ms = 0;
    s.last_attempt_ms = 0;
    s.locating = false;
    Publish(s);
    SaveLocationToNvs(s);
    ESP_LOGI(kTag, "Manual city: %s (%s) %.4f, %.4f", display, label, lat, lon);
    return true;
}

// 直接按经纬度设定位置：网页“精确坐标”入口，用来把 IP 定位偏掉的天气纠正回来
bool WeatherService::ApplyCoords(float lat, float lon, const char* name) {
    if (!GeoCoordsValid(lat, lon)) return false;

    WeatherSnapshot s = Snapshot();
    s.locating = true;
    Publish(s);

    char display[40] = {0};
    if (name && name[0]) {
        strlcpy(display, name, sizeof(display));
    } else {
        snprintf(display, sizeof(display), "%.2f, %.2f", lat, lon);
    }

    char label[24] = {0};
    bool ascii = true;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(display); *p; ++p) {
        if (*p >= 0x80) {
            ascii = false;
            break;
        }
    }
    if (ascii) {
        strlcpy(label, display, sizeof(label));
        ToUpperAscii(label);
    } else {
        char base[48];
        strlcpy(base, display, sizeof(base));
        StripCitySuffix(base);
        const CityPinyin* cp = FindCityPinyin(base);
        if (cp) {
            strlcpy(label, cp->en, sizeof(label));
        } else {
            strlcpy(label, "CUSTOM", sizeof(label));
        }
    }

    s.lat = lat;
    s.lon = lon;
    strlcpy(s.city, display, sizeof(s.city));
    strlcpy(s.location_name, display, sizeof(s.location_name));
    strlcpy(s.location_label, label, sizeof(s.location_label));
    strlcpy(s.source, "坐标", sizeof(s.source));
    s.location_valid = true;
    s.weather_valid = false;
    s.last_ok_ms = 0;
    s.last_attempt_ms = 0;
    s.locating = false;
    Publish(s);
    SaveLocationToNvs(s);
    ESP_LOGI(kTag, "Manual coords: %s (%s) %.4f, %.4f", display, label, lat, lon);
    return true;
}

bool WeatherService::SetCoordsAndWait(float lat, float lon, const char* name,
                                      uint32_t timeout_ms) {
    if (!GeoCoordsValid(lat, lon)) return false;
    if (!::WifiManager::GetInstance().IsConnected()) return false;
    portENTER_CRITICAL(&mux_);
    strlcpy(coords_name_, name ? name : "", sizeof(coords_name_));
    portEXIT_CRITICAL(&mux_);
    coords_lat_.store(lat);
    coords_lon_.store(lon);
    const uint32_t seq = coords_req_seq_.fetch_add(1) + 1;
    if (task_) xTaskNotifyGive(static_cast<TaskHandle_t>(task_));
    const uint32_t start = UptimeMs();
    while (coords_done_seq_.load() < seq) {
        if (UptimeMs() - start >= timeout_ms) return false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return coords_ok_seq_.load() == seq;
}

bool WeatherService::SetCityAndWait(const char* city, uint32_t timeout_ms) {
    if (!city || !city[0]) return false;
    if (!::WifiManager::GetInstance().IsConnected()) return false;

    portENTER_CRITICAL(&mux_);
    strlcpy(manual_city_, city, sizeof(manual_city_));
    portEXIT_CRITICAL(&mux_);
    const uint32_t seq = manual_req_seq_.fetch_add(1) + 1;
    if (task_) xTaskNotifyGive(static_cast<TaskHandle_t>(task_));
    const uint32_t start = UptimeMs();
    while (manual_done_seq_.load() < seq) {
        if (UptimeMs() - start >= timeout_ms) return false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return manual_ok_seq_.load() == seq;
}

bool WeatherService::FetchWeather() {
    if (!::WifiManager::GetInstance().IsConnected()) return false;
    if (!resp_buf_) return false;
    WeatherSnapshot s = Snapshot();
    if (!s.location_valid) return false;
    s.last_attempt_ms = UptimeMs();
    Publish(s);

    char query[320];
    snprintf(query, sizeof(query),
             "v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,weather_code"
             "&daily=temperature_2m_max,temperature_2m_min,weather_code"
             "&timezone=Asia%%2FShanghai&forecast_days=1",
             s.lat, s.lon);

    // 先 HTTPS，TLS 失败（内存紧张/证书校验/端口受限）时退回 HTTP
    char url[384];
    size_t len = 0;
    snprintf(url, sizeof(url), "https://api.open-meteo.com/%s", query);
    if (!HttpGetText(url, resp_buf_, kRespCap, &len, 9000)) {
        ESP_LOGW(kTag, "Open-Meteo HTTPS failed, trying HTTP");
        snprintf(url, sizeof(url), "http://api.open-meteo.com/%s", query);
        if (!HttpGetText(url, resp_buf_, kRespCap, &len, 6500)) return false;
    }

    const char* end = resp_buf_ + len;
    const char* cur_end = nullptr;
    const char* daily_end = nullptr;
    const char* cur = FindObject(resp_buf_, end, "\"current\"", &cur_end);
    const char* daily = FindObject(resp_buf_, end, "\"daily\"", &daily_end);
    if (!cur || !daily) {
        ESP_LOGW(kTag, "Weather JSON missing current/daily");
        return false;
    }
    float temp = 0.0f, hum = 0.0f, code = 0.0f, tmax = 0.0f, tmin = 0.0f;
    if (!JsonGetNumber(cur, cur_end, "\"temperature_2m\"", &temp) ||
        !JsonGetNumber(cur, cur_end, "\"relative_humidity_2m\"", &hum) ||
        !JsonGetNumber(cur, cur_end, "\"weather_code\"", &code) ||
        !JsonGetNumber(daily, daily_end, "\"temperature_2m_max\"", &tmax) ||
        !JsonGetNumber(daily, daily_end, "\"temperature_2m_min\"", &tmin)) {
        ESP_LOGW(kTag, "Weather JSON field parse failed");
        return false;
    }

    s.temp = temp;
    s.humidity = static_cast<int>(hum + 0.5f);
    s.code = static_cast<int>(code + 0.5f);
    s.tmax = tmax;
    s.tmin = tmin;
    s.weather_valid = true;
    s.last_ok_ms = UptimeMs();
    Publish(s);
    ESP_LOGI(kTag, "Weather: %.1fC code=%d hum=%d%% max=%.1f min=%.1f", s.temp, s.code, s.humidity,
             s.tmax, s.tmin);
    return true;
}

bool WeatherService::RequestRelocateAndWait(uint32_t timeout_ms) {
    if (!::WifiManager::GetInstance().IsConnected()) return false;
    const uint32_t seq = relocate_req_seq_.fetch_add(1) + 1;
    if (task_) xTaskNotifyGive(static_cast<TaskHandle_t>(task_));
    const uint32_t start = UptimeMs();
    while (relocate_done_seq_.load() < seq) {
        if (UptimeMs() - start >= timeout_ms) return false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return relocate_ok_seq_.load() == seq;
}

void WeatherService::RequestRelocateAsync() {
    if (!task_) return;
    relocate_req_seq_.fetch_add(1);
    xTaskNotifyGive(static_cast<TaskHandle_t>(task_));
}

}  // namespace cyber
