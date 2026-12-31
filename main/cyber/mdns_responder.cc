#include "cyber/mdns_responder.h"

#include <cstdio>
#include <cstring>
#include <strings.h>
#include <sys/socket.h>

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <wifi_manager.h>

namespace cyber {

namespace {

constexpr const char* kTag = "CyberMdns";
constexpr const char* kHostname = "cybertank.local";

uint32_t NowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

uint16_t ReadBe16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

void WriteBe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

bool ParseIpv4(const char* text, uint8_t out[4]) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!text || sscanf(text, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return false;
    if (a > 255 || b > 255 || c > 255 || d > 255) return false;
    out[0] = static_cast<uint8_t>(a);
    out[1] = static_cast<uint8_t>(b);
    out[2] = static_cast<uint8_t>(c);
    out[3] = static_cast<uint8_t>(d);
    return true;
}

}  // namespace

MdnsResponder& MdnsResponder::GetInstance() {
    static MdnsResponder instance;
    return instance;
}

void MdnsResponder::Start() {
    if (started_) return;
    started_ = true;
    xTaskCreatePinnedToCore(TaskEntry, "cyber_mdns", 3072, this, 2, nullptr, 1);
}

void MdnsResponder::TaskEntry(void* arg) {
    static_cast<MdnsResponder*>(arg)->TaskLoop();
}

void MdnsResponder::PublishAnnounce(int fd) {
    if (fd < 0) return;
    uint8_t octets[4];
    if (!ParseIpv4(WifiManager::GetInstance().GetIpAddress().c_str(), octets)) return;
    uint8_t pkt[64];
    size_t o = 0;
    pkt[o++] = 0; pkt[o++] = 0;
    pkt[o++] = 0x84; pkt[o++] = 0x00;
    WriteBe16(pkt + o, 0); o += 2;
    WriteBe16(pkt + o, 1); o += 2;
    WriteBe16(pkt + o, 0); o += 2;
    WriteBe16(pkt + o, 0); o += 2;
    pkt[o++] = 9;
    memcpy(pkt + o, "cybertank", 9); o += 9;
    pkt[o++] = 5;
    memcpy(pkt + o, "local", 5); o += 5;
    pkt[o++] = 0;
    WriteBe16(pkt + o, 1); o += 2;
    WriteBe16(pkt + o, 0x8001); o += 2;
    pkt[o++] = 0; pkt[o++] = 0; pkt[o++] = 0; pkt[o++] = 120;
    WriteBe16(pkt + o, 4); o += 2;
    memcpy(pkt + o, octets, 4); o += 4;

    sockaddr_in dst = {};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(5353);
    dst.sin_addr.s_addr = inet_addr("224.0.0.251");
    sendto(fd, pkt, o, 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
}

void MdnsResponder::TaskLoop() {
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        ESP_LOGW(kTag, "mDNS socket create failed");
        vTaskDelete(nullptr);
        return;
    }
    int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct timeval tv = {0, 250000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(5353);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ESP_LOGW(kTag, "mDNS bind failed");
    }
    struct ip_mreq mreq;
    memset(&mreq, 0, sizeof(mreq));
    mreq.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) != 0) {
        ESP_LOGW(kTag, "mDNS multicast join failed");
    }

    char announced_ip[16] = {0};
    uint32_t next_announce_ms = 0;
    int announce_left = 0;

    for (;;) {
        const uint32_t now = NowMs();
        auto& wm = WifiManager::GetInstance();
        const bool connected = wm.IsConnected() && !wm.IsConfigMode();
        const std::string ip = connected ? wm.GetIpAddress() : std::string();
        if (connected && strcmp(ip.c_str(), announced_ip) != 0) {
            strlcpy(announced_ip, ip.c_str(), sizeof(announced_ip));
            announce_left = 2;
            next_announce_ms = now;
        }
        if (announce_left > 0 && now >= next_announce_ms) {
            PublishAnnounce(fd);
            if (--announce_left > 0) {
                next_announce_ms = now + 1000;
            }
        }

        uint8_t buf[512];
        sockaddr_in from = {};
        socklen_t from_len = sizeof(from);
        const int n = recvfrom(fd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n < 12) continue;
        if (buf[2] & 0x80) continue;
        if (ReadBe16(buf + 4) < 1) continue;

        char name[80];
        size_t name_len = 0;
        size_t pos = 12;
        bool ok = true;
        while (pos < static_cast<size_t>(n)) {
            const uint8_t lab = buf[pos++];
            if (lab == 0) break;
            if (lab & 0xC0) {
                ok = false;
                break;
            }
            if (name_len + lab + 2 >= sizeof(name)) {
                ok = false;
                break;
            }
            memcpy(name + name_len, buf + pos, lab);
            name_len += lab;
            name[name_len++] = '.';
            pos += lab;
        }
        if (!ok || pos + 4 > static_cast<size_t>(n)) continue;
        if (name_len > 0 && name[name_len - 1] == '.') name[--name_len] = 0;
        const uint16_t qtype = ReadBe16(buf + pos);
        const uint16_t qclass = ReadBe16(buf + pos + 2);
        if ((qclass & 0x7FFF) != 1) continue;
        if (strcasecmp(name, kHostname) != 0) continue;

        uint8_t octets[4];
        if (!connected || !ParseIpv4(ip.c_str(), octets)) continue;

        const size_t question_end = pos + 4;
        const size_t qlen = question_end - 12;
        if (qtype != 1 && qtype != 255) {
            uint8_t resp[64];
            size_t o = 0;
            resp[o++] = buf[0]; resp[o++] = buf[1];
            resp[o++] = 0x84; resp[o++] = 0x00;
            WriteBe16(resp + o, 1); o += 2;
            WriteBe16(resp + o, 0); o += 2;
            WriteBe16(resp + o, 0); o += 2;
            WriteBe16(resp + o, 0); o += 2;
            if (12 + qlen <= sizeof(resp)) {
                memcpy(resp + o, buf + 12, qlen);
                o += qlen;
                sendto(fd, resp, o, 0, reinterpret_cast<sockaddr*>(&from), from_len);
            }
            continue;
        }

        uint8_t resp[128];
        size_t o = 0;
        resp[o++] = buf[0];
        resp[o++] = buf[1];
        resp[o++] = 0x84;
        resp[o++] = 0x00;
        WriteBe16(resp + o, 1); o += 2;
        WriteBe16(resp + o, 1); o += 2;
        WriteBe16(resp + o, 0); o += 2;
        WriteBe16(resp + o, 0); o += 2;
        if (o + qlen + 16 > sizeof(resp)) continue;
        memcpy(resp + o, buf + 12, qlen);
        o += qlen;
        resp[o++] = 0xC0;
        resp[o++] = 0x0C;
        WriteBe16(resp + o, 1); o += 2;
        WriteBe16(resp + o, 0x8001); o += 2;
        resp[o++] = 0; resp[o++] = 0; resp[o++] = 0; resp[o++] = 120;
        WriteBe16(resp + o, 4); o += 2;
        memcpy(resp + o, octets, 4); o += 4;
        sendto(fd, resp, o, 0, reinterpret_cast<sockaddr*>(&from), from_len);
    }
}

}  // namespace cyber
