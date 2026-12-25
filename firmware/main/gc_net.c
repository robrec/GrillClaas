// WLAN: eigener Access Point „GrillClaas“ für die GrillEye + Client im Heimnetz.
// Dazu ein kleiner DNS-Server, der im eigenen WLAN jeden Namen auf den ESP zeigen lässt.
#include <string.h>
#include <sys/socket.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "gc_state.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "nvs_flash.h"

static const char *TAG = "gc_net";
#define AP_SSID "GrillClaas"
#define AP_IP "192.168.5.1"

static esp_netif_t *s_ap, *s_sta;
static bool s_sta_up;

bool gc_sta_connected(void) { return s_sta_up; }

void gc_sta_ip(char *out, size_t len) {
    esp_netif_ip_info_t ip;
    if (s_sta && esp_netif_get_ip_info(s_sta, &ip) == ESP_OK && ip.ip.addr)
        snprintf(out, len, IPSTR, IP2STR(&ip.ip));
    else
        snprintf(out, len, "-");
}

// ------------------------------------------------------------- DNS-Server
// Beantwortet im AP jede A-Anfrage mit der eigenen Adresse. So findet die
// GrillEye api.grilleye.com, ohne dass am Router etwas eingestellt werden muss.

typedef struct __attribute__((packed)) {
    uint16_t id, flags, qd, an, ns, ar;
} dns_header_t;

static void dns_task(void *arg) {
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in bind_addr = {.sin_family = AF_INET, .sin_port = htons(53),
                                    .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (sock < 0 || bind(sock, (struct sockaddr *)&bind_addr, sizeof bind_addr) < 0) {
        ESP_LOGE(TAG, "DNS-Server startet nicht");
        if (sock >= 0) close(sock);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "DNS-Server bereit (antwortet mit %s)", AP_IP);
    uint8_t buf[512];
    while (1) {
        struct sockaddr_in from;
        socklen_t flen = sizeof from;
        int n = recvfrom(sock, buf, sizeof buf, 0, (struct sockaddr *)&from, &flen);
        if (n < (int)sizeof(dns_header_t) + 5) continue;
        dns_header_t *h = (dns_header_t *)buf;
        if (ntohs(h->qd) != 1 || (ntohs(h->flags) & 0x8000)) continue;

        // Name überspringen, Typ und Klasse lesen
        int pos = sizeof(dns_header_t);
        char name[128] = "";
        size_t nl = 0;
        while (pos < n && buf[pos]) {
            int l = buf[pos++];
            if (l > 63 || pos + l > n) break;
            if (nl + l + 1 < sizeof name) {
                if (nl) name[nl++] = '.';
                memcpy(name + nl, buf + pos, l);
                nl += l;
                name[nl] = 0;
            }
            pos += l;
        }
        pos++;  // Nullbyte
        if (pos + 4 > n) continue;
        uint16_t qtype = (buf[pos] << 8) | buf[pos + 1];
        int qend = pos + 4;
        if (qtype != 1) {  // nur A beantworten, sonst „kein Fehler, keine Antwort“
            h->flags = htons(0x8180);
            h->an = 0;
            sendto(sock, buf, qend, 0, (struct sockaddr *)&from, flen);
            continue;
        }
        if (qend + 16 > (int)sizeof buf) continue;
        h->flags = htons(0x8580);  // Antwort, autoritativ
        h->an = htons(1);
        h->ns = h->ar = 0;
        uint8_t *a = buf + qend;
        *a++ = 0xC0; *a++ = 0x0C;            // Zeiger auf den Namen in der Frage
        *a++ = 0; *a++ = 1;                  // Typ A
        *a++ = 0; *a++ = 1;                  // Klasse IN
        *a++ = 0; *a++ = 0; *a++ = 0; *a++ = 30;  // TTL 30 s
        *a++ = 0; *a++ = 4;                  // Länge
        uint32_t ip = ipaddr_addr(AP_IP);
        memcpy(a, &ip, 4);
        a += 4;
        sendto(sock, buf, a - buf, 0, (struct sockaddr *)&from, flen);
        ESP_LOGD(TAG, "DNS: %s -> %s", name, AP_IP);
    }
}

// ----------------------------------------------------------------- Ereignisse

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT) {
        switch (id) {
            case WIFI_EVENT_STA_START:
                esp_wifi_connect();
                break;
            case WIFI_EVENT_STA_DISCONNECTED:
                s_sta_up = false;
                vTaskDelay(pdMS_TO_TICKS(3000));
                esp_wifi_connect();
                break;
            case WIFI_EVENT_AP_STACONNECTED: {
                wifi_event_ap_staconnected_t *e = data;
                gc_event("info", "Gerät im WLAN GrillClaas: %02x:%02x:%02x:%02x:%02x:%02x",
                         e->mac[0], e->mac[1], e->mac[2], e->mac[3], e->mac[4], e->mac[5]);
                break;
            }
            default:
                break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        s_sta_up = true;
        ESP_LOGI(TAG, "Heimnetz-IP: " IPSTR, IP2STR(&e->ip_info.ip));
        gc_event("info", "Im Heimnetz unter " IPSTR " erreichbar", IP2STR(&e->ip_info.ip));
        esp_sntp_stop();
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_init();
    }
}

void gc_net_start(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_ap = esp_netif_create_default_wifi_ap();
    s_sta = esp_netif_create_default_wifi_sta();

    // Festes Netz 192.168.5.0/24 für die GrillEye, der ESP ist dort DNS und Gateway
    esp_netif_dhcps_stop(s_ap);
    esp_netif_ip_info_t ap_ip = {0};
    ap_ip.ip.addr = ipaddr_addr(AP_IP);
    ap_ip.gw.addr = ipaddr_addr(AP_IP);
    ap_ip.netmask.addr = ipaddr_addr("255.255.255.0");
    esp_netif_set_ip_info(s_ap, &ap_ip);
    esp_netif_dns_info_t dns = {.ip.u_addr.ip4.addr = ipaddr_addr(AP_IP), .ip.type = ESP_IPADDR_TYPE_V4};
    esp_netif_set_dns_info(s_ap, ESP_NETIF_DNS_MAIN, &dns);
    uint8_t dns_offer = 1;
    esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &dns_offer, sizeof dns_offer);
    esp_netif_dhcps_start(s_ap);

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL, NULL));

    wifi_config_t ap = {0};
    snprintf((char *)ap.ap.ssid, sizeof ap.ap.ssid, AP_SSID);
    ap.ap.ssid_len = strlen(AP_SSID);
    ap.ap.channel = 6;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    strncpy((char *)ap.ap.password, gc_cfg.ap_pass, sizeof ap.ap.password - 1);
    if (strlen(gc_cfg.ap_pass) < 8) ap.ap.authmode = WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    if (gc_cfg.sta_ssid[0]) {
        wifi_config_t sta = {0};
        strncpy((char *)sta.sta.ssid, gc_cfg.sta_ssid, sizeof sta.sta.ssid - 1);
        strncpy((char *)sta.sta.password, gc_cfg.sta_pass, sizeof sta.sta.password - 1);
        sta.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
    }
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);

    setenv("TZ", gc_cfg.tz, 1);
    tzset();

    xTaskCreate(dns_task, "gc_dns", 4096, NULL, 5, NULL);

    mdns_init();
    mdns_hostname_set(gc_cfg.hostname);
    mdns_instance_name_set("GrillClaas");
    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    ESP_LOGI(TAG, "WLAN bereit: AP „%s“, Heimnetz „%s“, Name %s.local",
             AP_SSID, gc_cfg.sta_ssid[0] ? gc_cfg.sta_ssid : "(keins)", gc_cfg.hostname);
}
