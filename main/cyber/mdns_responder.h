#pragma once

namespace cyber {

// 使用 ESP-IDF 官方 espressif/mdns 组件发布 cybertank.local → 设备当前 STA IP
// （支持多问题查询、QU 单播应答、QM 组播应答、探测/冲突处理与网卡切换）
class MdnsResponder {
public:
    static MdnsResponder& GetInstance();
    void Start();

private:
    MdnsResponder() = default;
    static void TaskEntry(void* arg);
    void TaskLoop();

    bool started_ = false;
};

}  // namespace cyber
