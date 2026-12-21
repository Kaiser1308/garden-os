#pragma once
#include <esp_task_wdt.h>

namespace garden {
// IDF starts the TWDT before Arduino setup. Changing its idle mask can
// remove IDLE0 while its hook on the other CPU is already entering reset().
static_assert(CONFIG_ESP_TASK_WDT_INIT && CONFIG_ESP_TASK_WDT_PANIC &&
              CONFIG_ESP_TASK_WDT_TIMEOUT_S == 5 && CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0,
              "Review SDK watchdog policy before changing the pinned profile");

struct WatchdogRegistration {
    esp_err_t idle, loop;
    bool armed() const { return idle == ESP_OK && loop == ESP_OK; }
};

inline WatchdogRegistration registerLoopWatchdog() {
    const TaskHandle_t idle = xTaskGetIdleTaskHandleForCore(0);
    const esp_err_t idleStatus = idle ? esp_task_wdt_status(idle) : ESP_ERR_INVALID_STATE;
    esp_err_t loopStatus = esp_task_wdt_status(nullptr);
    if (loopStatus == ESP_ERR_NOT_FOUND) {
        loopStatus = esp_task_wdt_add(nullptr);
        if (loopStatus == ESP_OK) loopStatus = esp_task_wdt_status(nullptr);
    }
    return {idleStatus, loopStatus};
}
}
