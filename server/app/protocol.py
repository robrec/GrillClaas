"""GrillEye Pro+ Protokoll über die WebSocket-Verbindung (/relay).

Jede Nachricht: 4 Byte Kennung (Nibbles der BLE-UUID, z. B. FFF4 -> 0F 0F 0F 04) + Nutzdaten.
Nur die Kennung = Leseanfrage. Antworten tragen dieselbe Kennung.
Quelle: App „GrillEye PRO“ 1.6.0 (UUIDS, ByteArrayBuilderKt, WebSocketsRepositoryImpl).
"""
from __future__ import annotations

import struct
import time
from datetime import datetime

NO_PROBE = -50
PROBES = 8

TEMP = bytes([15, 15, 15, 4])
MINTEMP = bytes([15, 15, 15, 3])
MAXTEMP = bytes([15, 15, 15, 2])
NAMES = bytes([15, 15, 15, 1])
TIMER = bytes([15, 15, 15, 5])
ALARM = bytes([15, 15, 15, 6])
TIME_STAMP = bytes([15, 15, 13, 1])
LOG_LENGTH = bytes([15, 15, 13, 2])
LOG = bytes([15, 15, 13, 3])
COOL_DOWN = bytes([15, 15, 13, 5])
SETTINGS = bytes([15, 15, 13, 6])
RESET_LOG = bytes([15, 15, 13, 0])
SIGNAL = bytes([15, 15, 14, 3])
WIFI_NAME = bytes([15, 15, 14, 4])
UPDATE = bytes([15, 15, 14, 5])
SERIAL = bytes([2, 10, 2, 5])
FIRMWARE = bytes([2, 10, 2, 6])

NAMES_BY_ID = {
    TEMP: "TEMP", MINTEMP: "MINTEMP", MAXTEMP: "MAXTEMP", NAMES: "NAMES", TIMER: "TIMER",
    ALARM: "ALARM", TIME_STAMP: "TIME_STAMP", LOG_LENGTH: "LOG_LENGTH", LOG: "LOG",
    COOL_DOWN: "COOL_DOWN", SETTINGS: "SETTINGS", RESET_LOG: "RESET_LOG", SIGNAL: "SIGNAL",
    WIFI_NAME: "WIFI_NAME", UPDATE: "UPDATE", SERIAL: "SERIAL", FIRMWARE: "FIRMWARE",
}

TIMER_CLEAR, TIMER_START, TIMER_STOP = 0x00, 0x55, 0xAA

ALARM_TYPES = {1: "below", 2: "above", 4: "timer", 8: "ready"}
ALARM_TEXT = {
    "below": "unter dem Bereich",
    "above": "über dem Bereich",
    "timer": "Timer abgelaufen",
    "ready": "Ziel erreicht – fertig",
}


def kind(msg: bytes) -> str:
    return NAMES_BY_ID.get(msg[:4], "UNBEKANNT")


def temps16(values: list[int | None]) -> bytes:
    """8 × int16 LE, None -> -50 (aus)."""
    vals = [NO_PROBE if v is None else int(round(v)) for v in values]
    return struct.pack("<8h", *vals)


def parse_temps16(payload: bytes) -> list[int | None]:
    if len(payload) < 16:
        return [None] * PROBES
    return [None if t == NO_PROBE else t for t in struct.unpack_from("<8h", payload)]


def parse_temp_msg(msg: bytes) -> dict:
    """TEMP: Kennung + 8×int16 + … + Signal, Akku, Preset-Status (letzte 3 Byte)."""
    p = msg[4:]
    return {
        "temps": parse_temps16(p),
        "signal": msg[-3] if len(msg) >= 7 else None,
        "battery": msg[-2] if len(msg) >= 6 else None,
        "preset_state": msg[-1] if len(msg) >= 5 else None,
    }


def parse_alarm(payload: bytes) -> list[tuple[int, str]]:
    """Liste (Fühler-Index 0–7, Typ) für alle aktiven Alarme."""
    out = []
    for i, b in enumerate(payload[:PROBES]):
        if b:
            out.append((i, ALARM_TYPES.get(b, f"code{b}")))
    return out


def alarm_ack(probe_index: int) -> bytes:
    return bytes(0 if i == probe_index else 0x80 for i in range(PROBES))


def name_bytes(probe_index: int, line1: str, line2: str) -> bytes:
    """SET_NAME: [Fühler 1–8] + 6 + 6 Zeichen, Großbuchstaben. Leer -> 'NO    PRESET'."""
    def six(s: str) -> str:
        s = "".join(c for c in s.upper() if 32 <= ord(c) < 127)
        return s[:6].ljust(6)
    text = "NO    PRESET" if not (line1.strip() or line2.strip()) else six(line1) + six(line2)
    return bytes([probe_index + 1]) + text.encode("ascii")


def timer_bytes(probe_index: int, cmd: int, seconds: int = 0) -> bytes:
    return bytes([probe_index + 1, cmd]) + struct.pack("<I", max(0, int(seconds)))


def settings_bytes(fahrenheit: bool, mute: bool, disconnect_alarm: bool) -> bytes:
    return bytes([255 if fahrenheit else 0, 255 if mute else 0, 255 if disconnect_alarm else 0])


def parse_settings(payload: bytes) -> dict | None:
    if len(payload) < 3:
        return None
    return {"fahrenheit": payload[0] != 0, "mute": payload[1] != 0, "disconnect_alarm": payload[2] != 0}


def device_seconds_now() -> int:
    """Wie die App: Sekunden seit 2000-01-01 00:00 in Ortszeit (TZ des Containers)."""
    return int(time.time() - datetime(2000, 1, 1).timestamp())


def time_stamp_bytes() -> bytes:
    return struct.pack("<I", device_seconds_now())


def c_to_f(c: float) -> int:
    return int(round(c * 9 / 5 + 32))


def f_to_c(f: float) -> int:
    return int(round((f - 32) * 5 / 9))
