#pragma once
// M6c: Wi-Fi station + HTTP listener on their own FreeRTOS task (core 0, priority 1). Compiled for ESP32 only.
// Station mode only; no access point; credentials come only from the dedicated NVS store (USB-serial provisioning).
// Non-blocking: connecting/reconnecting never stalls the safety loop. One HTTP connection at a time, one request per connection.
// Plain HTTP, no TLS: trusted LAN only.
#ifdef ARDUINO
#include <atomic>
#include "Provision.h"
#include "Gateway.h"
#include "Esp32Crypto.h"
namespace garden {
class FreeRtosMutex : public Lockable {
public:
    FreeRtosMutex();
    bool begin(); // call once from setup() before starting worker/network tasks
    void lock() override; void unlock() override;
private:
    void* h_ = nullptr;
};
enum class NetState : uint8_t { Off, Connecting, Listening, Failed };
class EspNetServer {
public:
    // Copies the credentials, wipes the caller's copy, starts the task. Call only when provisioned() is true.
    bool begin(WifiConfig& cfg, ApiHandler& api, EspRawEntropy& entropy);
    NetState state() const { return state_.load(); }
    uint32_t served() const { return served_.load(); }
    uint32_t ip() const { return ip_.load(); } // IPv4, first octet in the low byte; 0 until connected
private:
    static void taskMain(void* self);
    void run();
    WifiConfig cfg_ = {}; ApiHandler* api_ = nullptr; EspRawEntropy* raw_ = nullptr;
    std::atomic<NetState> state_{NetState::Off}; std::atomic<uint32_t> served_{0}, ip_{0};
};
}
#endif
