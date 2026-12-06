#ifndef APP_TIME_H
#define APP_TIME_H

#include <stdint.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static inline uint32_t app_millis(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static inline uint64_t app_micros(void) {
    return (uint64_t)esp_timer_get_time();
}

static inline void app_delay_ms(uint32_t ms) {
    vTaskDelay(pdMS_TO_TICKS(ms));
}

#endif // APP_TIME_H
