#include "cyber/mdns_responder.h"

#include <esp_err.h>
#include <esp_log.h>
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
    auto& wm = WifiManager::GetInstance();
    if (!wm.IsConnected() || wm.IsConfigMode()) return;  // 联网后再初始化
    started_ = true;

    esp_err_t err = mdns_init();
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "mdns_init failed: %s", esp_err_to_name(err));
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
}

}  // namespace cyber
