#pragma once
// Model the pinned non-SMP SDK. Deliberately omit init/reconfigure/delete:
// setup must never tear down the watched idle task or its callback.
#define CONFIG_ESP_TASK_WDT_INIT 1
#define CONFIG_ESP_TASK_WDT_PANIC 1
#define CONFIG_ESP_TASK_WDT_TIMEOUT_S 5
#define CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0 1
using TaskHandle_t = void*;
using esp_err_t = int;
enum { ESP_OK, ESP_ERR_INVALID_STATE, ESP_ERR_NOT_FOUND, ESP_ERR_NO_MEM };
TaskHandle_t xTaskGetIdleTaskHandleForCore(int);
esp_err_t esp_task_wdt_status(TaskHandle_t);
esp_err_t esp_task_wdt_add(TaskHandle_t);
