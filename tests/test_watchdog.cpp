#include "EspTaskWatchdog.h"
#include <cassert>
#include <cstdio>

static int idleTask;
static bool haveIdle = true;
static int idleStatus = ESP_OK, loopStatus = ESP_ERR_NOT_FOUND;
static int addResult = ESP_OK, adds = 0;
static bool publish = true;

TaskHandle_t xTaskGetIdleTaskHandleForCore(int core) {
    assert(core == 0);
    return haveIdle ? &idleTask : nullptr;
}
esp_err_t esp_task_wdt_status(TaskHandle_t task) {
    assert(!task || task == &idleTask);
    return task ? idleStatus : loopStatus;
}
esp_err_t esp_task_wdt_add(TaskHandle_t task) {
    assert(!task && loopStatus == ESP_ERR_NOT_FOUND);
    ++adds;
    if (addResult == ESP_OK && publish) loopStatus = ESP_OK;
    return addResult;
}

int main() {
    using garden::registerLoopWatchdog;
    assert(registerLoopWatchdog().armed() && adds == 1);
    assert(registerLoopWatchdog().armed() && adds == 1);
    haveIdle = false;
    assert(!registerLoopWatchdog().armed()); // status(nullptr) would query the loop
    haveIdle = true;
    idleStatus = ESP_ERR_NOT_FOUND;
    assert(!registerLoopWatchdog().armed());
    idleStatus = loopStatus = ESP_ERR_INVALID_STATE;
    assert(!registerLoopWatchdog().armed() && adds == 1);
    idleStatus = ESP_OK;
    loopStatus = ESP_ERR_NOT_FOUND;
    addResult = ESP_ERR_NO_MEM;
    assert(!registerLoopWatchdog().armed() && adds == 2);
    addResult = ESP_OK;
    publish = false;
    assert(!registerLoopWatchdog().armed() && adds == 3);
    puts("PASS preserve IDLE0, subscribe loop once, reject missing or unconfirmed subscriptions");
}
