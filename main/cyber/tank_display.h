#pragma once

#include "lcd_display.h"

#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <mutex>
#include <string>

namespace cyber {

// 扩展自 xiaozhi 的 SpiLcdDisplay：
//  - 小智对话/配网状态：使用原 LVGL 界面（保留表情、字幕、状态栏、激活码提示）
//  - 待机状态：暂停 LVGL 刷新定时器，由热带鱼缸/时间天气任务直接向 ST7789 刷帧
//  - 同时缓存最近状态/对话文本，供统一手机网页展示
class TankDisplay : public SpiLcdDisplay {
public:
    TankDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width,
                int height, int offset_x, int offset_y, bool mirror_x, bool mirror_y,
                bool swap_xy);
    ~TankDisplay() override;

    bool EnterTankMode();
    void ExitTankMode();
    bool TankModeActive() const { return tank_mode_; }
    // 直接把 240x240 RGB565（数字字节序）画面刷到面板；仅在 tank 模式下有效
    bool DrawRawFrame(const uint16_t* frame_240x240);

    // 小智界面文本缓存（线程安全）
    void GetChatTexts(std::string& status, std::string& emotion, std::string& user_text,
                      std::string& assistant_text, std::string& system_text) const;
    // 最近一条非空 system 消息（激活码/错误提示等），不会被清空字幕覆盖
    std::string GetLastNotice() const;

    // Display 接口（记录文本后照常交给 LVGL 渲染）
    void SetStatus(const char* status) override;
    void ShowNotification(const char* notification, int duration_ms = 3000) override;
    void ShowNotification(const std::string& notification, int duration_ms = 3000) override;
    bool SetEmotion(const char* emotion) override;
    void SetChatMessage(const char* role, const char* content) override;
    void RemoveChatMessage(const char* role, const char* content) override;
    void ClearChatMessages() override;

private:
    static bool IoDone(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_io_event_data_t* edata,
                       void* user_ctx);

    SemaphoreHandle_t dma_sem_ = nullptr;
    uint16_t* strip_buf_ = nullptr;
    lv_display_t* lv_disp_ = nullptr;
    bool tank_mode_ = false;
    std::mutex panel_mtx_;   // 保护 tank_mode_ 切换与整帧原始刷屏
    mutable std::mutex text_mtx_;
    std::string status_;
    std::string emotion_;
    std::string user_text_;
    std::string assistant_text_;
    std::string system_text_;
    std::string notice_;
    std::string notification_;
};

}  // namespace cyber
