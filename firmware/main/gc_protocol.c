#include "gc_protocol.h"

#include <ctype.h>
#include <string.h>
#include <time.h>

static const uint8_t IDS[GC_MSG_COUNT][4] = {
    [GC_MSG_TEMP]       = {15, 15, 15, 4},
    [GC_MSG_MINTEMP]    = {15, 15, 15, 3},
    [GC_MSG_MAXTEMP]    = {15, 15, 15, 2},
    [GC_MSG_NAMES]      = {15, 15, 15, 1},
    [GC_MSG_TIMER]      = {15, 15, 15, 5},
    [GC_MSG_ALARM]      = {15, 15, 15, 6},
    [GC_MSG_TIME_STAMP] = {15, 15, 13, 1},
    [GC_MSG_LOG_LENGTH] = {15, 15, 13, 2},
    [GC_MSG_LOG]        = {15, 15, 13, 3},
    [GC_MSG_COOL_DOWN]  = {15, 15, 13, 5},
    [GC_MSG_SETTINGS]   = {15, 15, 13, 6},
    [GC_MSG_RESET_LOG]  = {15, 15, 13, 0},
    [GC_MSG_SIGNAL]     = {15, 15, 14, 3},
    [GC_MSG_WIFI_NAME]  = {15, 15, 14, 4},
    [GC_MSG_UPDATE]     = {15, 15, 14, 5},
    [GC_MSG_SERIAL]     = {2, 10, 2, 5},
    [GC_MSG_FIRMWARE]   = {2, 10, 2, 6},
};

static const char *NAMES[GC_MSG_COUNT] = {
    "UNBEKANNT", "TEMP", "MINTEMP", "MAXTEMP", "NAMES", "TIMER", "ALARM", "TIME_STAMP",
    "LOG_LENGTH", "LOG", "COOL_DOWN", "SETTINGS", "RESET_LOG", "SIGNAL", "WIFI_NAME",
    "UPDATE", "SERIAL", "FIRMWARE",
};

const uint8_t *gc_msg_id(gc_msg_t t) { return IDS[t]; }

gc_msg_t gc_msg_kind(const uint8_t *msg, size_t len) {
    if (len < 4) return GC_MSG_UNKNOWN;
    for (int t = 1; t < GC_MSG_COUNT; t++)
        if (memcmp(msg, IDS[t], 4) == 0) return (gc_msg_t)t;
    return GC_MSG_UNKNOWN;
}

const char *gc_msg_name(gc_msg_t t) { return (t >= 0 && t < GC_MSG_COUNT) ? NAMES[t] : "?"; }

static size_t put_id(uint8_t *out, gc_msg_t id) {
    memcpy(out, IDS[id], 4);
    return 4;
}

size_t gc_build_read(uint8_t *out, gc_msg_t id) { return put_id(out, id); }

size_t gc_build_temps16(uint8_t *out, gc_msg_t id, const int16_t v[GC_PROBES]) {
    size_t n = put_id(out, id);
    for (int i = 0; i < GC_PROBES; i++) {
        out[n++] = (uint8_t)(v[i] & 0xFF);
        out[n++] = (uint8_t)((v[i] >> 8) & 0xFF);
    }
    return n;
}

static void six(char *dst, const char *src) {
    int j = 0;
    for (int i = 0; src && src[i] && j < 6; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 32 && c < 127) dst[j++] = (char)toupper(c);
    }
    while (j < 6) dst[j++] = ' ';
}

void gc_name_payload(uint8_t out[13], int probe, const char *l1, const char *l2) {
    out[0] = (uint8_t)(probe + 1);
    bool empty = true;
    for (const char *p = l1; p && *p; p++) if (*p != ' ') empty = false;
    for (const char *p = l2; p && *p; p++) if (*p != ' ') empty = false;
    if (empty) {
        memcpy(out + 1, "NO    PRESET", 12);
    } else {
        six((char *)out + 1, l1);
        six((char *)out + 7, l2);
    }
}

size_t gc_build_name(uint8_t *out, int probe, const char *l1, const char *l2) {
    size_t n = put_id(out, GC_MSG_NAMES);
    gc_name_payload(out + n, probe, l1, l2);
    return n + 13;
}

size_t gc_build_timer(uint8_t *out, int probe, uint8_t cmd, uint32_t s) {
    size_t n = put_id(out, GC_MSG_TIMER);
    out[n++] = (uint8_t)(probe + 1);
    out[n++] = cmd;
    out[n++] = s & 0xFF; out[n++] = (s >> 8) & 0xFF; out[n++] = (s >> 16) & 0xFF; out[n++] = (s >> 24) & 0xFF;
    return n;
}

size_t gc_build_settings(uint8_t *out, bool f, bool mute, bool disc) {
    size_t n = put_id(out, GC_MSG_SETTINGS);
    out[n++] = f ? 0xFF : 0;
    out[n++] = mute ? 0xFF : 0;
    out[n++] = disc ? 0xFF : 0;
    return n;
}

size_t gc_build_alarm_ack(uint8_t *out, int probe) {
    size_t n = put_id(out, GC_MSG_ALARM);
    for (int i = 0; i < GC_PROBES; i++) out[n++] = (i == probe) ? 0x00 : 0x80;
    return n;
}

uint32_t gc_device_seconds_now(void) {
    struct tm t2000 = {.tm_year = 100, .tm_mon = 0, .tm_mday = 1, .tm_isdst = -1};
    time_t base = mktime(&t2000);  // Mitternacht Ortszeit, wie SimpleDateFormat in der App
    time_t now = time(NULL);
    return now > base ? (uint32_t)(now - base) : 0;
}

size_t gc_build_time_stamp(uint8_t *out) {
    size_t n = put_id(out, GC_MSG_TIME_STAMP);
    uint32_t s = gc_device_seconds_now();
    out[n++] = s & 0xFF; out[n++] = (s >> 8) & 0xFF; out[n++] = (s >> 16) & 0xFF; out[n++] = (s >> 24) & 0xFF;
    return n;
}

size_t gc_build_cooldown(uint8_t *out, uint8_t v) {
    size_t n = put_id(out, GC_MSG_COOL_DOWN);
    out[n++] = v;
    return n;
}

int gc_c_to_f(int c) { return (c * 9 + (c >= 0 ? 2 : -2)) / 5 + 32; }

const char *gc_alarm_key(uint8_t code) {
    switch (code) {
        case GC_ALARM_BELOW: return "below";
        case GC_ALARM_ABOVE: return "above";
        case GC_ALARM_TIMER: return "timer";
        case GC_ALARM_READY: return "ready";
        default: return code ? "other" : NULL;
    }
}

const char *gc_alarm_text(const char *key) {
    if (!key) return "";
    if (!strcmp(key, "below")) return "unter dem Bereich";
    if (!strcmp(key, "above")) return "über dem Bereich";
    if (!strcmp(key, "timer")) return "Timer abgelaufen";
    if (!strcmp(key, "ready")) return "Ziel erreicht – fertig";
    return "Alarm";
}
