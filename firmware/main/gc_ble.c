// Bluetooth (NimBLE, nur Central):
//  1. Koppeln: GrillEye suchen, WLAN-Zugang und Besitzer-ID setzen (wie die App).
//  2. Notbetrieb: Temperaturen über FFF4 lesen, wenn das Gerät nicht per WLAN da ist.
#include <stdarg.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "gc_state.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "gc_ble";
#define DEV_NAME "GrillEye2"

enum { JOB_NONE = 0, JOB_PAIR, JOB_FALLBACK };

static int s_job = JOB_NONE;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static bool s_ready;

// Handles der gesuchten Characteristics
static uint16_t h_temp, h_wifi, h_pass, h_mobile, h_time, h_ip, h_wifiname;
static int s_net_index, s_net_count;
static char s_found_ssid[36];

static void set_status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    gc_lock();
    vsnprintf(gc.pair_status, sizeof gc.pair_status, fmt, ap);
    gc_unlock();
    va_end(ap);
    ESP_LOGI(TAG, "%s", gc.pair_status);
}

bool gc_ble_busy(void) { return s_job != JOB_NONE; }

static void finish(const char *msg, bool ok) {
    if (msg) set_status("%s", msg);
    if (!ok && msg) gc_event("warn", "Kopplung: %s", msg);
    s_job = JOB_NONE;
    gc_lock();
    gc.pair_busy = false;
    gc_unlock();
}

static void disconnect_now(void) {
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
}

// ----------------------------------------------------------- Notifications

static int on_notify(uint16_t conn, const struct ble_gap_event *ev) {
    uint16_t handle = ev->notify_rx.attr_handle;
    struct os_mbuf *om = ev->notify_rx.om;
    uint16_t len = OS_MBUF_PKTLEN(om);
    uint8_t buf[32];
    if (len > sizeof buf) len = sizeof buf;
    ble_hs_mbuf_to_flat(om, buf, len, NULL);

    if (handle == h_temp && len >= 16) {
        gc_lock();
        if (gc.link != GC_LINK_WS) {  // WLAN hat Vorrang
            gc.link = GC_LINK_BLE;
            snprintf(gc.peer, sizeof gc.peer, "Bluetooth");
            gc_unlock();
            gc_handle_ble_temp(buf, len);
            gc_raw_add('<', "TEMP-BLE", buf, len);
        } else {
            gc_unlock();
        }
        return 0;
    }
    if (handle == h_wifi && s_job == JOB_PAIR) {
        if (s_net_count == 0) {  // Antwort auf die Suche: [FF, Anzahl, ...]
            s_net_count = buf[1];
            s_net_index = 1;
            set_status("%d WLAN-Netze gefunden, suche „%s“ …", s_net_count, gc_cfg.sta_ssid);
            uint8_t req = (uint8_t)s_net_index;
            ble_gattc_write_flat(s_conn, h_wifi, &req, 1, NULL, NULL);
        } else {
            // [Index, Signal, Typ, Name...]
            char ssid[24] = "";
            for (int i = 3; i < len && buf[i] && i - 3 < (int)sizeof ssid - 1; i++) ssid[i - 3] = (char)buf[i];
            // Der Name kann im 20-Byte-Paket abgeschnitten sein: Präfix-Vergleich
            if (ssid[0] && strncmp(gc_cfg.sta_ssid, ssid, strlen(ssid)) == 0) {
                snprintf(s_found_ssid, sizeof s_found_ssid, "%s", ssid);
                set_status("Netz %d gefunden, sende Passwort …", buf[0]);
                uint8_t pw[80];
                size_t pl = strlen(gc_cfg.sta_pass);
                if (pl > sizeof pw - 2) pl = sizeof pw - 2;
                pw[0] = buf[0];
                pw[1] = (uint8_t)pl;
                memcpy(pw + 2, gc_cfg.sta_pass, pl);
                ble_gattc_write_flat(s_conn, h_pass, pw, pl + 2, NULL, NULL);
                memset(pw, 0, sizeof pw);
            } else if (++s_net_index <= s_net_count) {
                uint8_t req = (uint8_t)s_net_index;
                ble_gattc_write_flat(s_conn, h_wifi, &req, 1, NULL, NULL);
            } else {
                finish("WLAN nicht in der Liste der GrillEye", false);
                disconnect_now();
            }
        }
        return 0;
    }
    if (handle == h_pass && s_job == JOB_PAIR) {
        if (len >= 2 && buf[1] == 1) {
            set_status("Passwort angenommen, setze Besitzer …");
            const char *owner = gc_owner_id();
            ble_gattc_write_flat(s_conn, h_mobile, owner, strlen(owner), NULL, NULL);
            vTaskDelay(pdMS_TO_TICKS(500));
            ble_gattc_write_flat(s_conn, h_mobile, "GrillClaas", 10, NULL, NULL);
            vTaskDelay(pdMS_TO_TICKS(500));
            uint8_t ts[4];
            uint32_t s = gc_device_seconds_now();
            ts[0] = s; ts[1] = s >> 8; ts[2] = s >> 16; ts[3] = s >> 24;
            ble_gattc_write_flat(s_conn, h_time, ts, 4, NULL, NULL);
            gc_cfg.grill_known = true;
            gc_config_save();
            gc_event("info", "GrillEye gekoppelt: WLAN „%s“, Besitzer gesetzt", s_found_ssid);
            finish("Fertig. Die GrillEye verbindet sich jetzt mit GrillClaas.", true);
            vTaskDelay(pdMS_TO_TICKS(1000));
            disconnect_now();
        } else {
            finish("GrillEye lehnt das WLAN-Passwort ab", false);
            disconnect_now();
        }
        return 0;
    }
    return 0;
}

// -------------------------------------------------------------- Suche

static int on_disc_chr(uint16_t conn, const struct ble_gatt_error *err,
                       const struct ble_gatt_chr *chr, void *arg) {
    if (err->status == 0 && chr) {
        uint16_t u = ble_uuid_u16(&chr->uuid.u);
        switch (u) {
            case GC_UUID_TEMP: h_temp = chr->val_handle; break;
            case GC_UUID_WIFI_NETWORKS: h_wifi = chr->val_handle; break;
            case GC_UUID_PASSWORD: h_pass = chr->val_handle; break;
            case GC_UUID_MOBILE_NAME: h_mobile = chr->val_handle; break;
            case GC_UUID_TIME_STAMP: h_time = chr->val_handle; break;
            case GC_UUID_DEVICE_IP: h_ip = chr->val_handle; break;
            case GC_UUID_CONNECTED_WIFI: h_wifiname = chr->val_handle; break;
            default: break;
        }
        return 0;
    }
    if (err->status != BLE_HS_EDONE) {
        finish("Dienste der GrillEye nicht lesbar", false);
        disconnect_now();
        return 0;
    }

    // CCCD liegt bei dieser Firmware direkt hinter dem Wert
    uint8_t on[2] = {1, 0};
    if (s_job == JOB_FALLBACK) {
        if (!h_temp) { finish(NULL, false); disconnect_now(); return 0; }
        ble_gattc_write_flat(conn, h_temp + 1, on, 2, NULL, NULL);
        gc_event("info", "Bluetooth-Notbetrieb aktiv");
        return 0;
    }
    if (!h_wifi || !h_pass || !h_mobile) {
        finish("Erwartete Characteristics fehlen", false);
        disconnect_now();
        return 0;
    }
    set_status("Verbunden, frage WLAN-Netze ab …");
    ble_gattc_write_flat(conn, h_wifi + 1, on, 2, NULL, NULL);   // Notify an
    vTaskDelay(pdMS_TO_TICKS(200));
    ble_gattc_write_flat(conn, h_pass + 1, on, 2, NULL, NULL);
    vTaskDelay(pdMS_TO_TICKS(200));
    s_net_count = 0;
    uint8_t scan = 0;
    ble_gattc_write_flat(conn, h_wifi, &scan, 1, NULL, NULL);     // 0 = Suche starten
    return 0;
}

static int on_gap(struct ble_gap_event *ev, void *arg) {
    switch (ev->type) {
        case BLE_GAP_EVENT_DISC: {
            struct ble_hs_adv_fields f;
            if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data)) return 0;
            bool match = false;
            if (f.name && f.name_len >= strlen(DEV_NAME) && !memcmp(f.name, DEV_NAME, strlen(DEV_NAME)))
                match = true;
            if (gc_cfg.grill_known && !memcmp(ev->disc.addr.val, gc_cfg.grill_addr, 6)) match = true;
            if (!match) return 0;
            ble_gap_disc_cancel();
            memcpy(gc_cfg.grill_addr, ev->disc.addr.val, 6);
            gc_cfg.grill_addr_type = ev->disc.addr.type;
            set_status("GrillEye gefunden, verbinde …");
            ble_gap_connect(BLE_OWN_ADDR_PUBLIC, &ev->disc.addr, 10000, NULL, on_gap, NULL);
            return 0;
        }
        case BLE_GAP_EVENT_DISC_COMPLETE:
            if (s_conn == BLE_HS_CONN_HANDLE_NONE && s_job != JOB_NONE) {
                if (s_job == JOB_PAIR) finish("Keine GrillEye in Reichweite (ist sie eingeschaltet?)", false);
                else s_job = JOB_NONE;
            }
            return 0;
        case BLE_GAP_EVENT_CONNECT:
            if (ev->connect.status == 0) {
                s_conn = ev->connect.conn_handle;
                h_temp = h_wifi = h_pass = h_mobile = h_time = h_ip = h_wifiname = 0;
                ble_gattc_disc_all_chrs(s_conn, 1, 0xFFFF, on_disc_chr, NULL);
            } else {
                s_conn = BLE_HS_CONN_HANDLE_NONE;
                finish("Verbindung zur GrillEye fehlgeschlagen", false);
            }
            return 0;
        case BLE_GAP_EVENT_DISCONNECT:
            s_conn = BLE_HS_CONN_HANDLE_NONE;
            gc_lock();
            if (gc.link == GC_LINK_BLE) gc.link = GC_LINK_NONE;
            gc_unlock();
            if (s_job == JOB_PAIR) finish(NULL, false);
            else s_job = JOB_NONE;
            return 0;
        case BLE_GAP_EVENT_NOTIFY_RX:
            return on_notify(ev->notify_rx.conn_handle, ev);
        default:
            return 0;
    }
}

static void start_scan(int ms) {
    struct ble_gap_disc_params p = {.itvl = 0, .window = 0, .filter_policy = 0, .limited = 0,
                                    .passive = 0, .filter_duplicates = 1};
    uint8_t own;
    ble_hs_id_infer_auto(0, &own);
    ble_gap_disc(own, ms, &p, on_gap, NULL);
}

void gc_ble_pair_start(void) {
    if (!s_ready) { set_status("Bluetooth noch nicht bereit"); return; }
    if (!gc_cfg.sta_ssid[0]) { set_status("Erst das Heimnetz-WLAN in den Einstellungen setzen"); return; }
    s_job = JOB_PAIR;
    gc_lock();
    gc.pair_busy = true;
    gc_unlock();
    set_status("Suche GrillEye …");
    start_scan(20000);
}

// Notbetrieb: alle 30 s prüfen, ob das Gerät per WLAN da ist; sonst per Bluetooth holen
static void fallback_task(void *arg) {
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(30000));
        if (!gc_cfg.ble_fallback || !gc_cfg.grill_known || !s_ready) continue;
        if (s_job != JOB_NONE || s_conn != BLE_HS_CONN_HANDLE_NONE) continue;
        uint32_t last;
        gc_link_t link;
        gc_lock();
        last = gc.last_seen;
        link = gc.link;
        gc_unlock();
        if (link == GC_LINK_WS) continue;
        if (last && (uint32_t)time(NULL) - last < 60) continue;
        ESP_LOGI(TAG, "kein WLAN-Kontakt, versuche Bluetooth");
        s_job = JOB_FALLBACK;
        start_scan(10000);
    }
}

static void on_sync(void) {
    ble_hs_util_ensure_addr(0);
    s_ready = true;
    ESP_LOGI(TAG, "Bluetooth bereit");
}

static void host_task(void *param) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void gc_ble_start(void) {
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE startet nicht");
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_svc_gap_init();
    ble_svc_gap_device_name_set("GrillClaas");
    nimble_port_freertos_init(host_task);
    xTaskCreate(fallback_task, "gc_ble_fb", 4096, NULL, 4, NULL);
}
