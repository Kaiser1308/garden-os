#ifdef ARDUINO
#include "Esp32Net.h"
#include "Http.h"
#include <Arduino.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <string.h>
namespace garden {

FreeRtosMutex::FreeRtosMutex() {}
void FreeRtosMutex::lock() { if (!h_) h_ = xSemaphoreCreateMutex(); /* first use is single-threaded (setup) */ xSemaphoreTake(static_cast<SemaphoreHandle_t>(h_), portMAX_DELAY); }
void FreeRtosMutex::unlock() { xSemaphoreGive(static_cast<SemaphoreHandle_t>(h_)); }

namespace { HttpExchange* gExchange = nullptr; }

bool EspNetServer::begin(WifiConfig& cfg, ApiHandler& api, EspRawEntropy& entropy) {
    if (state_ != NetState::Off) return false;
    cfg_ = cfg; memset(&cfg, 0, sizeof cfg);
    api_ = &api; raw_ = &entropy;
    static HttpExchange exchange(api);           // ~20 KB of buffers: static, never on a task stack
    gExchange = &exchange;
    state_ = NetState::Connecting;
    if (xTaskCreatePinnedToCore(taskMain, "net", 6144, this, 1, nullptr, 0) != pdPASS) { memset(&cfg_, 0, sizeof cfg_); state_ = NetState::Failed; return false; }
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
    uint32_t lastKick = millis();
    uint8_t buf[256];
    for (;;) {
        const uint32_t now = millis();
        if (WiFi.status() != WL_CONNECTED) {
            if (listening) { server.end(); listening = false; }
            if (haveClient) { client.stop(); haveClient = false; }
            state_ = NetState::Connecting;
            if (now - lastKick > 15000) { lastKick = now; WiFi.reconnect(); }   // non-blocking retry
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        if (!listening) { server.begin(); server.setNoDelay(true); listening = true; state_ = NetState::Listening; }
        if (!haveClient) {
            client = server.accept();
            if (client) { client.setTimeout(2); gExchange->begin(now); haveClient = true; }
            else { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        }
        // feed whatever has arrived (bounded per pass), then check for completion/timeouts
        int avail = client.available();
        if (avail > 0) {
            const size_t n = client.read(buf, avail > (int)sizeof buf ? sizeof buf : (size_t)avail);
            if (n > 0) gExchange->feed(buf, n, millis());
        } else {
            gExchange->poll(millis());
            if (!client.connected() && !gExchange->ready()) { client.stop(); haveClient = false; continue; }  // peer left mid-request
        }
        if (gExchange->ready()) {
            const char* r = gExchange->response(); size_t left = gExchange->responseLen(); const uint32_t t0 = millis();
            while (left > 0 && millis() - t0 < 3000 && client.connected()) {
                const size_t w = client.write(reinterpret_cast<const uint8_t*>(r), left > 512 ? 512 : left);
                if (w == 0) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
                r += w; left -= w;
            }
            client.flush(); client.stop(); haveClient = false; ++served_;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
}
#endif
