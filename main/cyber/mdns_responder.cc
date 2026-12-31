#include "cyber/mdns_responder.h"

#include <esp_err.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mdns.h>
#include <wifi_manager.h>

namespace cyber {

namespace {
constexpr const char* kTag = "CyberMdns";
constexpr const char* kHostLabel = "cybertank";  // 解析为 cybertank.local
}  // namespace

MdnsResponder& MdnsResponder::GetInstance() {
    static MdnsResponder instance;
    return instance;
}

void MdnsResponder::Start() {
    if (started_) return;
    started_ = true;
    xTaskCreatePinnedToCore(TaskEntry, "cyber_mdns", 4096, this, 2, nullptr, 1);
}

void MdnsResponder::TaskEntry(void* arg) {
    static_cast<MdnsResponder*>(arg)->TaskLoop();
}

void MdnsResponder::TaskLoop() {
    auto& wm = WifiManager::GetInstance();

    // 等 STA 拿到 IP 后再初始化 mDNS（避免在配网 AP 模式下发布无效地址）
    for (;;) {
        if (wm.IsConnected() && !wm.IsConfigMode()) break;
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    esp_err_t err = mdns_init();
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "mdns_init failed: %s", esp_err_to_name(err));
        vTaskDelete(nullptr);
        return;
    }
    err = mdns_hostname_set(kHostLabel);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "mdns_hostname_set failed: %s", esp_err_to_name(err));
    }
    mdns_instance_name_set("Cyber Tank");
    mdns_txt_item_t txt[] = {{"board", "bread-compact-wifi-lcd"}, {"path", "/"}};
    err = mdns_service_add(nullptr, "_http", "_tcp", 80, txt, 2);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "mdns_service_add failed: %s", esp_err_to_name(err));
    }
    ESP_LOGI(kTag, "mDNS ready: http://%s.local -> %s (HTTP :80)", kHostLabel,
             wm.GetIpAddress().c_str());
    vTaskDelete(nullptr);
}

}  // namespace cyber
