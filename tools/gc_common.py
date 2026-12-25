"""Gemeinsame Hilfen: GrillEye per Namen finden, statt eine feste Adresse zu benutzen."""
import asyncio
import os
import sys

from bleak import BleakScanner

DEVICE_NAME = "GrillEye2"


async def find_device(timeout: float = 15.0) -> str:
    """Sucht die GrillEye und gibt ihre Adresse zurück. GRILLEYE_ADDR hat Vorrang."""
    env = os.environ.get("GRILLEYE_ADDR")
    if env:
        return env
    print(f"suche {DEVICE_NAME} …", file=sys.stderr)
    d = await BleakScanner.find_device_by_filter(
        lambda dev, adv: (adv.local_name or dev.name or "").startswith(DEVICE_NAME), timeout=timeout)
    if not d:
        sys.exit(f"Keine {DEVICE_NAME} gefunden. Ist sie eingeschaltet? "
                 f"Adresse sonst als Argument oder in GRILLEYE_ADDR angeben.")
    print(f"gefunden: {d.address}", file=sys.stderr)
    return d.address


def resolve(addr: str | None) -> str:
    """Adresse aus Argument/Umgebung, sonst suchen."""
    return addr or os.environ.get("GRILLEYE_ADDR") or asyncio.run(find_device())
