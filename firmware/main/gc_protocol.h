// GrillEye Pro+ Protokoll (WebSocket /relay und Bluetooth).
// WebSocket: 4 Byte Kennung (Nibbles der BLE-UUID) + Nutzdaten; nur Kennung = Leseanfrage.
// Quelle: App „GrillEye PRO“ 1.6.0, siehe ../protokoll-ble.md
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GC_PROBES 8
#define GC_NO_PROBE (-50)

typedef enum {
    GC_MSG_UNKNOWN = 0,
    GC_MSG_TEMP, GC_MSG_MINTEMP, GC_MSG_MAXTEMP, GC_MSG_NAMES, GC_MSG_TIMER, GC_MSG_ALARM,
    GC_MSG_TIME_STAMP, GC_MSG_LOG_LENGTH, GC_MSG_LOG, GC_MSG_COOL_DOWN, GC_MSG_SETTINGS,
    GC_MSG_RESET_LOG, GC_MSG_SIGNAL, GC_MSG_WIFI_NAME, GC_MSG_UPDATE, GC_MSG_SERIAL, GC_MSG_FIRMWARE,
    GC_MSG_COUNT
} gc_msg_t;

#define GC_TIMER_CLEAR 0x00
#define GC_TIMER_START 0x55
#define GC_TIMER_STOP  0xAA

// Alarmtypen im 8-Byte-Alarmstatus
#define GC_ALARM_BELOW 1
#define GC_ALARM_ABOVE 2
#define GC_ALARM_TIMER 4
#define GC_ALARM_READY 8

// BLE-UUIDs (16 Bit) der Characteristics
#define GC_UUID_TEMP          0xFFF4
#define GC_UUID_WIFI_NETWORKS 0xFFE5
#define GC_UUID_PASSWORD      0xFFE2
#define GC_UUID_MOBILE_NAME   0xFFD4
#define GC_UUID_TIME_STAMP    0xFFD1
#define GC_UUID_DEVICE_IP     0xFFE6
#define GC_UUID_CONNECTED_WIFI 0xFFE4

const uint8_t *gc_msg_id(gc_msg_t t);          // 4 Byte
gc_msg_t gc_msg_kind(const uint8_t *msg, size_t len);
const char *gc_msg_name(gc_msg_t t);

// Hilfen zum Bauen; out muss groß genug sein, Rückgabe = Länge
size_t gc_build_temps16(uint8_t *out, gc_msg_t id, const int16_t v[GC_PROBES]);     // 4 + 16
size_t gc_build_name(uint8_t *out, int probe, const char *line1, const char *line2); // 4 + 13
size_t gc_build_timer(uint8_t *out, int probe, uint8_t cmd, uint32_t seconds);       // 4 + 6
size_t gc_build_settings(uint8_t *out, bool fahrenheit, bool mute, bool disconnect); // 4 + 3
size_t gc_build_alarm_ack(uint8_t *out, int probe);                                  // 4 + 8
size_t gc_build_time_stamp(uint8_t *out);                                            // 4 + 4
size_t gc_build_cooldown(uint8_t *out, uint8_t value);                               // 4 + 1
size_t gc_build_read(uint8_t *out, gc_msg_t id);                                     // 4

// Nutzdaten ohne Kennung (für Bluetooth)
void gc_name_payload(uint8_t out[13], int probe, const char *line1, const char *line2);

uint32_t gc_device_seconds_now(void);   // Sekunden seit 2000-01-01 Ortszeit, wie die App
int gc_c_to_f(int c);
const char *gc_alarm_key(uint8_t code); // "below" | "above" | "timer" | "ready" | NULL
const char *gc_alarm_text(const char *key);
