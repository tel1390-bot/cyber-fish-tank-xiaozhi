#pragma once

#include <cstdint>

#include "cyber/media_catalog.h"

namespace cyber {

enum class MediaKind : uint8_t {
    kNone = 0,
    kRadio = 1,
    kMusic = 2,
};

enum class MediaState : uint8_t {
    kStopped = 0,
    kConnecting = 1,
    kBuffering = 2,
    kPlaying = 3,
    kError = 4,
};

struct MediaStatus {
    MediaKind kind = MediaKind::kNone;
    MediaState state = MediaState::kStopped;
    int index = -1;
    char title[64] = {0};       // 展示名（中文/用户标题）
    char ascii_title[48] = {0}; // 240x240 屏幕用 ASCII 名
    char subtitle[48] = {0};    // 屏幕副标题（RADIO / MUSIC / URL）
};

// 实时音频可视化数据：屏幕频谱条和板载 LED 都吃这一份
constexpr int kVisBands = 16;
struct MediaVisual {
    uint8_t bands[kVisBands] = {0};  // 低→高，0..255
    uint8_t level = 0;               // 总能量
    uint8_t peak = 0;                // 峰值包络
    uint8_t centroid = 0;            // 频谱重心（0=低音, 255=高音）→ LED 色相
};
// 最近一帧分析结果（无锁快照，无播放时为全 0）
MediaVisual GetVisual();

// 取 0..kVisBands-1 映射到 n 条柱上的能量（n<=11/14 时按对数分箱取最大值）
uint8_t VisualBar(const MediaVisual& v, int i, int n);

// 在线音乐/电台播放器：
//  - 支持直连 HTTP(S) 的 MP3 / AAC(ADTS) / FLAC / M4A / OGG / WAV 流
//  - 支持 HLS（m3u8，TS/AAC 分片，自动刷新直播列表）
//  - 解码后重采样到 24 kHz，经小智音频 codec 输出（复用 MAX98357A，不另占 I2S）
//  - 同一时间只播放一路；唤醒小智或切走时调用 Stop()
class MediaPlayer {
public:
    static MediaPlayer& GetInstance();

    static int RadioCount();
    static const MediaEntry& RadioAt(int index);
    static int MusicCount();
    static const MediaEntry& MusicAt(int index);

    bool PlayRadio(int index);
    bool PlayMusic(int index);
    // kind 只区分 电台/音乐 标签；url 支持 http/https 直链或 m3u8
    bool PlayUrl(MediaKind kind, const char* url, const char* title);

    void Stop();
    bool IsActive() const;
    MediaStatus Status() const;
    // 播放看门狗：由调度循环周期调用，卡在连接/缓冲过久时自动判失败
    void Tick();

    static const char* KindName(MediaKind kind);
    static const char* StateName(MediaState state);

private:
    MediaPlayer() = default;
};

}  // namespace cyber
