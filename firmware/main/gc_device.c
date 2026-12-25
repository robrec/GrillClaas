// HTTPS-Server auf Port 443: nimmt die WebSocket-Verbindung der GrillEye an.
// Die Firmware prüft das Zertifikat nicht, ein selbstsigniertes genügt.
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lwip/sockets.h"
#include "lwip/inet.h"

#include "esp_https_server.h"
#include "esp_log.h"
#include "gc_state.h"

static const char *TAG = "gc_device";

extern const uint8_t servercert_start[] asm("_binary_servercert_pem_start");
extern const uint8_t servercert_end[] asm("_binary_servercert_pem_end");
extern const uint8_t prvtkey_start[] asm("_binary_prvtkey_pem_start");
extern const uint8_t prvtkey_end[] asm("_binary_prvtkey_pem_end");

static httpd_handle_t s_server = NULL;
static int s_fd = -1;  // Socket der GrillEye

bool gc_ws_send(const uint8_t *data, size_t len) {
    httpd_handle_t srv = s_server;
    int fd = s_fd;
    if (!srv || fd < 0) return false;
    httpd_ws_frame_t f = {.final = true, .type = HTTPD_WS_TYPE_BINARY,
                          .payload = (uint8_t *)data, .len = len};
    esp_err_t e = httpd_ws_send_frame_async(srv, fd, &f);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "Senden fehlgeschlagen: %s", esp_err_to_name(e));
        return false;
    }
    gc_raw_add('>', gc_msg_name(gc_msg_kind(data, len)), data, len);
    return true;
}

bool gc_device_connected(void) { return s_fd >= 0; }

// --------------------------------------------------- Einstellungen übertragen

static void push_delay(void) { vTaskDelay(pdMS_TO_TICKS(300)); }

bool gc_push_thresholds(void) {
    uint8_t buf[24];
    int16_t mins[GC_PROBES], maxs[GC_PROBES];
    gc_lock();
    for (int i = 0; i < GC_PROBES; i++) {
        int16_t mn = gc_cfg.probes[i].min_c, mx = gc_cfg.probes[i].max_c;
        mins[i] = (mn == GC_NOVAL) ? GC_NO_PROBE : gc_display_temp(mn);
        maxs[i] = (mx == GC_NOVAL) ? GC_NO_PROBE : gc_display_temp(mx);
    }
    gc_unlock();
    bool ok = gc_ws_send(buf, gc_build_temps16(buf, GC_MSG_MINTEMP, mins));
    push_delay();
    ok &= gc_ws_send(buf, gc_build_temps16(buf, GC_MSG_MAXTEMP, maxs));
    return ok;
}

bool gc_push_name(int i) {
    uint8_t buf[20];
    gc_lock();
    size_t n = gc_build_name(buf, i, gc_cfg.probes[i].line1, gc_cfg.probes[i].line2);
    gc_unlock();
    return gc_ws_send(buf, n);
}

bool gc_push_settings(void) {
    uint8_t buf[8];
    size_t n = gc_build_settings(buf, gc_cfg.fahrenheit, gc_cfg.mute, gc_cfg.disconnect_alarm);
    return gc_ws_send(buf, n);
}

void gc_push_all(void) {
    gc_push_settings();
    push_delay();
    gc_push_thresholds();
    for (int i = 0; i < GC_PROBES; i++) {
        push_delay();
        gc_push_name(i);
    }
    if (gc_cfg.cooldown >= 0) {
        push_delay();
        uint8_t buf[8];
        gc_ws_send(buf, gc_build_cooldown(buf, (uint8_t)gc_cfg.cooldown));
    }
}

static void after_connect_task(void *arg) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    uint8_t buf[8];
    gc_ws_send(buf, gc_build_read(buf, GC_MSG_TIME_STAMP));
    push_delay();
    gc_ws_send(buf, gc_build_read(buf, GC_MSG_FIRMWARE));
    push_delay();
    gc_ws_send(buf, gc_build_read(buf, GC_MSG_WIFI_NAME));
    push_delay();
    if (gc_cfg.push_on_connect) gc_push_all();
    vTaskDelete(NULL);
}

// --------------------------------------------------------------- Handler

static void on_close(httpd_handle_t hd, int sockfd) {
    if (sockfd == s_fd) {
        s_fd = -1;
        gc_lock();
        if (gc.link == GC_LINK_WS) gc.link = GC_LINK_NONE;
        gc_unlock();
        gc_event("warn", "GrillEye getrennt");
    }
    close(sockfd);
}

static esp_err_t relay_handler(httpd_req_t *req) {
    if (req->method == HTTP_GET) {  // Handshake abgeschlossen
        int fd = httpd_req_to_sockfd(req);
        char peer[40] = "";
        int sock = fd;
        struct sockaddr_in6 addr;
        socklen_t alen = sizeof addr;
        if (getpeername(sock, (struct sockaddr *)&addr, &alen) == 0) {
            char ip[40];
            inet6_ntoa_r(addr.sin6_addr, ip, sizeof ip);
            const char *p = strncmp(ip, "::FFFF:", 7) == 0 ? ip + 7 : ip;
            snprintf(peer, sizeof peer, "%s", p);
        }
        // Pfad: /relay/<besitzer>/<seriennummer>
        char owner[24] = "", serial[24] = "";
        const char *u = req->uri;
        if (strncmp(u, "/relay/", 7) == 0) {
            const char *a = u + 7, *slash = strchr(a, '/');
            if (slash) {
                snprintf(owner, sizeof owner, "%.*s", (int)(slash - a), a);
                snprintf(serial, sizeof serial, "%s", slash + 1);
            }
        }
        s_fd = fd;
        gc_lock();
        gc.link = GC_LINK_WS;
        gc.since = gc.last_seen = (uint32_t)time(NULL);
        snprintf(gc.peer, sizeof gc.peer, "%s", peer);
        snprintf(gc.owner, sizeof gc.owner, "%s", owner);
        snprintf(gc.serial, sizeof gc.serial, "%s", serial);
        gc_unlock();
        gc_event("info", "GrillEye verbunden (%s, Seriennummer %s)", peer, serial);
        xTaskCreate(after_connect_task, "gc_init", 4096, NULL, 5, NULL);
        return ESP_OK;
    }

    httpd_ws_frame_t f = {0};
    esp_err_t e = httpd_ws_recv_frame(req, &f, 0);
    if (e != ESP_OK) return e;
    if (f.len > 0 && f.len < 512) {
        uint8_t *buf = malloc(f.len + 1);
        if (!buf) return ESP_ERR_NO_MEM;
        f.payload = buf;
        e = httpd_ws_recv_frame(req, &f, f.len);
        if (e == ESP_OK && f.type == HTTPD_WS_TYPE_BINARY) gc_handle_msg(buf, f.len);
        free(buf);
    } else if (f.type == HTTPD_WS_TYPE_CLOSE) {
        return ESP_OK;
    }
    return ESP_OK;
}

static esp_err_t fallback_handler(httpd_req_t *req) {
    gc_event("warn", "HTTP ohne WebSocket: %s", req->uri);
    httpd_resp_send_404(req);
    return ESP_OK;
}

void gc_device_server_start(void) {
    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.servercert = servercert_start;
    cfg.servercert_len = servercert_end - servercert_start;
    cfg.prvtkey_pem = prvtkey_start;
    cfg.prvtkey_len = prvtkey_end - prvtkey_start;
    cfg.port_secure = 443;
    cfg.httpd.max_open_sockets = 4;
    cfg.httpd.lru_purge_enable = true;
    cfg.httpd.uri_match_fn = httpd_uri_match_wildcard;
    cfg.httpd.close_fn = on_close;
    cfg.httpd.stack_size = 10240;
    cfg.httpd.recv_wait_timeout = 30;
    cfg.httpd.send_wait_timeout = 10;

    esp_err_t e = httpd_ssl_start(&s_server, &cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "HTTPS-Server startet nicht: %s", esp_err_to_name(e));
        return;
    }
    httpd_uri_t relay = {.uri = "/relay/*", .method = HTTP_GET, .handler = relay_handler,
                         .is_websocket = true, .handle_ws_control_frames = false};
    httpd_register_uri_handler(s_server, &relay);
    httpd_uri_t other = {.uri = "/*", .method = HTTP_GET, .handler = fallback_handler};
    httpd_register_uri_handler(s_server, &other);
    ESP_LOGI(TAG, "HTTPS-Server auf 443 bereit (für die GrillEye)");
}
