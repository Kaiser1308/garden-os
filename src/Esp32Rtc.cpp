#ifdef ARDUINO
#include "Esp32Rtc.h"
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_log.h>
#include <esp_rom_sys.h>
#include <string.h>
namespace garden {
namespace {
constexpr int kTimeoutMs = 20;
constexpr gpio_num_t kSda = GPIO_NUM_21, kScl = GPIO_NUM_22;
i2c_master_dev_handle_t dev(void* h) { return static_cast<i2c_master_dev_handle_t>(h); }
i2c_master_bus_handle_t bus(void* h) { return static_cast<i2c_master_bus_handle_t>(h); }
bool linesFree() { return gpio_get_level(kSda) == 1 && gpio_get_level(kScl) == 1; }
// A chip interrupted in the middle of a read (reset) holds SDA low: clock it out, then send STOP. About 100 us.
void freeLines() {
    const gpio_num_t pins[] = {kSda, kScl};
    for (gpio_num_t p : pins) { gpio_set_level(p, 1); gpio_set_direction(p, GPIO_MODE_INPUT_OUTPUT_OD); gpio_set_pull_mode(p, GPIO_PULLUP_ONLY); }
    esp_rom_delay_us(10);
    for (int i = 0; i < 9 && gpio_get_level(kSda) == 0; ++i) { gpio_set_level(kScl, 0); esp_rom_delay_us(5); gpio_set_level(kScl, 1); esp_rom_delay_us(5); }
    gpio_set_level(kScl, 0); esp_rom_delay_us(5); gpio_set_level(kSda, 0); esp_rom_delay_us(5);
    gpio_set_level(kScl, 1); esp_rom_delay_us(5); gpio_set_level(kSda, 1); esp_rom_delay_us(10);
}
}

void Ds3231::close() {
    if (dev_) { i2c_master_bus_rm_device(dev(dev_)); dev_ = nullptr; }
    if (bus_) { i2c_del_master_bus(bus(bus_)); bus_ = nullptr; }
}
bool Ds3231::done(int err) { if (err != ESP_OK) close(); return err == ESP_OK; }
bool Ds3231::ready() {
    if (dev_ && linesFree()) return true;
    close();
    freeLines();
    if (!linesFree()) return false; // shorted or still held: no driver, no hang
    esp_log_level_set("i2c.master", ESP_LOG_NONE); // a missing chip is reported by the "time" command, not by a log line per retry
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_0; bc.sda_io_num = kSda; bc.scl_io_num = kScl;
    bc.clk_source = I2C_CLK_SRC_DEFAULT; bc.glitch_ignore_cnt = 7; bc.flags.enable_internal_pullup = true;
    i2c_master_bus_handle_t b = nullptr;
    if (i2c_new_master_bus(&bc, &b) != ESP_OK) return false;
    bus_ = b;
    i2c_device_config_t dc = {};
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7; dc.device_address = 0x68; dc.scl_speed_hz = 100000;
    i2c_master_dev_handle_t d = nullptr;
    if (i2c_master_bus_add_device(b, &dc, &d) != ESP_OK) { close(); return false; }
    dev_ = d;
    return true;
}
bool Ds3231::read(RtcReading& out) {
    const uint8_t start = 0; uint8_t reg[16];
    return ready() && done(i2c_master_transmit_receive(dev(dev_), &start, 1, reg, sizeof reg, kTimeoutMs)) && decodeDs3231(reg, out);
}
bool Ds3231::write(int64_t utc) {
    uint8_t reg[7], b[8] = {0};
    encodeDs3231(utc, reg); memcpy(b + 1, reg, sizeof reg);
    if (!ready() || !done(i2c_master_transmit(dev(dev_), b, sizeof b, kTimeoutMs))) return false;
    const uint8_t ctl[] = {0x0E, 0x1C, 0x00}; // oscillator runs on battery; clears the oscillator-stop flag
    return ready() && done(i2c_master_transmit(dev(dev_), ctl, sizeof ctl, kTimeoutMs));
}
}
#endif
