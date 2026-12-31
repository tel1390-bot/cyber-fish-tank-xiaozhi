#pragma once

#include <cstddef>

namespace cyber {

// 一条可播放的媒体条目（电台 / 音乐频道）
struct MediaEntry {
    const char* name;   // 中文名（网页/语音工具匹配）
    const char* ascii;  // 屏幕用的英文大写名（5x7 点阵只能显示 ASCII）
    const char* desc;   // 描述
    const char* url;    // 直链流（MP3/AAC/FLAC）或 HLS m3u8
};

struct MediaCatalog {
    const MediaEntry* items;
    int count;
};

MediaCatalog RadioCatalog();
MediaCatalog MusicCatalog();

// 按中文名/英文名/描述模糊匹配，并支持纯数字序号（1 起始）
const MediaEntry* FindMediaByName(const MediaCatalog& cat, const char* query, int* out_index);

}  // namespace cyber
