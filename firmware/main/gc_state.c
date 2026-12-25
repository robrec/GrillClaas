#include "gc_state.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char *TAG = "gc_state";
gc_state_t gc;

void gc_lock(void) { xSemaphoreTakeRecursive(gc.lock, portMAX_DELAY); }
void gc_unlock(void) { xSemaphoreGiveRecursive(gc.lock); }

static uint32_t now_s(void) { return (uint32_t)time(NULL); }

void gc_state_init(void) {
    memset(&gc, 0, sizeof gc);
    gc.lock = xSemaphoreCreateRecursiveMutex();
    for (int i = 0; i < GC_PROBES; i++) gc.temps[i] = GC_NOVAL;

    // Verlauf im PSRAM: 12 h bei 5 s sind ca. 8640 Punkte à 20 Byte
    size_t cap = 17280;  // 24 h
    gc.hist = heap_caps_malloc(cap * sizeof(gc_sample_t), MALLOC_CAP_SPIRAM);
    if (!gc.hist) {  // ohne PSRAM: deutlich kürzer, in den internen RAM
        cap = 900;   // 1,25 h
        gc.hist = heap_caps_malloc(cap * sizeof(gc_sample_t), MALLOC_CAP_8BIT);
    }
    gc.hist_cap = gc.hist ? cap : 0;
    ESP_LOGI(TAG, "Verlauf: %u Punkte (%u KB)", (unsigned)gc.hist_cap,
             (unsigned)(gc.hist_cap * sizeof(gc_sample_t) / 1024));
}

void gc_event(const char *level, const char *fmt, ...) {
    gc_lock();
    memmove(&gc.events[1], &gc.events[0], sizeof(gc_event_t) * (GC_EVENTS - 1));
    gc_event_t *e = &gc.events[0];
    e->ts = now_s();
    strncpy(e->level, level, sizeof e->level - 1);
    e->level[sizeof e->level - 1] = 0;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->text, sizeof e->text, fmt, ap);
    va_end(ap);
    if (gc.event_count < GC_EVENTS) gc.event_count++;
    ESP_LOGI(TAG, "%s: %s", e->level, e->text);
    gc_unlock();
}

void gc_raw_add(char dir, const char *kind, const uint8_t *data, size_t len) {
    gc_lock();
    memmove(&gc.raw[1], &gc.raw[0], sizeof(gc_raw_t) * (GC_RAW - 1));
    gc_raw_t *r = &gc.raw[0];
    r->ts = now_s();
    r->dir = dir;
    strncpy(r->kind, kind, sizeof r->kind - 1);
    r->kind[sizeof r->kind - 1] = 0;
    size_t n = 0;
    for (size_t i = 0; i < len && n + 3 < sizeof r->hex; i++)
        n += snprintf(r->hex + n, sizeof r->hex - n, i ? " %02x" : "%02x", data[i]);
    r->hex[n] = 0;
    if (gc.raw_count < GC_RAW) gc.raw_count++;
    gc_unlock();
}

void gc_hist_add(const int16_t v[GC_PROBES], uint32_t ts) {
    if (!gc.hist_cap) return;
    gc_lock();
    gc_sample_t *s = &gc.hist[gc.hist_head];
    s->ts = ts;
    memcpy(s->v, v, sizeof s->v);
    gc.hist_head = (gc.hist_head + 1) % gc.hist_cap;
    if (gc.hist_count < gc.hist_cap) gc.hist_count++;
    gc_unlock();
}

int16_t gc_display_temp(int16_t c) {
    if (c == GC_NOVAL) return GC_NOVAL;
    return gc_cfg.fahrenheit ? (int16_t)gc_c_to_f(c) : c;
}

// ------------------------------------------------------------------ ntfy

typedef struct {
    char title[80];
    char text[160];
    char priority[12];
} notify_job_t;

static void notify_task(void *arg) {
    notify_job_t *j = arg;
    esp_http_client_config_t cfg = {
        .url = gc_cfg.notify_url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 8000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c) {
        esp_http_client_set_header(c, "Title", j->title);
        esp_http_client_set_header(c, "Priority", j->priority);
        esp_http_client_set_header(c, "Tags", "fire");
        if (gc_cfg.notify_token[0]) {
            char auth[128];
            snprintf(auth, sizeof auth, "Bearer %s", gc_cfg.notify_token);
            esp_http_client_set_header(c, "Authorization", auth);
        }
        esp_http_client_set_post_field(c, j->text, strlen(j->text));
        esp_err_t err = esp_http_client_perform(c);
        int status = esp_http_client_get_status_code(c);
        if (err != ESP_OK)
            gc_event("warn", "ntfy nicht erreichbar: %s", esp_err_to_name(err));
        else if (status >= 300)
            gc_event("warn", "ntfy antwortet %d", status);
        esp_http_client_cleanup(c);
    }
    free(j);
    vTaskDelete(NULL);
}

void gc_notify(const char *title, const char *text, const char *priority) {
    if (!gc_cfg.notify_enabled || !gc_cfg.notify_url[0]) return;
    notify_job_t *j = calloc(1, sizeof *j);
    if (!j) return;
    strncpy(j->title, title, sizeof j->title - 1);
    strncpy(j->text, text, sizeof j->text - 1);
    strncpy(j->priority, priority ? priority : gc_cfg.notify_priority, sizeof j->priority - 1);
    if (xTaskCreate(notify_task, "ntfy", 6144, j, 4, NULL) != pdPASS) free(j);
}

// ------------------------------------------------------- eigene Alarmregeln

void gc_check_alarms(const int16_t prev[GC_PROBES]) {
    char msg[160];
    for (int i = 0; i < GC_PROBES; i++) {
        gc_probe_cfg_t *p = &gc_cfg.probes[i];
        int16_t t = gc.temps[i];
        if (p->max_c != GC_NOVAL && t != GC_NOVAL) {
            int16_t near = (int16_t)(p->max_c - gc_cfg.approach_c);
            if (t >= near && t < p->max_c) {
                if (!gc.flag_approach[i]) {
                    gc.flag_approach[i] = true;
                    gc_event("warn", "%s: bald fertig (%d °C, Ziel %d °C)", p->label, t, p->max_c);
                    snprintf(msg, sizeof msg, "%s: %d °C von %d °C", p->label, t, p->max_c);
                    gc_notify("GrillEye: bald fertig", msg, NULL);
                }
            } else if (t < near - 2) {
                gc.flag_approach[i] = false;
            }
        }
        bool configured = p->max_c != GC_NOVAL || p->min_c != GC_NOVAL;
        if (configured && prev[i] != GC_NOVAL && t == GC_NOVAL) {
            if (!gc.flag_unplug[i]) {
                gc.flag_unplug[i] = true;
                gc_event("warn", "%s: Fühler abgesteckt oder Messfehler", p->label);
                snprintf(msg, sizeof msg, "%s liefert keinen Wert mehr", p->label);
                gc_notify("GrillEye: Fühler weg", msg, NULL);
            }
        } else if (t != GC_NOVAL) {
            gc.flag_unplug[i] = false;
        }
    }
    if (gc.battery > 0 && gc_cfg.battery_low > 0) {
        if (gc.battery <= gc_cfg.battery_low) {
            if (!gc.flag_battery) {
                gc.flag_battery = true;
                gc_event("warn", "Akku schwach (%d %%)", gc.battery);
                snprintf(msg, sizeof msg, "Akku bei %d %%", gc.battery);
                gc_notify("GrillEye: Akku schwach", msg, NULL);
            }
        } else if (gc.battery > gc_cfg.battery_low + 5) {
            gc.flag_battery = false;
        }
    }
}

// ------------------------------------------------------ Nachrichten vom Gerät

static void apply_temps(const int16_t t[GC_PROBES], int signal, int battery, int preset) {
    int16_t prev[GC_PROBES];
    gc_lock();
    memcpy(prev, gc.temps, sizeof prev);
    memcpy(gc.temps, t, sizeof gc.temps);
    if (signal >= 0) gc.signal = signal;
    if (battery >= 0) gc.battery = battery;
    if (preset >= 0) gc.preset_state = preset;
    gc.last_seen = now_s();
    uint32_t n = now_s();
    if (n - gc.last_sample >= GC_HIST_SECONDS) {
        gc.last_sample = n;
        gc_hist_add(gc.temps, n);
    }
    gc_check_alarms(prev);
    gc_unlock();
}

static void parse_temps(const uint8_t *p, size_t len, int16_t out[GC_PROBES]) {
    for (int i = 0; i < GC_PROBES; i++) {
        if ((size_t)(i * 2 + 1) < len) {
            int16_t v = (int16_t)(p[i * 2] | (p[i * 2 + 1] << 8));
            out[i] = (v == GC_NO_PROBE) ? GC_NOVAL : v;
        } else {
            out[i] = GC_NOVAL;
        }
    }
}

void gc_handle_ble_temp(const uint8_t *payload, size_t len) {
    int16_t t[GC_PROBES];
    parse_temps(payload, len, t);
    apply_temps(t, len >= 17 ? payload[16] : -1, len >= 19 ? payload[18] : -1, len >= 20 ? payload[19] : -1);
}

void gc_handle_msg(const uint8_t *msg, size_t len) {
    gc_msg_t k = gc_msg_kind(msg, len);
    const uint8_t *p = msg + 4;
    size_t plen = len > 4 ? len - 4 : 0;

    if (k != GC_MSG_TEMP) gc_raw_add('<', gc_msg_name(k), msg, len);
    gc_lock();
    gc.last_seen = now_s();
    gc_unlock();

    switch (k) {
        case GC_MSG_TEMP: {
            int16_t t[GC_PROBES];
            parse_temps(p, plen, t);
            // Signal, Akku, Preset-Status stehen am Ende der Nachricht
            apply_temps(t, len >= 7 ? msg[len - 3] : -1, len >= 6 ? msg[len - 2] : -1,
                        len >= 5 ? msg[len - 1] : -1);
            gc_raw_add('<', "TEMP", msg, len);
            break;
        }
        case GC_MSG_ALARM: {
            if (plen < GC_PROBES) break;  // kurze Antwort = Bestätigung
            gc_lock();
            for (int i = 0; i < GC_PROBES; i++) {
                const char *key = gc_alarm_key(p[i]);
                if (key && (!gc.alarms[i] || strcmp(gc.alarms[i], key))) {
                    gc_probe_cfg_t *cfg = &gc_cfg.probes[i];
                    char body[160];
                    if (gc.temps[i] != GC_NOVAL)
                        snprintf(body, sizeof body, "%s: %s (%d °C)", cfg->label, gc_alarm_text(key), gc.temps[i]);
                    else
                        snprintf(body, sizeof body, "%s: %s", cfg->label, gc_alarm_text(key));
                    gc_event("alarm", "%s", body);
                    char title[64];
                    snprintf(title, sizeof title, "GrillEye: %s", gc_alarm_text(key));
                    gc_notify(title, body,
                              (!strcmp(key, "ready") || !strcmp(key, "above")) ? "urgent" : NULL);
                }
                gc.alarms[i] = key;
            }
            gc_unlock();
            break;
        }
        case GC_MSG_TIME_STAMP:
            if (plen >= 4) {
                uint32_t dev = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
                uint32_t mine = gc_device_seconds_now();
                if (mine > 1000 && (dev > mine + 3 || mine > dev + 3)) {
                    extern bool gc_ws_send(const uint8_t *data, size_t len);
                    uint8_t out[8];
                    size_t n = gc_build_time_stamp(out);
                    if (gc_ws_send(out, n)) gc_event("info", "Uhr der GrillEye gestellt");
                }
            }
            break;
        case GC_MSG_FIRMWARE:
            gc_lock();
            snprintf(gc.firmware, sizeof gc.firmware, "%.*s", (int)plen, (const char *)p);
            gc_unlock();
            break;
        case GC_MSG_WIFI_NAME:
            gc_lock();
            snprintf(gc.wifi_name, sizeof gc.wifi_name, "%.*s", (int)plen, (const char *)p);
            gc_unlock();
            break;
        default:
            break;
    }
}
