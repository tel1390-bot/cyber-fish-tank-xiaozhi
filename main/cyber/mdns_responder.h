#pragma once

namespace cyber {

// 轻量 mDNS 响应器：把 cybertank.local 解析到设备当前 STA IP（无需托管组件）
class MdnsResponder {
public:
    static MdnsResponder& GetInstance();
    void Start();

private:
    MdnsResponder() = default;
    static void TaskEntry(void* arg);
    void TaskLoop();
    void PublishAnnounce(int fd);

    bool started_ = false;
};

}  // namespace cyber
