"""Stellt die Uhr der GrillEye über Bluetooth (FFD1), wie es die Original-App tut.

Aufruf: set_clock.py [BLE-Adresse]
"""
import asyncio
import datetime
import struct
import sys
import time

from gc_common import resolve
from bleak import BleakClient

FFD1 = "0000ffd1-0000-1000-8000-00805f9b34fb"
ADDR = resolve(sys.argv[1] if len(sys.argv) > 1 else None)


def device_seconds() -> int:
    """Sekunden seit 2000-01-01 00:00 Ortszeit, wie die App sie rechnet."""
    return int(time.time() - datetime.datetime(2000, 1, 1).timestamp())


async def main():
    async with BleakClient(ADDR, timeout=20) as c:
        before = struct.unpack("<I", bytes(await c.read_gatt_char(FFD1))[:4])[0]
        s = device_seconds()
        await c.write_gatt_char(FFD1, struct.pack("<I", s), response=True)
        await asyncio.sleep(1)
        after = struct.unpack("<I", bytes(await c.read_gatt_char(FFD1))[:4])[0]
        when = datetime.datetime(2000, 1, 1) + datetime.timedelta(seconds=s)
        print(f"Uhr vorher {before} s, gesetzt auf {s} ({when}), danach {after}")


asyncio.run(main())
