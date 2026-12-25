#include "gc_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "gc_config";
gc_config_t gc_cfg;

static void defaults(void) {
    memset(&gc_cfg, 0, sizeof gc_cfg);
    for (int i = 0; i < GC_PROBES; i++) {
        snprintf(gc_cfg.probes[i].label, sizeof gc_cfg.probes[i].label, "Fühler %d", i + 1);
        gc_cfg.probes[i].min_c = GC_NOVAL;
        gc_cfg.probes[i].max_c = GC_NOVAL;
    }
    gc_cfg.cooldown = -1;
    gc_cfg.push_on_connect = true;
    strcpy(gc_cfg.notify_priority, "high");
    gc_cfg.offline_s = 120;
    gc_cfg.approach_c = 5;
    gc_cfg.battery_low = 15;
    strcpy(gc_cfg.ap_pass, "grillclaas");
    strcpy(gc_cfg.tz, "CET-1CEST,M3.5.0,M10.5.0/3");
    strcpy(gc_cfg.hostname, "grillclaas");
    gc_cfg.ble_fallback = true;
}

#define GET_STR(obj, key, dst) do { cJSON *_j = cJSON_GetObjectItem(obj, key); \
    if (cJSON_IsString(_j)) { strncpy(dst, _j->valuestring, sizeof(dst) - 1); dst[sizeof(dst) - 1] = 0; } } while (0)
#define GET_BOOL(obj, key, dst) do { cJSON *_j = cJSON_GetObjectItem(obj, key); \
    if (cJSON_IsBool(_j)) dst = cJSON_IsTrue(_j); } while (0)
#define GET_INT(obj, key, dst) do { cJSON *_j = cJSON_GetObjectItem(obj, key); \
    if (cJSON_IsNumber(_j)) dst = _j->valueint; else if (cJSON_IsNull(_j)) dst = GC_NOVAL; } while (0)

static void from_json(cJSON *root) {
    cJSON *pr = cJSON_GetObjectItem(root, "probes");
    for (int i = 0; i < GC_PROBES && cJSON_IsArray(pr); i++) {
        cJSON *p = cJSON_GetArrayItem(pr, i);
        if (!p) break;
        GET_STR(p, "label", gc_cfg.probes[i].label);
        GET_STR(p, "line1", gc_cfg.probes[i].line1);
        GET_STR(p, "line2", gc_cfg.probes[i].line2);
        int v;
        v = gc_cfg.probes[i].min_c; GET_INT(p, "min_c", v); gc_cfg.probes[i].min_c = (int16_t)v;
        v = gc_cfg.probes[i].max_c; GET_INT(p, "max_c", v); gc_cfg.probes[i].max_c = (int16_t)v;
    }
    GET_BOOL(root, "fahrenheit", gc_cfg.fahrenheit);
    GET_BOOL(root, "mute", gc_cfg.mute);
    GET_BOOL(root, "disconnect_alarm", gc_cfg.disconnect_alarm);
    cJSON *cd = cJSON_GetObjectItem(root, "cooldown");
    if (cJSON_IsNumber(cd)) gc_cfg.cooldown = cd->valueint;
    GET_BOOL(root, "push_on_connect", gc_cfg.push_on_connect);
    GET_BOOL(root, "notify_enabled", gc_cfg.notify_enabled);
    GET_STR(root, "notify_url", gc_cfg.notify_url);
    GET_STR(root, "notify_token", gc_cfg.notify_token);
    GET_STR(root, "notify_priority", gc_cfg.notify_priority);
    cJSON *j;
    if (cJSON_IsNumber(j = cJSON_GetObjectItem(root, "offline_s"))) gc_cfg.offline_s = j->valueint;
    if (cJSON_IsNumber(j = cJSON_GetObjectItem(root, "approach_c"))) gc_cfg.approach_c = j->valueint;
    if (cJSON_IsNumber(j = cJSON_GetObjectItem(root, "battery_low"))) gc_cfg.battery_low = j->valueint;
    GET_STR(root, "sta_ssid", gc_cfg.sta_ssid);
    GET_STR(root, "sta_pass", gc_cfg.sta_pass);
    GET_STR(root, "ap_pass", gc_cfg.ap_pass);
    GET_STR(root, "ui_pass", gc_cfg.ui_pass);
    GET_STR(root, "tz", gc_cfg.tz);
    GET_STR(root, "hostname", gc_cfg.hostname);
    GET_BOOL(root, "ble_fallback", gc_cfg.ble_fallback);
    GET_BOOL(root, "grill_known", gc_cfg.grill_known);
    if (cJSON_IsNumber(j = cJSON_GetObjectItem(root, "grill_addr_type"))) gc_cfg.grill_addr_type = (uint8_t)j->valueint;
    cJSON *ga = cJSON_GetObjectItem(root, "grill_addr");
    if (cJSON_IsString(ga)) {
        unsigned b[6];
        if (sscanf(ga->valuestring, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6)
            for (int i = 0; i < 6; i++) gc_cfg.grill_addr[i] = (uint8_t)b[i];
    }
}

static cJSON *to_json(void) {
    cJSON *root = cJSON_CreateObject();
    cJSON *pr = cJSON_AddArrayToObject(root, "probes");
    for (int i = 0; i < GC_PROBES; i++) {
        gc_probe_cfg_t *p = &gc_cfg.probes[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "label", p->label);
        cJSON_AddStringToObject(o, "line1", p->line1);
        cJSON_AddStringToObject(o, "line2", p->line2);
        if (p->min_c == GC_NOVAL) cJSON_AddNullToObject(o, "min_c"); else cJSON_AddNumberToObject(o, "min_c", p->min_c);
        if (p->max_c == GC_NOVAL) cJSON_AddNullToObject(o, "max_c"); else cJSON_AddNumberToObject(o, "max_c", p->max_c);
        cJSON_AddItemToArray(pr, o);
    }
    cJSON_AddBoolToObject(root, "fahrenheit", gc_cfg.fahrenheit);
    cJSON_AddBoolToObject(root, "mute", gc_cfg.mute);
    cJSON_AddBoolToObject(root, "disconnect_alarm", gc_cfg.disconnect_alarm);
    cJSON_AddNumberToObject(root, "cooldown", gc_cfg.cooldown);
    cJSON_AddBoolToObject(root, "push_on_connect", gc_cfg.push_on_connect);
    cJSON_AddBoolToObject(root, "notify_enabled", gc_cfg.notify_enabled);
    cJSON_AddStringToObject(root, "notify_url", gc_cfg.notify_url);
    cJSON_AddStringToObject(root, "notify_token", gc_cfg.notify_token);
    cJSON_AddStringToObject(root, "notify_priority", gc_cfg.notify_priority);
    cJSON_AddNumberToObject(root, "offline_s", gc_cfg.offline_s);
    cJSON_AddNumberToObject(root, "approach_c", gc_cfg.approach_c);
    cJSON_AddNumberToObject(root, "battery_low", gc_cfg.battery_low);
    cJSON_AddStringToObject(root, "sta_ssid", gc_cfg.sta_ssid);
    cJSON_AddStringToObject(root, "sta_pass", gc_cfg.sta_pass);
    cJSON_AddStringToObject(root, "ap_pass", gc_cfg.ap_pass);
    cJSON_AddStringToObject(root, "ui_pass", gc_cfg.ui_pass);
    cJSON_AddStringToObject(root, "tz", gc_cfg.tz);
    cJSON_AddStringToObject(root, "hostname", gc_cfg.hostname);
    cJSON_AddBoolToObject(root, "ble_fallback", gc_cfg.ble_fallback);
    cJSON_AddBoolToObject(root, "grill_known", gc_cfg.grill_known);
    cJSON_AddNumberToObject(root, "grill_addr_type", gc_cfg.grill_addr_type);
    char ga[18];
    const uint8_t *a = gc_cfg.grill_addr;
    snprintf(ga, sizeof ga, "%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
    cJSON_AddStringToObject(root, "grill_addr", ga);
    return root;
}

void gc_config_load(void) {
    defaults();
    nvs_handle_t h;
    if (nvs_open("grillclaas", NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "keine gespeicherte Konfiguration, nehme Standard");
        return;
    }
    size_t len = 0;
    if (nvs_get_str(h, "config", NULL, &len) == ESP_OK && len > 1) {
        char *buf = malloc(len);
        if (buf && nvs_get_str(h, "config", buf, &len) == ESP_OK) {
            cJSON *root = cJSON_Parse(buf);
            if (root) {
                from_json(root);
                cJSON_Delete(root);
            } else {
                ESP_LOGW(TAG, "Konfiguration unlesbar, nehme Standard");
            }
        }
        free(buf);
    }
    nvs_close(h);
}

void gc_config_save(void) {
    cJSON *root = to_json();
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!s) return;
    nvs_handle_t h;
    if (nvs_open("grillclaas", NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t e = nvs_set_str(h, "config", s);
        if (e == ESP_OK) e = nvs_commit(h);
        if (e != ESP_OK) ESP_LOGE(TAG, "Speichern fehlgeschlagen: %s", esp_err_to_name(e));
        nvs_close(h);
    }
    cJSON_free(s);
}

const char *gc_owner_id(void) {
    static char id[16];
    if (!id[0]) {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(id, sizeof id, ":%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    return id;
}
