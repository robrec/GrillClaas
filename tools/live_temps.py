"""Live-Anzeige der GrillEye-Temperaturen über FFF4 (nur lesen/abonnieren)."""
import asyncio
import struct
import sys
import time

from gc_common import resolve
from bleak import BleakClient

ADDR = resolve(sys.argv[1] if len(sys.argv) > 1 else None)
SECONDS = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0
FFF4 = "0000fff4-0000-1000-8000-00805f9b34fb"
NO_PROBE = -50


def decode(data: bytes):
    temps = struct.unpack_from("<8h", data, 0)
    tail = data[16:]
    return [None if t == NO_PROBE else t for t in temps], tail


async def main():
    t0 = time.monotonic()
    async with BleakClient(ADDR, timeout=20) as c:
        def cb(_, data: bytearray):
            temps, tail = decode(bytes(data))
            shown = "  ".join(f"P{i+1}:{'--' if t is None else t:>4}" for i, t in enumerate(temps))
            print(f"[{time.monotonic()-t0:5.1f}s] {shown}   rest={tail.hex(' ')}  raw={bytes(data[:4]).hex(' ')}")

        await c.start_notify(FFF4, cb)
        await asyncio.sleep(SECONDS)


asyncio.run(main())
