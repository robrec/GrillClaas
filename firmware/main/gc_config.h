// Einstellungen, als JSON im NVS gespeichert.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gc_protocol.h"

#define GC_NOVAL INT16_MIN  // „nicht gesetzt“ für Grenzwerte

typedef struct {
    char label[32];
    char line1[8];
    char line2[8];
    int16_t min_c;  // GC_NOVAL = aus
    int16_t max_c;
} gc_probe_cfg_t;

typedef struct {
    gc_probe_cfg_t probes[GC_PROBES];
    bool fahrenheit, mute, disconnect_alarm;
    int cooldown;  // -1 = nicht senden
    bool push_on_connect;

    // Benachrichtigungen (ntfy)
    bool notify_enabled;
    char notify_url[160];
    char notify_token[96];
    char notify_priority[12];
    int offline_s, approach_c, battery_low;

    // System
    char sta_ssid[33];
    char sta_pass[65];
    char ap_pass[65];       // WLAN „GrillClaas“ für die GrillEye
    char ui_pass[33];       // leer = Weboberfläche ohne Passwort
    char tz[48];            // POSIX-TZ, z. B. CET-1CEST,M3.5.0,M10.5.0/3
    char hostname[33];
    bool ble_fallback;      // Temperaturen per Bluetooth, wenn das WLAN der GrillEye ausfällt
    uint8_t grill_addr[6];  // BLE-Adresse der gekoppelten GrillEye
    uint8_t grill_addr_type;
    bool grill_known;
} gc_config_t;

extern gc_config_t gc_cfg;

void gc_config_load(void);
void gc_config_save(void);
// Owner-ID für FFD4 (":" + 12 Hex der eigenen MAC), max. 20 Byte
const char *gc_owner_id(void);
