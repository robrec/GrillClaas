"""Einen Befehl an FFF5 schicken und alles protokollieren, was sich ändert.

Aufruf: send_cmd.py <hex> [<hex> ...] [--addr MAC] [--wait SEKUNDEN] [--char UUID16]
Jeder Befehl wird auf 6 Byte mit 00 aufgefüllt (wie bei der Classic), außer mit --raw.
Vorher und nachher werden alle lesbaren Characteristics gelesen und verglichen.
FFF4-Notifications werden nur gezeigt, wenn sie sich ändern.
"""
import argparse
import asyncio
import time

from gc_common import resolve
from bleak import BleakClient

BASE = "0000{}-0000-1000-8000-00805f9b34fb"


def fmt(b: bytes) -> str:
    asc = "".join(chr(c) if 32 <= c < 127 else "." for c in b)
    return f"({len(b)}) {b.hex(' ')}  |{asc}|"


async def snapshot(c):
    out = {}
    for s in c.services:
        for ch in s.characteristics:
            if "read" in ch.properties:
                try:
                    out[ch.uuid] = bytes(await c.read_gatt_char(ch))
                except Exception as e:
                    out[ch.uuid] = f"! {e}".encode()
    return out


def short(uuid: str) -> str:
    return uuid[4:8].upper()


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmds", nargs="+")
    ap.add_argument("--addr", default=None, help="BLE-Adresse; ohne Angabe wird gesucht")
    ap.add_argument("--wait", type=float, default=4.0)
    ap.add_argument("--char", default="fff5")
    ap.add_argument("--raw", action="store_true", help="nicht auf 6 Byte auffüllen")
    a = ap.parse_args()
    ADDR_ARG = resolve(a.addr)

    async with BleakClient(ADDR_ARG, timeout=20) as c:
        t0 = time.monotonic()
        last = {}

        def cb_for(ch):
            def cb(_, data: bytearray):
                d = bytes(data)
                if last.get(ch.uuid) == d and short(ch.uuid) == "FFF4":
                    return
                last[ch.uuid] = d
                print(f"  [{time.monotonic()-t0:5.1f}s] NOTIFY {short(ch.uuid)} {fmt(d)}")
            return cb

        for s in c.services:
            for ch in s.characteristics:
                if ("notify" in ch.properties or "indicate" in ch.properties) and short(ch.uuid) != "2A05":
                    await c.start_notify(ch, cb_for(ch))

        before = await snapshot(c)
        await asyncio.sleep(1.5)
        target = BASE.format(a.char.lower())
        for hx in a.cmds:
            cmd = bytes.fromhex(hx)
            if not a.raw:
                cmd = cmd.ljust(6, b"\x00")
            print(f"\n[{time.monotonic()-t0:5.1f}s] WRITE {a.char.upper()} {fmt(cmd)}")
            await c.write_gatt_char(target, cmd, response=True)
            await asyncio.sleep(a.wait)

        after = await snapshot(c)
        print("\nÄnderungen an lesbaren Characteristics:")
        changed = False
        for u in before:
            if before[u] != after.get(u):
                changed = True
                print(f"  {short(u)}: {fmt(before[u])}\n     -> {fmt(after[u])}")
        if not changed:
            print("  keine")


asyncio.run(main())
