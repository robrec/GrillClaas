// Weboberfläche und REST-API auf Port 80 (gleiche Schnittstelle wie die Container-Fassung).
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "gc_state.h"
#include "mbedtls/base64.h"

static const char *TAG = "gc_api";

extern const uint8_t index_html_start[] asm("_binary_index_html_gz_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_gz_end");

bool gc_ws_send(const uint8_t *data, size_t len);
bool gc_device_connected(void);
bool gc_push_thresholds(void);
bool gc_push_name(int i);
bool gc_push_settings(void);
void gc_push_all(void);
bool gc_sta_connected(void);
void gc_sta_ip(char *out, size_t len);
void gc_ble_pair_start(void);
bool gc_ble_busy(void);

// --------------------------------------------------------------- Hilfen

static esp_err_t send_json(httpd_req_t *r, cJSON *j) {
    char *s = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!s) return httpd_resp_send_500(r);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_send(r, s, strlen(s));
    cJSON_free(s);
    return e;
}

static esp_err_t send_ok(httpd_req_t *r, bool sent) {
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "ok", true);
    cJSON_AddBoolToObject(j, "sent", sent);
    return send_json(r, j);
}

static esp_err_t fail(httpd_req_t *r, const char *msg) {
    httpd_resp_set_status(r, "400 Bad Request");
    httpd_resp_set_type(r, "text/plain");
    httpd_resp_send(r, msg, strlen(msg));
    return ESP_OK;
}

static cJSON *read_body(httpd_req_t *r) {
    int len = r->content_len;
    if (len <= 0 || len > 2048) return NULL;
    char *buf = malloc(len + 1);
    if (!buf) return NULL;
    int got = 0;
    while (got < len) {
        int n = httpd_req_recv(r, buf + got, len - got);
        if (n <= 0) { free(buf); return NULL; }
        got += n;
    }
    buf[len] = 0;
    cJSON *j = cJSON_Parse(buf);
    free(buf);
    return j;
}

static int uri_probe(httpd_req_t *r) {
    const char *p = strstr(r->uri, "/api/probe/");
    if (!p) return -1;
    int i = atoi(p + 11);
    return (i >= 0 && i < GC_PROBES) ? i : -1;
}

static bool authorized(httpd_req_t *r) {
    if (!gc_cfg.ui_pass[0]) return true;
    char hdr[160];
    if (httpd_req_get_hdr_value_str(r, "Authorization", hdr, sizeof hdr) != ESP_OK) return false;
    if (strncmp(hdr, "Basic ", 6)) return false;
    unsigned char dec[128];
    size_t dlen = 0;
    if (mbedtls_base64_decode(dec, sizeof dec - 1, &dlen, (unsigned char *)hdr + 6, strlen(hdr) - 6)) return false;
    dec[dlen] = 0;
    char *colon = strchr((char *)dec, ':');
    return colon && !strcmp(colon + 1, gc_cfg.ui_pass);
}

static esp_err_t need_auth(httpd_req_t *r) {
    httpd_resp_set_status(r, "401 Unauthorized");
    httpd_resp_set_hdr(r, "WWW-Authenticate", "Basic realm=\"GrillClaas\"");
    httpd_resp_send(r, NULL, 0);
    return ESP_OK;
}

// --------------------------------------------------------------- Handler

static esp_err_t h_index(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
    return httpd_resp_send(r, (const char *)index_html_start, index_html_end - index_html_start);
}

static esp_err_t h_state(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    cJSON *root = cJSON_CreateObject();
    uint32_t now = (uint32_t)time(NULL);
    cJSON_AddNumberToObject(root, "now", now);

    gc_lock();
    cJSON *dev = cJSON_AddObjectToObject(root, "device");
    cJSON_AddBoolToObject(dev, "connected", gc.link != GC_LINK_NONE);
    cJSON_AddStringToObject(dev, "link", gc.link == GC_LINK_WS ? "wlan" : gc.link == GC_LINK_BLE ? "bluetooth" : "");
    cJSON_AddStringToObject(dev, "peer", gc.peer);
    cJSON_AddStringToObject(dev, "serial", gc.serial);
    cJSON_AddStringToObject(dev, "owner", gc.owner);
    cJSON_AddStringToObject(dev, "firmware", gc.firmware);
    cJSON_AddStringToObject(dev, "wifi", gc.wifi_name);
    if (gc.since) cJSON_AddNumberToObject(dev, "since", gc.since); else cJSON_AddNullToObject(dev, "since");
    if (gc.last_seen) cJSON_AddNumberToObject(dev, "last_seen", gc.last_seen); else cJSON_AddNullToObject(dev, "last_seen");

    cJSON *temps = cJSON_AddArrayToObject(root, "temps");
    for (int i = 0; i < GC_PROBES; i++)
        cJSON_AddItemToArray(temps, gc.temps[i] == GC_NOVAL ? cJSON_CreateNull() : cJSON_CreateNumber(gc.temps[i]));
    if (gc.battery) cJSON_AddNumberToObject(root, "battery", gc.battery); else cJSON_AddNullToObject(root, "battery");
    if (gc.signal) cJSON_AddNumberToObject(root, "signal", gc.signal); else cJSON_AddNullToObject(root, "signal");
    cJSON_AddNumberToObject(root, "preset_state", gc.preset_state);

    cJSON *al = cJSON_AddArrayToObject(root, "alarms");
    for (int i = 0; i < GC_PROBES; i++)
        cJSON_AddItemToArray(al, gc.alarms[i] ? cJSON_CreateString(gc.alarms[i]) : cJSON_CreateNull());

    cJSON *tm = cJSON_AddArrayToObject(root, "timers");
    for (int i = 0; i < GC_PROBES; i++) {
        cJSON *o = cJSON_CreateObject();
        uint32_t rem = gc.timers[i].remaining;
        if (gc.timers[i].state == 1 && gc.timers[i].end > now) rem = gc.timers[i].end - now;
        else if (gc.timers[i].state == 1) rem = 0;
        static const char *names[] = {"off", "running", "paused", "done"};
        cJSON_AddStringToObject(o, "state", names[gc.timers[i].state & 3]);
        cJSON_AddNumberToObject(o, "remaining", rem);
        cJSON_AddItemToArray(tm, o);
    }

    cJSON *cfg = cJSON_AddObjectToObject(root, "config");
    cJSON *pr = cJSON_AddArrayToObject(cfg, "probes");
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
    cJSON *set = cJSON_AddObjectToObject(cfg, "settings");
    cJSON_AddBoolToObject(set, "fahrenheit", gc_cfg.fahrenheit);
    cJSON_AddBoolToObject(set, "mute", gc_cfg.mute);
    cJSON_AddBoolToObject(set, "disconnect_alarm", gc_cfg.disconnect_alarm);
    if (gc_cfg.cooldown < 0) cJSON_AddNullToObject(cfg, "cooldown"); else cJSON_AddNumberToObject(cfg, "cooldown", gc_cfg.cooldown);
    cJSON_AddBoolToObject(cfg, "push_on_connect", gc_cfg.push_on_connect);
    cJSON *nt = cJSON_AddObjectToObject(cfg, "notify");
    cJSON_AddBoolToObject(nt, "enabled", gc_cfg.notify_enabled);
    cJSON_AddStringToObject(nt, "url", gc_cfg.notify_url);
    cJSON_AddStringToObject(nt, "priority", gc_cfg.notify_priority);
    cJSON_AddNumberToObject(nt, "offline_s", gc_cfg.offline_s);
    cJSON_AddNumberToObject(nt, "approach_c", gc_cfg.approach_c);
    cJSON_AddNumberToObject(nt, "battery_low", gc_cfg.battery_low);
    cJSON_AddBoolToObject(nt, "token_set", gc_cfg.notify_token[0] != 0);

    cJSON *ev = cJSON_AddArrayToObject(root, "events");
    for (int i = 0; i < gc.event_count; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "ts", gc.events[i].ts);
        cJSON_AddStringToObject(o, "level", gc.events[i].level);
        cJSON_AddStringToObject(o, "text", gc.events[i].text);
        cJSON_AddItemToArray(ev, o);
    }

    cJSON *sys = cJSON_AddObjectToObject(root, "system");
    char ip[20];
    gc_sta_ip(ip, sizeof ip);
    cJSON_AddStringToObject(sys, "sta_ip", ip);
    cJSON_AddStringToObject(sys, "sta_ssid", gc_cfg.sta_ssid);
    cJSON_AddBoolToObject(sys, "sta_connected", gc_sta_connected());
    cJSON_AddStringToObject(sys, "hostname", gc_cfg.hostname);
    cJSON_AddStringToObject(sys, "ap_ssid", "GrillClaas");
    cJSON_AddBoolToObject(sys, "ap_open", strlen(gc_cfg.ap_pass) < 8);
    cJSON_AddBoolToObject(sys, "ui_pass_set", gc_cfg.ui_pass[0] != 0);
    cJSON_AddBoolToObject(sys, "ble_fallback", gc_cfg.ble_fallback);
    cJSON_AddBoolToObject(sys, "grill_known", gc_cfg.grill_known);
    cJSON_AddStringToObject(sys, "pair_status", gc.pair_status);
    cJSON_AddBoolToObject(sys, "pair_busy", gc.pair_busy);
    cJSON_AddNumberToObject(sys, "heap", esp_get_free_heap_size());
    cJSON_AddNumberToObject(sys, "uptime", esp_timer_get_time() / 1000000);
    cJSON_AddStringToObject(sys, "version", esp_app_get_description()->version);
    cJSON_AddNumberToObject(sys, "hist_count", gc.hist_count);
    gc_unlock();

    return send_json(r, root);
}

static esp_err_t h_history(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    char q[48];
    int minutes = 60;
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) {
        char v[12];
        if (httpd_query_key_value(q, "minutes", v, sizeof v) == ESP_OK) minutes = atoi(v);
    }
    if (minutes < 1) minutes = 1;
    if (minutes > 24 * 60) minutes = 24 * 60;
    uint32_t since = (uint32_t)time(NULL) - minutes * 60;

    // Als JSON-Array von Arrays, wie die Container-Fassung: [ts, p1..p8]
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    char head[64];
    int n = snprintf(head, sizeof head, "{\"minutes\":%d,\"rows\":[", minutes);
    httpd_resp_send_chunk(r, head, n);

    gc_lock();
    size_t total = gc.hist_count;
    size_t step = total > 600 ? total / 600 : 1;
    bool first = true;
    char line[128];
    for (size_t k = 0; k < total; k += step) {
        size_t idx = (gc.hist_head + gc.hist_cap - total + k) % gc.hist_cap;
        gc_sample_t *s = &gc.hist[idx];
        if (s->ts < since) continue;
        int p = snprintf(line, sizeof line, "%s[%u", first ? "" : ",", (unsigned)s->ts);
        first = false;
        for (int i = 0; i < GC_PROBES; i++) {
            if (s->v[i] == GC_NOVAL) p += snprintf(line + p, sizeof line - p, ",null");
            else p += snprintf(line + p, sizeof line - p, ",%d", s->v[i]);
        }
        p += snprintf(line + p, sizeof line - p, "]");
        httpd_resp_send_chunk(r, line, p);
    }
    gc_unlock();
    httpd_resp_send_chunk(r, "]}", 2);
    return httpd_resp_send_chunk(r, NULL, 0);
}

static esp_err_t h_log(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    cJSON *arr = cJSON_CreateArray();
    gc_lock();
    for (int i = 0; i < gc.raw_count; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "ts", gc.raw[i].ts);
        char d[2] = {gc.raw[i].dir == '>' ? '>' : '<', 0};
        cJSON_AddStringToObject(o, "dir", d);
        cJSON_AddStringToObject(o, "kind", gc.raw[i].kind);
        cJSON_AddStringToObject(o, "hex", gc.raw[i].hex);
        cJSON_AddItemToArray(arr, o);
    }
    gc_unlock();
    return send_json(r, arr);
}

static esp_err_t h_probe(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    int i = uri_probe(r);
    if (i < 0) return fail(r, "Fühler 0–7");
    cJSON *b = read_body(r);
    if (!b) return fail(r, "JSON erwartet");

    gc_probe_cfg_t tmp = gc_cfg.probes[i];
    cJSON *j;
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "label")) && j->valuestring[0])
        snprintf(tmp.label, sizeof tmp.label, "%s", j->valuestring);
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "line1")))
        snprintf(tmp.line1, sizeof tmp.line1, "%s", j->valuestring);
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "line2")))
        snprintf(tmp.line2, sizeof tmp.line2, "%s", j->valuestring);
    if ((j = cJSON_GetObjectItem(b, "min_c"))) {
        if (cJSON_IsNull(j)) tmp.min_c = GC_NOVAL;
        else if (cJSON_IsNumber(j)) tmp.min_c = (int16_t)j->valueint;
    }
    if ((j = cJSON_GetObjectItem(b, "max_c"))) {
        if (cJSON_IsNull(j)) tmp.max_c = GC_NOVAL;
        else if (cJSON_IsNumber(j)) tmp.max_c = (int16_t)j->valueint;
    }
    cJSON_Delete(b);

    for (int k = 0; k < 2; k++) {
        int16_t v = k ? tmp.max_c : tmp.min_c;
        if (v != GC_NOVAL && (v <= -50 || v > 400)) return fail(r, "Wert außerhalb -49…400");
    }
    if (tmp.min_c != GC_NOVAL && tmp.max_c != GC_NOVAL && tmp.min_c >= tmp.max_c)
        return fail(r, "Minimum muss unter dem Ziel liegen");

    gc_lock();
    gc_cfg.probes[i] = tmp;
    gc.flag_approach[i] = false;
    gc_unlock();
    gc_config_save();
    bool sent = gc_push_thresholds() && gc_push_name(i);
    char mn[16], mx[16];
    snprintf(mn, sizeof mn, tmp.min_c == GC_NOVAL ? "aus" : "%d °C", tmp.min_c);
    snprintf(mx, sizeof mx, tmp.max_c == GC_NOVAL ? "aus" : "%d °C", tmp.max_c);
    gc_event("info", "%s: Ziel %s, Minimum %s%s", tmp.label, mx, mn, sent ? "" : " (nur gespeichert)");
    return send_ok(r, sent);
}

static esp_err_t h_timer(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    int i = uri_probe(r);
    if (i < 0) return fail(r, "Fühler 0–7");
    cJSON *b = read_body(r);
    if (!b) return fail(r, "JSON erwartet");
    cJSON *a = cJSON_GetObjectItem(b, "action");
    cJSON *m = cJSON_GetObjectItem(b, "minutes");
    uint8_t buf[16];
    bool sent = false;
    uint32_t now = (uint32_t)time(NULL);
    if (cJSON_IsString(a) && !strcmp(a->valuestring, "start")) {
        uint32_t secs = cJSON_IsNumber(m) ? (uint32_t)(m->valuedouble * 60) : gc.timers[i].remaining;
        if (!secs) { cJSON_Delete(b); return fail(r, "Dauer fehlt"); }
        sent = gc_ws_send(buf, gc_build_timer(buf, i, GC_TIMER_START, secs));
        gc_lock();
        gc.timers[i] = (gc_timer_t){.state = 1, .end = now + secs, .remaining = secs};
        gc_unlock();
    } else if (cJSON_IsString(a) && !strcmp(a->valuestring, "stop")) {
        sent = gc_ws_send(buf, gc_build_timer(buf, i, GC_TIMER_STOP, 0));
        gc_lock();
        if (gc.timers[i].state == 1)
            gc.timers[i] = (gc_timer_t){.state = 2, .end = 0,
                                        .remaining = gc.timers[i].end > now ? gc.timers[i].end - now : 0};
        gc_unlock();
    } else if (cJSON_IsString(a) && !strcmp(a->valuestring, "clear")) {
        sent = gc_ws_send(buf, gc_build_timer(buf, i, GC_TIMER_CLEAR, 0));
        gc_lock();
        gc.timers[i] = (gc_timer_t){0};
        gc_unlock();
    } else {
        cJSON_Delete(b);
        return fail(r, "action: start|stop|clear");
    }
    cJSON_Delete(b);
    return send_ok(r, sent);
}

static esp_err_t h_ack(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    int i = uri_probe(r);
    if (i < 0) return fail(r, "Fühler 0–7");
    uint8_t buf[16];
    bool sent = gc_ws_send(buf, gc_build_alarm_ack(buf, i));
    gc_lock();
    gc.alarms[i] = NULL;
    if (gc.timers[i].state == 3) gc.timers[i].state = 0;
    gc_unlock();
    return send_ok(r, sent);
}

static esp_err_t h_settings(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    cJSON *b = read_body(r);
    if (!b) return fail(r, "JSON erwartet");
    bool old_unit = gc_cfg.fahrenheit;
    cJSON *j;
    if (cJSON_IsBool(j = cJSON_GetObjectItem(b, "fahrenheit"))) gc_cfg.fahrenheit = cJSON_IsTrue(j);
    if (cJSON_IsBool(j = cJSON_GetObjectItem(b, "mute"))) gc_cfg.mute = cJSON_IsTrue(j);
    if (cJSON_IsBool(j = cJSON_GetObjectItem(b, "disconnect_alarm"))) gc_cfg.disconnect_alarm = cJSON_IsTrue(j);
    if (cJSON_IsBool(j = cJSON_GetObjectItem(b, "push_on_connect"))) gc_cfg.push_on_connect = cJSON_IsTrue(j);
    if ((j = cJSON_GetObjectItem(b, "cooldown"))) {
        if (cJSON_IsNull(j) || (cJSON_IsString(j) && !j->valuestring[0])) gc_cfg.cooldown = -1;
        else if (cJSON_IsNumber(j)) gc_cfg.cooldown = j->valueint < 0 ? 0 : j->valueint > 255 ? 255 : j->valueint;
    }
    cJSON_Delete(b);
    gc_config_save();
    bool sent = gc_push_settings();
    if (old_unit != gc_cfg.fahrenheit) {
        vTaskDelay(pdMS_TO_TICKS(300));
        gc_push_thresholds();
    }
    if (gc_cfg.cooldown >= 0) {
        uint8_t buf[8];
        gc_ws_send(buf, gc_build_cooldown(buf, (uint8_t)gc_cfg.cooldown));
    }
    return send_ok(r, sent);
}

static esp_err_t h_notify(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    cJSON *b = read_body(r);
    if (!b) return fail(r, "JSON erwartet");
    cJSON *j;
    if (cJSON_IsBool(j = cJSON_GetObjectItem(b, "enabled"))) gc_cfg.notify_enabled = cJSON_IsTrue(j);
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "url"))) snprintf(gc_cfg.notify_url, sizeof gc_cfg.notify_url, "%s", j->valuestring);
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "priority"))) snprintf(gc_cfg.notify_priority, sizeof gc_cfg.notify_priority, "%s", j->valuestring);
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "token")) && j->valuestring[0])
        snprintf(gc_cfg.notify_token, sizeof gc_cfg.notify_token, "%s", j->valuestring);
    if (cJSON_IsTrue(cJSON_GetObjectItem(b, "clear_token"))) gc_cfg.notify_token[0] = 0;
    if (cJSON_IsNumber(j = cJSON_GetObjectItem(b, "offline_s"))) gc_cfg.offline_s = j->valueint;
    if (cJSON_IsNumber(j = cJSON_GetObjectItem(b, "approach_c"))) gc_cfg.approach_c = j->valueint;
    if (cJSON_IsNumber(j = cJSON_GetObjectItem(b, "battery_low"))) gc_cfg.battery_low = j->valueint;
    cJSON_Delete(b);
    gc_config_save();
    return send_ok(r, true);
}

static esp_err_t h_notify_test(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    bool was = gc_cfg.notify_enabled;
    gc_cfg.notify_enabled = true;
    gc_notify("GrillClaas Test", "Wenn du das liest, kommen die Alarme an.", NULL);
    gc_cfg.notify_enabled = was;
    return send_ok(r, true);
}

static esp_err_t h_push(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    bool c = gc_device_connected();
    if (c) gc_push_all();
    return send_ok(r, c);
}

static esp_err_t h_system(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    cJSON *b = read_body(r);
    if (!b) return fail(r, "JSON erwartet");
    cJSON *j;
    bool wifi_changed = false;
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "sta_ssid"))) {
        snprintf(gc_cfg.sta_ssid, sizeof gc_cfg.sta_ssid, "%s", j->valuestring);
        wifi_changed = true;
    }
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "sta_pass")) && j->valuestring[0]) {
        snprintf(gc_cfg.sta_pass, sizeof gc_cfg.sta_pass, "%s", j->valuestring);
        wifi_changed = true;
    }
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "ap_pass")) && strlen(j->valuestring) >= 8)
        snprintf(gc_cfg.ap_pass, sizeof gc_cfg.ap_pass, "%s", j->valuestring);
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "ui_pass")))
        snprintf(gc_cfg.ui_pass, sizeof gc_cfg.ui_pass, "%s", j->valuestring);
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "tz")) && j->valuestring[0]) {
        snprintf(gc_cfg.tz, sizeof gc_cfg.tz, "%s", j->valuestring);
        setenv("TZ", gc_cfg.tz, 1);
        tzset();
    }
    if (cJSON_IsString(j = cJSON_GetObjectItem(b, "hostname")) && j->valuestring[0])
        snprintf(gc_cfg.hostname, sizeof gc_cfg.hostname, "%s", j->valuestring);
    if (cJSON_IsBool(j = cJSON_GetObjectItem(b, "ble_fallback"))) gc_cfg.ble_fallback = cJSON_IsTrue(j);
    bool reboot = cJSON_IsTrue(cJSON_GetObjectItem(b, "reboot"));
    cJSON_Delete(b);
    gc_config_save();
    cJSON *res = cJSON_CreateObject();
    cJSON_AddBoolToObject(res, "ok", true);
    cJSON_AddBoolToObject(res, "restart_needed", wifi_changed && !reboot);
    esp_err_t e = send_json(r, res);
    if (reboot) {
        gc_event("info", "Neustart angefordert");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    return e;
}

static esp_err_t h_pair(httpd_req_t *r) {
    if (!authorized(r)) return need_auth(r);
    if (gc_ble_busy()) return fail(r, "Kopplung läuft bereits");
    gc_ble_pair_start();
    return send_ok(r, true);
}

void gc_api_start(void) {
    httpd_handle_t srv = NULL;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.max_open_sockets = 7;
    cfg.lru_purge_enable = true;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 16;
    if (httpd_start(&srv, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Webserver startet nicht");
        return;
    }
    static const httpd_uri_t uris[] = {
        {"/", HTTP_GET, h_index, NULL, false, false}, {"/index.html", HTTP_GET, h_index, NULL, false, false},
        {"/api/state", HTTP_GET, h_state, NULL, false, false}, {"/api/history", HTTP_GET, h_history, NULL, false, false},
        {"/api/log", HTTP_GET, h_log, NULL, false, false},
        {"/api/probe/*/timer", HTTP_POST, h_timer, NULL, false, false}, {"/api/probe/*/ack", HTTP_POST, h_ack, NULL, false, false},
        {"/api/probe/*", HTTP_POST, h_probe, NULL, false, false},
        {"/api/settings", HTTP_POST, h_settings, NULL, false, false},
        {"/api/notify/test", HTTP_POST, h_notify_test, NULL, false, false}, {"/api/notify", HTTP_POST, h_notify, NULL, false, false},
        {"/api/push", HTTP_POST, h_push, NULL, false, false}, {"/api/system", HTTP_POST, h_system, NULL, false, false},
        {"/api/pair", HTTP_POST, h_pair, NULL, false, false},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) httpd_register_uri_handler(srv, &uris[i]);
    ESP_LOGI(TAG, "Weboberfläche auf Port 80 bereit");
}
