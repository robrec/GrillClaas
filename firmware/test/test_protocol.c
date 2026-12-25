// Vergleicht die C-Bytes mit denen der geprüften Python-Fassung.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gc_protocol.h"

static int fails;
static void eq(const char *name, const uint8_t *got, size_t n, const char *want_hex) {
    char hex[256]; size_t p = 0;
    for (size_t i = 0; i < n; i++) p += snprintf(hex + p, sizeof hex - p, i ? " %02x" : "%02x", got[i]);
    if (strcmp(hex, want_hex)) { printf("FEHLER %s\n  ist:  %s\n  soll: %s\n", name, hex, want_hex); fails++; }
    else printf("ok  %-22s %s\n", name, hex);
}

int main(void) {
    uint8_t b[64]; size_t n;
    int16_t t[8] = {57, GC_NO_PROBE, GC_NO_PROBE, GC_NO_PROBE, GC_NO_PROBE, GC_NO_PROBE, GC_NO_PROBE, GC_NO_PROBE};
    n = gc_build_temps16(b, GC_MSG_MAXTEMP, t);
    eq("MAXTEMP 57", b, n, "0f 0f 0f 02 39 00 ce ff ce ff ce ff ce ff ce ff ce ff ce ff");

    n = gc_build_name(b, 0, "beef", "m rare");
    eq("NAMES BEEF M RARE", b, n, "0f 0f 0f 01 01 42 45 45 46 20 20 4d 20 52 41 52 45");
    n = gc_build_name(b, 1, "", "");
    eq("NAMES leer", b, n, "0f 0f 0f 01 02 4e 4f 20 20 20 20 50 52 45 53 45 54");

    n = gc_build_timer(b, 0, GC_TIMER_START, 600);
    eq("TIMER start 10min", b, n, "0f 0f 0f 05 01 55 58 02 00 00");
    n = gc_build_timer(b, 7, GC_TIMER_CLEAR, 0);
    eq("TIMER clear P8", b, n, "0f 0f 0f 05 08 00 00 00 00 00");

    n = gc_build_settings(b, true, false, false);
    eq("SETTINGS °F", b, n, "0f 0f 0d 06 ff 00 00");
    n = gc_build_alarm_ack(b, 0);
    eq("ALARM ack P1", b, n, "0f 0f 0f 06 00 80 80 80 80 80 80 80");
    n = gc_build_read(b, GC_MSG_FIRMWARE);
    eq("FIRMWARE lesen", b, n, "02 0a 02 06");
    n = gc_build_cooldown(b, 30);
    eq("COOL_DOWN 30", b, n, "0f 0f 0d 05 1e");

    // Erkennung
    const uint8_t temp_msg[] = {15,15,15,4, 0x18,0,0x29,0, 0xce,0xff,0xce,0xff,0xce,0xff,0xce,0xff,
                                0xce,0xff,0xce,0xff,0xce,0xff, 4,3,0x23,0};
    assert(gc_msg_kind(temp_msg, sizeof temp_msg) == GC_MSG_TEMP);
    printf("ok  %-22s %s\n", "TEMP erkannt", gc_msg_name(gc_msg_kind(temp_msg, sizeof temp_msg)));
    assert(gc_msg_kind((const uint8_t *)"\x01\x02\x03\x04", 4) == GC_MSG_UNKNOWN);

    assert(gc_c_to_f(0) == 32 && gc_c_to_f(100) == 212 && gc_c_to_f(57) == 135);
    printf("ok  %-22s 0->32 100->212 57->135\n", "C nach F");
    assert(!strcmp(gc_alarm_text(gc_alarm_key(8)), "Ziel erreicht – fertig"));
    printf("ok  %-22s\n", "Alarmtexte");

    printf(fails ? "\n%d Test(s) fehlgeschlagen\n" : "\nalle Tests bestanden\n", fails);
    return fails != 0;
}
