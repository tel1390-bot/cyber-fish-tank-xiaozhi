#ifndef _LED_H_
#define _LED_H_

#include <cstdint>

class Led {
public:
    virtual ~Led() = default;
    // Set the led state based on the device state
    virtual void OnStateChanged() = 0;
    // 直接点色：音乐律动 / 整点彩灯这类“外部视觉”用，绕过设备状态机。
    // 调用方需要按帧持续刷新；恢复状态机时再调一次 OnStateChanged()。
    virtual void SetDirectColor(uint8_t r, uint8_t g, uint8_t b) { (void)r; (void)g; (void)b; }
};


class NoLed : public Led {
public:
    virtual void OnStateChanged() override {}
};

#endif // _LED_H_
