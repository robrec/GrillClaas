// GrillClaas auf dem ESP32-S3: Ersatz für die abgeschaltete GrillEye-Cloud.
#include <time.h>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gc_state.h"
#include "nvs_flash.h"

static const char *TAG = "grillclaas";

void gc_net_start(void);
void gc_device_server_start(void);
void gc_api_start(void);
void gc_ble_start(void);

// Prüft Offline-Alarm und abgelaufene Timer
static void watchdog_task(void *arg) {
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        uint32_t now = (uint32_t)time(NULL);
        gc_lock();
        bool configured = false;
        for (int i = 0; i < GC_PROBES; i++)
            if (gc_cfg.probes[i].max_c != GC_NOVAL || gc_cfg.probes[i].min_c != GC_NOVAL) configured = true;
        if (gc_cfg.offline_s > 0 && gc.last_seen && configured &&
            now - gc.last_seen > (uint32_t)gc_cfg.offline_s) {
            if (!gc.flag_offline) {
                gc.flag_offline = true;
                gc_event("alarm", "GrillEye seit %d s ohne Daten", gc_cfg.offline_s);
                char msg[80];
                snprintf(msg, sizeof msg, "Seit über %d s keine Messwerte", gc_cfg.offline_s);
                gc_notify("GrillEye offline", msg, "urgent");
            }
        } else if (gc.last_seen && now - gc.last_seen < 15) {
            gc.flag_offline = false;
        }
        for (int i = 0; i < GC_PROBES; i++)
            if (gc.timers[i].state == 1 && gc.timers[i].end && now >= gc.timers[i].end) {
                gc.timers[i].state = 3;
                gc.timers[i].remaining = 0;
            }
        gc_unlock();
    }
}

void app_main(void) {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);

    gc_config_load();
    gc_state_init();
    gc_net_start();
    gc_device_server_start();
    gc_api_start();
    gc_ble_start();
    xTaskCreate(watchdog_task, "gc_wd", 4096, NULL, 4, NULL);

    ESP_LOGI(TAG, "GrillClaas läuft. Freier Speicher: %u Byte", (unsigned)esp_get_free_heap_size());
    gc_event("info", "GrillClaas gestartet");
}
