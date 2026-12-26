#pragma once

#include <esp_err.h>
#include <esp_task_wdt.h>
#include <sdkconfig.h>

inline void resetTaskWatchdogIfSubscribed() {
  if (esp_task_wdt_status(nullptr) == ESP_OK) {
    esp_task_wdt_reset();
  }
}

inline void configureTaskWatchdog(const uint32_t timeoutMs = 30000) {
  uint32_t idleMask = 0;
#if defined(CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0) && CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0
  idleMask |= (1u << 0);
#endif
#if defined(CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1) && CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1
  idleMask |= (1u << 1);
#endif
  const esp_task_wdt_config_t cfg = {
      .timeout_ms = timeoutMs,
      .idle_core_mask = idleMask,
      .trigger_panic = true,
  };
  if (esp_task_wdt_reconfigure(&cfg) == ESP_ERR_INVALID_STATE) {
    esp_task_wdt_init(&cfg);
  }
}

inline void subscribeCurrentTaskToWatchdog() {
  if (esp_task_wdt_status(nullptr) == ESP_ERR_NOT_FOUND) {
    esp_task_wdt_add(nullptr);
  }
}

inline void unsubscribeCurrentTaskFromWatchdog() {
  if (esp_task_wdt_status(nullptr) == ESP_OK) {
    esp_task_wdt_delete(nullptr);
  }
}
