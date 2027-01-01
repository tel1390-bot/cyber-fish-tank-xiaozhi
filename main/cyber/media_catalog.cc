#include "cyber/media_catalog.h"

#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace cyber {

namespace {

// 网络收音机（央广 / 国广 / 主要地方台）：所有地址于 2027-01-01 实测可连通
// 央广 HLS 为 TS 分片；satellitepull 为两级 m3u8；蜻蜓为 64k MP3 直播流
constexpr MediaEntry kRadio[] = {
    {"中国之声", "CHINA VOICE", "央广 · 新闻综合", "https://ngcdn001.cnr.cn/live/zgzs/index.m3u8"},
    {"经济之声", "ECONOMY RADIO", "央广 · 财经", "https://ngcdn002.cnr.cn/live/jjzs/index.m3u8"},
    {"音乐之声", "MUSIC RADIO", "央广 · MusicRadio", "https://satellitepull.cnr.cn/live/wxyyzs/playlist.m3u8"},
    {"环球资讯", "CRI WORLD NEWS", "国广 · 环球资讯", "https://sk.cri.cn/905.m3u8"},
    {"北京交通广播", "BJ TRAFFIC 103.9", "北京 · 交通", "http://lhttp.qingting.fm/live/336/64k.mp3"},
    {"上海交通广播", "SH TRAFFIC 105.7", "上海 · 交通", "http://lhttp.qingting.fm/live/266/64k.mp3"},
    {"江苏交通广播", "JS TRAFFIC 101.1", "江苏 · 交通", "https://satellitepull.cnr.cn/live/wx32jsjtgb/playlist.m3u8"},
    {"第一财经", "YICAI FINANCE", "财经资讯", "http://lhttp.qingting.fm/live/276/64k.mp3"},
    {"上海新闻广播", "SHANGHAI NEWS", "上海 · 新闻", "http://lhttp.qingting.fm/live/270/64k.mp3"},
    {"广东新闻广播", "GD NEWS RADIO", "广东 · 新闻", "http://lhttp.qingting.fm/live/1254/64k.mp3"},
    {"羊城交通", "GD TRAFFIC", "广东 · 交通", "http://lhttp.qingting.fm/live/1262/64k.mp3"},
    {"陕西新闻广播", "SHAANXI NEWS", "陕西 · 新闻", "http://lhttp.qingting.fm/live/1600/64k.mp3"},
};

// 音乐：轻听 64k MP3 音乐台
constexpr MediaEntry kMusic[] = {
    {"怀旧音乐", "RETRO MUSIC", "经典老歌", "http://lhttp.qingting.fm/live/4804/64k.mp3"},
    {"清晨音乐", "MORNING MUSIC", "轻松旋律", "http://lhttp.qingting.fm/live/4915/64k.mp3"},
    {"两广之声", "LIANGGUANG MUSIC", "粤语音乐", "http://lhttp.qingting.fm/live/20500149/64k.mp3"},
    {"广东音乐之声", "GD MUSIC RADIO", "广东 · 音乐", "http://lhttp.qingting.fm/live/1260/64k.mp3"},
    {"北京音乐广播", "BEIJING MUSIC", "北京 · 音乐", "http://lhttp.qingting.fm/live/332/64k.mp3"},
    {"上海动感101", "SH FM101.7", "上海 · 流行音乐", "http://lhttp.qingting.fm/live/274/64k.mp3"},
    {"上海经典947", "SH FM94.7", "上海 · 经典音乐", "http://lhttp.qingting.fm/live/267/64k.mp3"},
    {"江苏经典流行音乐", "JS CLASSIC FM", "江苏 · 经典流行", "http://lhttp.qingting.fm/live/4938/64k.mp3"},
};

bool ContainsIgnoreCase(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return false;
    return strcasestr(hay, needle) != nullptr;
}

}  // namespace

MediaCatalog RadioCatalog() {
    return {kRadio, static_cast<int>(sizeof(kRadio) / sizeof(kRadio[0]))};
}

MediaCatalog MusicCatalog() {
    return {kMusic, static_cast<int>(sizeof(kMusic) / sizeof(kMusic[0]))};
}

const MediaEntry* FindMediaByName(const MediaCatalog& cat, const char* query, int* out_index) {
    if (!query || !query[0] || !cat.items || cat.count <= 0) return nullptr;
    // 纯数字：按序号（1 起始）选择
    char* end = nullptr;
    const long n = strtol(query, &end, 10);
    if (end != query && *end == 0) {
        if (n >= 1 && n <= cat.count) {
            if (out_index) *out_index = static_cast<int>(n - 1);
            return &cat.items[n - 1];
        }
        return nullptr;
    }
    // 完整/前缀/子串匹配
    for (int i = 0; i < cat.count; ++i) {
        const MediaEntry& e = cat.items[i];
        if (strcmp(query, e.name) == 0 || strcasecmp(query, e.ascii) == 0 ||
            strcmp(query, e.desc) == 0) {
            if (out_index) *out_index = i;
            return &e;
        }
    }
    for (int i = 0; i < cat.count; ++i) {
        const MediaEntry& e = cat.items[i];
        if (ContainsIgnoreCase(e.name, query) || ContainsIgnoreCase(e.ascii, query) ||
            ContainsIgnoreCase(e.desc, query)) {
            if (out_index) *out_index = i;
            return &e;
        }
    }
    return nullptr;
}

}  // namespace cyber
