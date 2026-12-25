"""Read-only GATT dump: list services, read readable chars, log notifications.

Never writes to the device.
"""
import asyncio
import sys
import time

from gc_common import resolve
from bleak import BleakClient

ADDR = resolve(sys.argv[1] if len(sys.argv) > 1 else None)
LISTEN = float(sys.argv[2]) if len(sys.argv) > 2 else 30.0


def fmt(b: bytes) -> str:
    asc = "".join(chr(c) if 32 <= c < 127 else "." for c in b)
    return f"{b.hex(' ')}  |{asc}|"


async def main():
    async with BleakClient(ADDR, timeout=20) as c:
        print(f"connected, MTU={c.mtu_size}")
        notify_chars = []
        for s in c.services:
            print(f"\nSERVICE {s.uuid}  ({s.description})  handle={s.handle}")
            for ch in s.characteristics:
                props = ",".join(ch.properties)
                line = f"  CHAR {ch.uuid} h={ch.handle} [{props}] {ch.description}"
                if "read" in ch.properties:
                    try:
                        v = await c.read_gatt_char(ch)
                        line += f"\n      = ({len(v)}) {fmt(v)}"
                    except Exception as e:
                        line += f"\n      ! read failed: {e}"
                print(line)
                for d in ch.descriptors:
                    try:
                        dv = await c.read_gatt_descriptor(d.handle)
                        print(f"      DESC {d.uuid} h={d.handle} = {fmt(dv)}")
                    except Exception as e:
                        print(f"      DESC {d.uuid} h={d.handle} ! {e}")
                if "notify" in ch.properties or "indicate" in ch.properties:
                    notify_chars.append(ch)

        t0 = time.monotonic()

        def cb_for(ch):
            def cb(_, data: bytearray):
                print(f"[{time.monotonic()-t0:6.1f}s] NOTIFY {ch.uuid[4:8]} h={ch.handle} ({len(data)}) {fmt(bytes(data))}")
            return cb

        for ch in notify_chars:
            try:
                await c.start_notify(ch, cb_for(ch))
                print(f"subscribed {ch.uuid} h={ch.handle}")
            except Exception as e:
                print(f"subscribe {ch.uuid} failed: {e}")
        print(f"\nlistening {LISTEN}s ...")
        await asyncio.sleep(LISTEN)


asyncio.run(main())
