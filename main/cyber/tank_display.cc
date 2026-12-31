#include "cyber/tank_display.h"

#include <esp_heap_caps.h>
#include <esp_lvgl_port.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <string.h>

#define TAG "TankDisplay"

namespace cyber {

namespace {
constexpr int kStripLines = 8;
constexpr int kWidth = 240;
constexpr int kHeight = 240;
}  // namespace

TankDisplay::TankDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                         int width, int height, int offset_x, int offset_y, bool mirror_x,
                         bool mirror_y, bool swap_xy)
    : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y, mirror_x, mirror_y,
                    swap_xy) {
    lv_disp_ = display_ ? display_ : lv_display_get_default();
    dma_sem_ = xSemaphoreCreateBinary();
    strip_buf_ = static_cast<uint16_t*>(heap_caps_malloc(
        kWidth * kStripLines * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (!strip_buf_) {
        ESP_LOGE(TAG, "Failed to alloc DMA strip buffer (%d bytes)",
                 kWidth * kStripLines * (int)sizeof(uint16_t));
    }
    // 接管 panel_io 的传输完成回调：既通知 LVGL flush 完成，也用于鱼缸原始刷屏等待 DMA
    esp_lcd_panel_io_callbacks_t cbs = {};
    cbs.on_color_trans_done = &TankDisplay::IoDone;
    esp_lcd_panel_io_register_event_callbacks(panel_io_, &cbs, this);
    ESP_LOGI(TAG, "TankDisplay ready (240x240, strip=%d lines, lv_disp=%p)", kStripLines, lv_disp_);
}

TankDisplay::~TankDisplay() {
    if (strip_buf_) heap_caps_free(strip_buf_);
    if (dma_sem_) vSemaphoreDelete(dma_sem_);
}

bool TankDisplay::IoDone(esp_lcd_panel_io_handle_t /*panel_io*/,
                         esp_lcd_panel_io_event_data_t* /*edata*/, void* user_ctx) {
    auto* self = static_cast<TankDisplay*>(user_ctx);
    BaseType_t hp = pdFALSE;
    if (self->lv_disp_) {
        lv_display_flush_ready(self->lv_disp_);
    }
    if (self->dma_sem_) {
        xSemaphoreGiveFromISR(self->dma_sem_, &hp);
    }
    return hp == pdTRUE;
}

bool TankDisplay::EnterTankMode() {
    std::lock_guard<std::mutex> lk(panel_mtx_);
    if (tank_mode_) return true;
    if (!strip_buf_ || !dma_sem_) return false;
    lvgl_port_lock(0);
    // 等待可能仍在进行的 LVGL 异步 DMA 刷屏（整屏传输 <= 25ms）
    vTaskDelay(pdMS_TO_TICKS(35));
    lv_timer_enable(false);
    tank_mode_ = true;
    lvgl_port_unlock();
    ESP_LOGI(TAG, "Enter tank mode (LVGL timers paused)");
    return true;
}

void TankDisplay::ExitTankMode() {
    std::lock_guard<std::mutex> lk(panel_mtx_);
    if (!tank_mode_) return;
    lvgl_port_lock(0);
    tank_mode_ = false;
    lv_timer_enable(true);
    lv_obj_invalidate(lv_scr_act());
    lvgl_port_unlock();
    ESP_LOGI(TAG, "Exit tank mode -> XiaoZhi UI");
}

bool TankDisplay::DrawRawFrame(const uint16_t* frame) {
    if (!frame || !strip_buf_ || !dma_sem_) return false;
    std::lock_guard<std::mutex> lk(panel_mtx_);
    if (!tank_mode_) return false;
    if (!lvgl_port_lock(0)) return false;

    bool ok = true;
    const int strips = kHeight / kStripLines;
    for (int s = 0; s < strips && ok; ++s) {
        const int y = s * kStripLines;
        const uint16_t* src = frame + y * kWidth;
        // 清掉上一笔可能残留的信号，再送本行带（ST7789 需要大端字节序）
        xSemaphoreTake(dma_sem_, 0);
        for (int i = 0; i < kWidth * kStripLines; ++i) {
            strip_buf_[i] = __builtin_bswap16(src[i]);
        }
        const esp_err_t err =
            esp_lcd_panel_draw_bitmap(panel_, 0, y, kWidth, y + kStripLines, strip_buf_);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "draw_bitmap failed: %s", esp_err_to_name(err));
            ok = false;
            break;
        }
        if (xSemaphoreTake(dma_sem_, pdMS_TO_TICKS(120)) != pdTRUE) {
            ESP_LOGW(TAG, "strip DMA timeout at y=%d", y);
            ok = false;
            break;
        }
    }
    lvgl_port_unlock();
    return ok;
}

void TankDisplay::SetStatus(const char* status) {
    {
        std::lock_guard<std::mutex> lk(text_mtx_);
        status_ = status ? status : "";
    }
    SpiLcdDisplay::SetStatus(status);
}

void TankDisplay::ShowNotification(const char* notification, int duration_ms) {
    {
        std::lock_guard<std::mutex> lk(text_mtx_);
        notification_ = notification ? notification : "";
    }
    SpiLcdDisplay::ShowNotification(notification, duration_ms);
}

void TankDisplay::ShowNotification(const std::string& notification, int duration_ms) {
    {
        std::lock_guard<std::mutex> lk(text_mtx_);
        notification_ = notification;
    }
    SpiLcdDisplay::ShowNotification(notification, duration_ms);
}

bool TankDisplay::SetEmotion(const char* emotion) {
    {
        std::lock_guard<std::mutex> lk(text_mtx_);
        emotion_ = emotion ? emotion : "";
    }
    return SpiLcdDisplay::SetEmotion(emotion);
}

void TankDisplay::SetChatMessage(const char* role, const char* content) {
    {
        std::lock_guard<std::mutex> lk(text_mtx_);
        const std::string r = role ? role : "";
        const std::string c = content ? content : "";
        if (r == "user") {
            user_text_ = c;
        } else if (r == "assistant") {
            assistant_text_ = c;
        } else {
            system_text_ = c;
            if (!c.empty()) notice_ = c;
        }
    }
    SpiLcdDisplay::SetChatMessage(role, content);
}

void TankDisplay::RemoveChatMessage(const char* role, const char* content) {
    {
        std::lock_guard<std::mutex> lk(text_mtx_);
        const std::string r = role ? role : "";
        const std::string c = content ? content : "";
        if (r == "user" && user_text_ == c) user_text_.clear();
        else if (r == "assistant" && assistant_text_ == c) assistant_text_.clear();
        else if (r == "system" && system_text_ == c) system_text_.clear();
    }
    SpiLcdDisplay::RemoveChatMessage(role, content);
}

void TankDisplay::ClearChatMessages() {
    {
        std::lock_guard<std::mutex> lk(text_mtx_);
        user_text_.clear();
        assistant_text_.clear();
        system_text_.clear();
    }
    SpiLcdDisplay::ClearChatMessages();
}

void TankDisplay::GetChatTexts(std::string& status, std::string& emotion, std::string& user_text,
                               std::string& assistant_text, std::string& system_text) const {
    std::lock_guard<std::mutex> lk(text_mtx_);
    status = status_;
    emotion = emotion_;
    user_text = user_text_;
    assistant_text = assistant_text_;
    system_text = system_text_;
}

std::string TankDisplay::GetLastNotice() const {
    std::lock_guard<std::mutex> lk(text_mtx_);
    return notice_;
}

}  // namespace cyber
