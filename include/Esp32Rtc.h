#pragma once
// DS3231 on I2C0 (SDA GPIO21, SCL GPIO22, address 0x68). Compiled for ESP32 only. Every transfer has a 20 ms limit.
// ESP-IDF 5.5.4 can hang in the bus reset it does after a failed transfer (espressif/esp-idf#18438). So the driver is removed
// after any failure and never started on a bus that is held low. Reduces that risk; not tested on hardware.
#ifdef ARDUINO
#include "RtcClock.h"
namespace garden {
class Ds3231 : public RtcDevice {
public:
    bool read(RtcReading& out) override;
    bool write(int64_t utc) override;
private:
    bool ready();
    void close();
    bool done(int err); // false closes the driver
    void* bus_ = nullptr; void* dev_ = nullptr; // i2c_master handles; null until the bus is free
};
}
#endif
