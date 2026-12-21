#include <cassert>
#include <cstdio>
#include <nvs_flash.h>
namespace garden { bool nvsReady(); }
static esp_err_t result = ESP_OK;
extern "C" esp_err_t nvs_flash_init() { return result; }
extern "C" esp_err_t __wrap_nvs_flash_init();
int main() {
    assert(!garden::nvsReady());
    assert(__wrap_nvs_flash_init() == ESP_OK && garden::nvsReady());
    result = ESP_ERR_NVS_NO_FREE_PAGES;
    assert(__wrap_nvs_flash_init() == ESP_FAIL && !garden::nvsReady());
    result = ESP_ERR_NVS_NEW_VERSION_FOUND;
    assert(__wrap_nvs_flash_init() == ESP_FAIL && !garden::nvsReady());
    result = 17;
    assert(__wrap_nvs_flash_init() == 17 && !garden::nvsReady());
    result = ESP_OK;
    assert(__wrap_nvs_flash_init() == ESP_OK && !garden::nvsReady());
    puts("PASS NVS init errors suppress Arduino erase and latch unavailable until reset");
    puts("1 passed");
}
