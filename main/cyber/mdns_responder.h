#pragma once

namespace cyber {

// 使用 ESP-IDF 官方 espressif/mdns 组件发布 cybertank.local → 设备当前 STA IP
// Start() 在 STA 已联网时调用一次（不额外创建任务，节省内部 RAM）
class MdnsResponder {
public:
    static MdnsResponder& GetInstance();
    void Start();

private:
    MdnsResponder() = default;
    bool started_ = false;
};

}  // namespace cyber
