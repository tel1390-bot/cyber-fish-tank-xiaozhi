#pragma once

namespace cyber {

// 注册 8 项小智语音工具（MCP）：时间天气查询、城市设置、界面切换、投喂、
// 播放电台、播放音乐、停止媒体、设备音量/亮度。需在协议初始化前调用一次。
void RegisterVoiceTools();

}  // namespace cyber
