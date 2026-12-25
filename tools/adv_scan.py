"""Passiv: Werbepakete eines Geräts mitschneiden (Herstellerdaten, Service-Daten)."""
import asyncio
import sys
import time

from gc_common import resolve
from bleak import BleakScanner

ADDR = resolve(sys.argv[1] if len(sys.argv) > 1 else None).upper()
SECONDS = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0


async def main():
    t0 = time.monotonic()
    last = None

    def cb(dev, adv):
        nonlocal last
        if dev.address.upper() != ADDR:
            return
        key = (tuple(sorted((k, bytes(v)) for k, v in adv.manufacturer_data.items())),
               tuple(sorted((k, bytes(v)) for k, v in adv.service_data.items())))
        if key == last:
            return
        last = key
        print(f"[{time.monotonic()-t0:5.1f}s] rssi={adv.rssi} name={adv.local_name} uuids={adv.service_uuids}")
        for cid, data in adv.manufacturer_data.items():
            print(f"    manufacturer 0x{cid:04x}: ({len(data)}) {bytes(data).hex(' ')}")
        for uuid, data in adv.service_data.items():
            print(f"    service_data {uuid}: ({len(data)}) {bytes(data).hex(' ')}")
        if not adv.manufacturer_data and not adv.service_data:
            print("    (keine Hersteller- oder Service-Daten)")

    async with BleakScanner(cb):
        await asyncio.sleep(SECONDS)
    if last is None:
        print("Gerät nicht gesehen")


asyncio.run(main())
