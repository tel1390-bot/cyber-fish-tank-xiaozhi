#pragma once

#include <cstddef>
#include <cstdint>

#include <esp_http_server.h>
#include <freertos/FreeRTOS.h>

namespace cyber {

// 统一手机网页：鱼缸控制 + 小智 AI 状态/设置（港口 80，仅在 STA 已连接且不处于配网模式时运行）
class WebServer {
public:
    static WebServer& GetInstance();

    bool Start();
    void Stop();
    bool Running() const { return running_; }

    // 鱼缸任务调用：把 240x240 RGB565 画面降采样成 120x120 预览（线程安全）
    void PublishPreview(const uint16_t* frame_240x240);

private:
    WebServer() = default;

    static esp_err_t RootHandler(httpd_req_t* req);
    static esp_err_t StatusHandler(httpd_req_t* req);
    static esp_err_t FeedHandler(httpd_req_t* req);
    static esp_err_t ModeHandler(httpd_req_t* req);
    static esp_err_t LocationHandler(httpd_req_t* req);
    static esp_err_t MediaHandler(httpd_req_t* req);
    static esp_err_t FrameHandler(httpd_req_t* req);
    static esp_err_t XiaozhiToggleHandler(httpd_req_t* req);
    static esp_err_t XiaozhiVolumeHandler(httpd_req_t* req);
    static esp_err_t XiaozhiBrightnessHandler(httpd_req_t* req);
    static esp_err_t XiaozhiOtaUrlHandler(httpd_req_t* req);
    static esp_err_t XiaozhiRebootHandler(httpd_req_t* req);
    static esp_err_t WifiResetHandler(httpd_req_t* req);
    static esp_err_t FaviconHandler(httpd_req_t* req);
    static esp_err_t NotFoundHandler(httpd_req_t* req, httpd_err_code_t error);
    static void RebootTask(void* arg);

    httpd_handle_t server_ = nullptr;
    bool running_ = false;
    SemaphoreHandle_t mux_ = nullptr;
    uint16_t* preview_ = nullptr;
    uint16_t* preview_tx_ = nullptr;
    char* status_buf_ = nullptr;
};

}  // namespace cyber
