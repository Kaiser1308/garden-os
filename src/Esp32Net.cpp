#ifdef ARDUINO
#include "Esp32Net.h"
#include "Http.h"
#include <Arduino.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <string.h>
// web/index.html, embedded by PlatformIO (board_build.embed_txtfiles, adds a NUL). Weak: the Velxio source build has no page.
extern const char pageStart[] asm("_binary_web_index_html_start") __attribute__((weak));
extern const char pageEnd[] asm("_binary_web_index_html_end") __attribute__((weak));
namespace garden {

FreeRtosMutex::FreeRtosMutex() {}
bool FreeRtosMutex::begin() { if (!h_) h_ = xSemaphoreCreateMutex(); return h_ != nullptr; }
void FreeRtosMutex::lock() { if (!h_) h_ = xSemaphoreCreateMutex(); if (h_) xSemaphoreTake(static_cast<SemaphoreHandle_t>(h_), portMAX_DELAY); }
void FreeRtosMutex::unlock() { if (h_) xSemaphoreGive(static_cast<SemaphoreHandle_t>(h_)); }

namespace { HttpExchange* gExchange = nullptr; }

bool EspNetServer::begin(WifiConfig& cfg, ApiHandler& api, EspRawEntropy& entropy) {
    if (state_ != NetState::Off) return false;
    cfg_ = cfg; memset(&cfg, 0, sizeof cfg);
    api_ = &api; raw_ = &entropy;
    static HttpExchange exchange(api);           // ~20 KB of buffers: static, never on a task stack
    gExchange = &exchange;
    const char* ps = pageStart; const char* pe = pageEnd;
    if (ps && pe > ps) exchange.setPage(ps, static_cast<size_t>(pe - ps) - 1);
    state_ = NetState::Connecting;
    // 16 KB like the loop task: saving the config from a web request ends in the same nvs_set_blob that overflowed 8 KB.
    if (xTaskCreatePinnedToCore(taskMain, "net", 16 * 1024, this, 1, nullptr, 0) != pdPASS) { memset(&cfg_, 0, sizeof cfg_); state_ = NetState::Failed; return false; }
    return true;
}
void EspNetServer::taskMain(void* p) { static_cast<EspNetServer*>(p)->run(); }

void EspNetServer::run() {
    raw_->rfStarting();                        // RF noise now feeds the RNG; bootloader_random must be off before Wi-Fi starts
    WiFi.persistent(false);                    // the SDK must not write credentials into its own NVS area
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(cfg_.ssid, cfg_.pass);
    memset(&cfg_, 0, sizeof cfg_);             // the Wi-Fi stack keeps its own RAM copy
    WiFiServer server(80);
    WiFiClient client;
    bool listening = false, haveClient = false;
    uint32_t lastKick = millis(), acceptedAt = 0; bool silent = false;
    uint8_t buf[256];
    for (;;) {
        const uint32_t now = millis();
        if (WiFi.status() != WL_CONNECTED) {
            if (listening) { server.end(); MDNS.end(); listening = false; }
            if (haveClient) { client.stop(); haveClient = false; }
            ip_ = 0;
            state_ = NetState::Connecting;
            if (now - lastKick > 15000) { lastKick = now; WiFi.reconnect(); }   // non-blocking retry
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        if (!listening) { server.begin(); server.setNoDelay(true); listening = true; ip_ = WiFi.localIP(); state_ = NetState::Listening;
            MDNS.end(); if (MDNS.begin("garden")) MDNS.addService("http", "tcp", 80); } // http://garden.local; the IP always works
        if (!haveClient) {
            client = server.accept();
            if (client) { client.setTimeout(2); gExchange->begin(now); haveClient = silent = true; acceptedAt = now; }
            else { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        }
        // feed whatever has arrived (bounded per pass), then check for completion/timeouts
        int avail = client.available();
        if (avail > 0) {
            const int r = client.read(buf, avail > (int)sizeof buf ? sizeof buf : (size_t)avail);
            if (r > 0) { silent = false; gExchange->feed(buf, static_cast<size_t>(r), millis()); }
            else if (r < 0) { client.stop(); haveClient = false; continue; }
        } else {
            // Browsers open spare connections and send nothing on them: never let one hold up a waiting request (it may be a STOP).
            if (silent && now - acceptedAt > 100 && server.hasClient()) { client.stop(); haveClient = false; continue; }
            gExchange->poll(millis());
            if (!client.connected() && !gExchange->ready()) { client.stop(); haveClient = false; continue; }  // peer left mid-request
        }
        if (gExchange->ready()) {
            const uint32_t t0 = millis();
            auto send = [&](const char* r, size_t left) {
                while (left > 0 && millis() - t0 < 3000 && client.connected()) {
                    const size_t w = client.write(reinterpret_cast<const uint8_t*>(r), left > 1024 ? 1024 : left);
                    if (w == 0) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
                    r += w; left -= w;
                }
            };
            send(gExchange->response(), gExchange->responseLen());
            if (gExchange->tailLen()) send(gExchange->tail(), gExchange->tailLen());
            client.flush(); client.stop(); haveClient = false; ++served_;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
}
#endif
