#ifdef ARDUINO
// Arduino-ESP32 3.3.12 initArduino() erases the entire partition on two
// specific errors before setup(). Preserve the partition for owner recovery.
#include <nvs_flash.h>
extern "C" esp_err_t __real_nvs_flash_init();
namespace {
bool initialized = false;
bool failed = false;
}
extern "C" esp_err_t __wrap_nvs_flash_init() {
    const esp_err_t result = __real_nvs_flash_init();
    initialized = true;
    if (result != ESP_OK) failed = true;
    if (result == ESP_ERR_NVS_NO_FREE_PAGES || result == ESP_ERR_NVS_NEW_VERSION_FOUND)
        return ESP_FAIL;
    return result;
}
namespace garden {
bool nvsReady() { return initialized && !failed; }
}
#endif
