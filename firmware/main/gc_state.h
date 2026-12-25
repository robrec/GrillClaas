// Gemeinsamer Zustand: Messwerte, Verlauf, Alarme, Ereignisse.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "gc_config.h"

#define GC_HIST_SECONDS 5       // Abstand der Verlaufspunkte
#define GC_EVENTS 24
#define GC_RAW 60
#define GC_RAW_HEX 72

typedef struct {
    uint32_t ts;                 // Unixzeit
    int16_t v[GC_PROBES];        // °C, GC_NOVAL = kein Fühler
} gc_sample_t;

typedef struct {
    uint32_t ts;
    char level[8];               // info | warn | alarm
    char text[120];
} gc_event_t;

typedef struct {
    uint32_t ts;
    char dir;                    // '>' zum Gerät, '<' vom Gerät
    char kind[12];
    char hex[GC_RAW_HEX];
} gc_raw_t;

typedef enum { GC_LINK_NONE = 0, GC_LINK_WS, GC_LINK_BLE } gc_link_t;

typedef struct {
    int state;                   // 0 aus, 1 läuft, 2 pausiert, 3 abgelaufen
    uint32_t end;                // Unixzeit
    uint32_t remaining;
} gc_timer_t;

typedef struct {
    SemaphoreHandle_t lock;

    gc_link_t link;
    char peer[40];
    char serial[24];
    char owner[24];
    char firmware[24];
    char wifi_name[36];
    uint32_t since, last_seen;

    int16_t temps[GC_PROBES];
    int battery, signal, preset_state;
    const char *alarms[GC_PROBES];   // NULL oder Schlüssel aus gc_alarm_key
    gc_timer_t timers[GC_PROBES];

    gc_sample_t *hist;               // Ringpuffer im PSRAM
    size_t hist_cap, hist_count, hist_head;
    uint32_t last_sample;

    gc_event_t events[GC_EVENTS];
    int event_count;
    gc_raw_t raw[GC_RAW];
    int raw_count;

    bool flag_offline, flag_battery;
    bool flag_approach[GC_PROBES], flag_unplug[GC_PROBES];

    // Kopplung per Bluetooth
    char pair_status[80];
    bool pair_busy;
} gc_state_t;

extern gc_state_t gc;

void gc_state_init(void);
void gc_lock(void);
void gc_unlock(void);

void gc_event(const char *level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void gc_raw_add(char dir, const char *kind, const uint8_t *data, size_t len);
void gc_hist_add(const int16_t v[GC_PROBES], uint32_t ts);

// Verarbeitet eine Nachricht vom Gerät (WebSocket-Format, mit 4-Byte-Kennung)
void gc_handle_msg(const uint8_t *msg, size_t len);
// Temperaturen aus dem Bluetooth-Notbetrieb (20-Byte-Paket von FFF4)
void gc_handle_ble_temp(const uint8_t *payload, size_t len);

void gc_notify(const char *title, const char *text, const char *priority);
void gc_check_alarms(const int16_t prev[GC_PROBES]);
int16_t gc_display_temp(int16_t c);   // rechnet in die Anzeige-Einheit um
