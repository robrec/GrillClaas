"""GrillClaas – lokaler Ersatz-Server für die GrillEye Pro+.

Port 443 (TLS): nimmt die WebSocket-Verbindung der GrillEye an (/relay/<besitzer>/<seriennummer>).
Port 8088 (HTTP): Weboberfläche und REST-API zum Ansehen und Einstellen.
Daten in /data: config.json, history.sqlite, tls/ (selbstsigniertes Zertifikat).
"""
from __future__ import annotations

import asyncio
import base64
import collections
import json
import logging
import os
import sqlite3
import ssl
import subprocess
import time
from pathlib import Path

from aiohttp import ClientSession, ClientTimeout, WSMsgType, web

import protocol as P

DATA = Path(os.environ.get("GRILLCLAAS_DATA", "/data"))
STATIC = Path(__file__).parent / "static"
UI_PORT = int(os.environ.get("GRILLCLAAS_UI_PORT", "8088"))
DEVICE_PORT = int(os.environ.get("GRILLCLAAS_DEVICE_PORT", "443"))
UI_PASSWORD = os.environ.get("GRILLCLAAS_PASSWORD", "")
SAMPLE_EVERY = 5  # Sekunden zwischen zwei Verlaufspunkten

log = logging.getLogger("grillclaas")

DEFAULT_CONFIG = {
    "probes": [{"label": f"Fühler {i + 1}", "line1": "", "line2": "", "min_c": None, "max_c": None}
               for i in range(P.PROBES)],
    "settings": {"fahrenheit": False, "mute": False, "disconnect_alarm": False},
    "cooldown": None,
    "push_on_connect": True,
    "notify": {"enabled": False, "url": "", "token": "", "priority": "high",
               "offline_s": 120, "approach_c": 5, "battery_low": 15},
}


# ---------------------------------------------------------------- Zustand

class Hub:
    def __init__(self):
        DATA.mkdir(parents=True, exist_ok=True)
        self.cfg_path = DATA / "config.json"
        self.cfg = self._load_cfg()
        self.db = sqlite3.connect(DATA / "history.sqlite")
        self.db.execute("CREATE TABLE IF NOT EXISTS samples (ts INTEGER PRIMARY KEY, "
                        + ", ".join(f"p{i + 1} INTEGER" for i in range(P.PROBES)) + ")")
        self.db.commit()
        self.ws: web.WebSocketResponse | None = None
        self.device = {"connected": False, "serial": None, "owner": None, "peer": None,
                       "since": None, "last_seen": None, "firmware": None, "wifi": None,
                       "auth_header": False}
        self.temps: list[int | None] = [None] * P.PROBES
        self.signal = self.battery = self.preset_state = None
        self.alarms: list[str | None] = [None] * P.PROBES
        self.timers = [{"state": "off", "end": None, "remaining": 0} for _ in range(P.PROBES)]
        self.raw = collections.deque(maxlen=300)
        self.events = collections.deque(maxlen=100)
        self.last_sample = 0
        self.flags: dict[str, bool] = {}  # bereits gemeldete Server-Alarme
        self.http: ClientSession | None = None

    def _load_cfg(self):
        cfg = json.loads(json.dumps(DEFAULT_CONFIG))
        if self.cfg_path.exists():
            try:
                saved = json.loads(self.cfg_path.read_text())
                for k, v in saved.items():
                    if isinstance(v, dict) and isinstance(cfg.get(k), dict):
                        cfg[k].update(v)
                    else:
                        cfg[k] = v
            except Exception as e:
                log.warning("config.json unlesbar (%s), nehme Standard", e)
        return cfg

    def save_cfg(self):
        tmp = self.cfg_path.with_suffix(".tmp")
        tmp.write_text(json.dumps(self.cfg, indent=2, ensure_ascii=False))
        tmp.replace(self.cfg_path)

    def event(self, text: str, level: str = "info"):
        self.events.appendleft({"ts": time.time(), "level": level, "text": text})
        log.info("%s", text)

    # ------------------------------------------------------------ Senden

    async def send(self, msg: bytes) -> bool:
        if not self.ws or self.ws.closed:
            return False
        await self.ws.send_bytes(msg)
        self.raw.appendleft({"ts": time.time(), "dir": "→", "kind": P.kind(msg), "hex": msg.hex(" ")})
        return True

    def _unit_temp(self, c):
        if c is None:
            return None
        return P.c_to_f(c) if self.cfg["settings"]["fahrenheit"] else int(round(c))

    async def push_thresholds(self):
        pr = self.cfg["probes"]
        ok = await self.send(P.MINTEMP + P.temps16([self._unit_temp(p["min_c"]) for p in pr]))
        await asyncio.sleep(0.3)
        ok &= await self.send(P.MAXTEMP + P.temps16([self._unit_temp(p["max_c"]) for p in pr]))
        return ok

    async def push_name(self, i: int):
        p = self.cfg["probes"][i]
        return await self.send(P.NAMES + P.name_bytes(i, p["line1"], p["line2"]))

    async def push_settings(self):
        s = self.cfg["settings"]
        return await self.send(P.SETTINGS + P.settings_bytes(s["fahrenheit"], s["mute"], s["disconnect_alarm"]))

    async def push_all(self):
        await self.push_settings()
        await asyncio.sleep(0.3)
        await self.push_thresholds()
        for i in range(P.PROBES):
            await asyncio.sleep(0.3)
            await self.push_name(i)
        if self.cfg.get("cooldown") is not None:
            await asyncio.sleep(0.3)
            await self.send(P.COOL_DOWN + bytes([int(self.cfg["cooldown"]) & 0xFF]))

    # ------------------------------------------------------------ Empfangen

    async def on_device_msg(self, msg: bytes):
        k = P.kind(msg)
        now = time.time()
        self.device["last_seen"] = now
        if k != "TEMP":
            self.raw.appendleft({"ts": now, "dir": "←", "kind": k, "hex": msg.hex(" ")})
        payload = msg[4:]
        if k == "TEMP":
            t = P.parse_temp_msg(msg)
            prev = self.temps
            self.temps, self.signal, self.battery, self.preset_state = (
                t["temps"], t["signal"], t["battery"], t["preset_state"])
            if not self.raw or self.raw[0].get("kind") != "TEMP" or self.raw[0]["hex"] != msg.hex(" "):
                self.raw.appendleft({"ts": now, "dir": "←", "kind": k, "hex": msg.hex(" ")})
            if now - self.last_sample >= SAMPLE_EVERY:
                self.last_sample = now
                self.db.execute(f"INSERT OR REPLACE INTO samples VALUES ({','.join('?' * (P.PROBES + 1))})",
                                [int(now)] + self.temps)
                self.db.commit()
            await self.check_server_alarms(prev)
        elif k == "ALARM" and len(payload) < P.PROBES:
            pass  # kurze Antwort = Bestätigung einer Quittung, kein Alarmstatus
        elif k == "ALARM":
            active = P.parse_alarm(payload)
            new = [None] * P.PROBES
            for i, typ in active:
                new[i] = typ
                if self.alarms[i] != typ:
                    label = self.cfg["probes"][i]["label"]
                    temp = self.temps[i]
                    text = f"{label}: {P.ALARM_TEXT.get(typ, typ)}" + (f" ({temp} °C)" if temp is not None else "")
                    self.event(text, "alarm")
                    await self.notify("GrillEye: " + P.ALARM_TEXT.get(typ, typ), text,
                                      priority="urgent" if typ in ("ready", "above") else None)
            self.alarms = new
        elif k == "TIME_STAMP" and len(payload) >= 4:
            dev = int.from_bytes(payload[:4], "little")
            if abs(dev - P.device_seconds_now()) > 3:
                await self.send(P.TIME_STAMP + P.time_stamp_bytes())
                self.event("Uhr der GrillEye gestellt")
        elif k == "FIRMWARE":
            self.device["firmware"] = payload.split(b"\0")[0].decode(errors="replace")
        elif k == "WIFI_NAME":
            self.device["wifi"] = payload.split(b"\0")[0].decode(errors="replace")
        elif k == "SETTINGS":
            s = P.parse_settings(payload)
            if s:
                self.device["settings_on_device"] = s
        elif k == "TIMER" and len(payload) >= 2:
            pass  # Bestätigung

    async def check_server_alarms(self, prev):
        n = self.cfg["notify"]
        for i, (t, old) in enumerate(zip(self.temps, prev)):
            p = self.cfg["probes"][i]
            label = p["label"]
            key_a, key_u = f"approach{i}", f"unplug{i}"
            if p["max_c"] is not None and t is not None:
                if t >= p["max_c"] - float(n.get("approach_c") or 0) and t < p["max_c"]:
                    if not self.flags.get(key_a):
                        self.flags[key_a] = True
                        self.event(f"{label}: bald fertig ({t} °C, Ziel {p['max_c']} °C)", "warn")
                        await self.notify("GrillEye: bald fertig", f"{label}: {t} °C von {p['max_c']} °C")
                elif t < p["max_c"] - float(n.get("approach_c") or 0) - 2:
                    self.flags[key_a] = False
            if old is not None and t is None and (p["max_c"] is not None or p["min_c"] is not None):
                if not self.flags.get(key_u):
                    self.flags[key_u] = True
                    self.event(f"{label}: Fühler abgesteckt oder Messfehler", "warn")
                    await self.notify("GrillEye: Fühler weg", f"{label} liefert keinen Wert mehr")
            elif t is not None:
                self.flags[key_u] = False
        if self.battery is not None and n.get("battery_low"):
            if self.battery <= int(n["battery_low"]):
                if not self.flags.get("battery"):
                    self.flags["battery"] = True
                    self.event(f"Akku schwach ({self.battery} %)", "warn")
                    await self.notify("GrillEye: Akku schwach", f"Akku bei {self.battery} %")
            elif self.battery > int(n["battery_low"]) + 5:
                self.flags["battery"] = False

    async def watchdog(self):
        while True:
            await asyncio.sleep(10)
            n = self.cfg["notify"]
            last = self.device["last_seen"]
            limit = int(n.get("offline_s") or 0)
            if limit and last and time.time() - last > limit and any(
                    p["max_c"] is not None or p["min_c"] is not None for p in self.cfg["probes"]):
                if not self.flags.get("offline"):
                    self.flags["offline"] = True
                    self.event(f"GrillEye seit {limit} s ohne Daten", "alarm")
                    await self.notify("GrillEye offline", f"Seit über {limit} s keine Messwerte", priority="urgent")
            elif last and time.time() - last < 15:
                self.flags["offline"] = False
            for tm in self.timers:  # abgelaufene Timer lokal auf „fertig“ setzen
                if tm["state"] == "running" and tm["end"] and time.time() >= tm["end"]:
                    tm["state"], tm["remaining"] = "done", 0

    async def notify(self, title: str, text: str, priority: str | None = None):
        n = self.cfg["notify"]
        if not n.get("enabled") or not n.get("url"):
            return False
        headers = {"Title": title.encode("utf-8").decode("latin-1", "replace"),
                   "Priority": priority or n.get("priority") or "default", "Tags": "fire"}
        if n.get("token"):
            headers["Authorization"] = f"Bearer {n['token']}"
        try:
            async with self.http.post(n["url"], data=text.encode(), headers=headers) as r:
                if r.status >= 300:
                    self.event(f"ntfy antwortet {r.status}", "warn")
                    return False
            return True
        except Exception as e:
            self.event(f"ntfy nicht erreichbar: {e}", "warn")
            return False

    def state(self):
        now = time.time()
        timers = []
        for tm in self.timers:
            rem = tm["remaining"]
            if tm["state"] == "running" and tm["end"]:
                rem = max(0, int(tm["end"] - now))
            timers.append({"state": tm["state"], "remaining": rem})
        return {
            "now": now,
            "device": self.device,
            "temps": self.temps, "signal": self.signal, "battery": self.battery,
            "preset_state": self.preset_state, "alarms": self.alarms, "timers": timers,
            "config": {k: v for k, v in self.cfg.items() if k != "notify"}
            | {"notify": {k: v for k, v in self.cfg["notify"].items() if k != "token"}
               | {"token_set": bool(self.cfg["notify"].get("token"))}},
            "events": list(self.events)[:30],
        }


hub = Hub()


# ---------------------------------------------------------------- Gerät (443)

async def device_ws(request: web.Request):
    ws = web.WebSocketResponse(autoping=True, heartbeat=None, max_msg_size=0)
    if not ws.can_prepare(request).ok:
        hub.event(f"HTTP ohne WebSocket von {request.remote}: {request.method} {request.path}", "warn")
        return web.Response(status=404)
    await ws.prepare(request)
    parts = [p for p in request.path.split("/") if p]
    owner = parts[1] if len(parts) > 1 else None
    serial = parts[2] if len(parts) > 2 else None
    if hub.ws and not hub.ws.closed:
        await hub.ws.close()
    hub.ws = ws
    hub.device.update(connected=True, serial=serial, owner=owner, peer=request.remote,
                      since=time.time(), last_seen=time.time(),
                      auth_header="Authorization" in request.headers)
    hub.event(f"GrillEye verbunden ({request.remote}, Seriennummer {serial})")
    asyncio.create_task(after_connect())
    try:
        async for m in ws:
            if m.type == WSMsgType.BINARY:
                await hub.on_device_msg(bytes(m.data))
            elif m.type == WSMsgType.TEXT:
                hub.raw.appendleft({"ts": time.time(), "dir": "←", "kind": "TEXT", "hex": m.data[:300]})
            elif m.type == WSMsgType.ERROR:
                hub.event(f"WebSocket-Fehler: {ws.exception()}", "warn")
    finally:
        if hub.ws is ws:
            hub.device["connected"] = False
            hub.event("GrillEye getrennt", "warn")
    return ws


async def after_connect():
    await asyncio.sleep(1)
    for q in (P.TIME_STAMP, P.FIRMWARE, P.WIFI_NAME):
        await hub.send(q)
        await asyncio.sleep(0.3)
    if hub.cfg.get("push_on_connect", True):
        await hub.push_all()


def tls_context() -> ssl.SSLContext:
    d = DATA / "tls"
    d.mkdir(exist_ok=True)
    cert, key = d / "cert.pem", d / "key.pem"
    if not cert.exists():
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-sha256",
                        "-days", "7300", "-subj", "/CN=api.grilleye.com",
                        "-addext", "subjectAltName=DNS:api.grilleye.com,DNS:grilleye.com",
                        "-keyout", str(key), "-out", str(cert)], check=True, capture_output=True)
        os.chmod(key, 0o600)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.maximum_version = ssl.TLSVersion.TLSv1_2
    # Der CC3200 kann nur alte CBC-Suites; RC4 wird bewusst nicht angeboten.
    ctx.set_ciphers("ECDHE-RSA-AES256-SHA:ECDHE-RSA-AES128-SHA256:AES256-SHA256:AES256-SHA:@SECLEVEL=0")
    ctx.load_cert_chain(cert, key)
    return ctx


# ---------------------------------------------------------------- Weboberfläche (8088)

@web.middleware
async def auth_mw(request, handler):
    if UI_PASSWORD:
        h = request.headers.get("Authorization", "")
        ok = False
        if h.startswith("Basic "):
            try:
                ok = base64.b64decode(h[6:]).decode().split(":", 1)[1] == UI_PASSWORD
            except Exception:
                ok = False
        if not ok:
            return web.Response(status=401, headers={"WWW-Authenticate": 'Basic realm="GrillClaas"'})
    return await handler(request)


def probe_index(request) -> int:
    i = int(request.match_info["i"])
    if not 0 <= i < P.PROBES:
        raise web.HTTPBadRequest(text="Fühler 0–7")
    return i


def num_or_none(v, lo=-50, hi=400):
    if v in (None, ""):
        return None
    v = float(v)
    if not lo < v <= hi:
        raise web.HTTPBadRequest(text=f"Wert außerhalb {lo}…{hi}")
    return int(round(v))


async def api_state(request):
    return web.json_response(hub.state())


async def api_history(request):
    minutes = max(1, min(int(request.query.get("minutes", "60")), 24 * 60))
    since = int(time.time()) - minutes * 60
    rows = hub.db.execute("SELECT * FROM samples WHERE ts >= ? ORDER BY ts", (since,)).fetchall()
    step = max(1, len(rows) // 600)
    rows = rows[::step]
    return web.json_response({"minutes": minutes, "rows": rows})


async def api_log(request):
    return web.json_response(list(hub.raw)[:150])


async def api_probe(request):
    i = probe_index(request)
    b = await request.json()
    p = hub.cfg["probes"][i]
    # erst alles prüfen, dann übernehmen
    new = {
        "label": str(b.get("label", p["label"]))[:30].strip() or f"Fühler {i + 1}",
        "line1": str(b.get("line1", p["line1"]))[:6].upper(),
        "line2": str(b.get("line2", p["line2"]))[:6].upper(),
        "min_c": num_or_none(b.get("min_c", p["min_c"])),
        "max_c": num_or_none(b.get("max_c", p["max_c"])),
    }
    if new["min_c"] is not None and new["max_c"] is not None and new["min_c"] >= new["max_c"]:
        raise web.HTTPBadRequest(text="Minimum muss unter dem Ziel liegen")
    p.update(new)
    hub.save_cfg()
    hub.flags[f"approach{i}"] = False
    sent = await hub.push_thresholds()
    sent &= await hub.push_name(i)
    fmt = lambda v: "aus" if v is None else f"{v} °C"
    shown = f"{p['line1']} {p['line2']}".strip()
    hub.event(f"{p['label']}: Ziel {fmt(p['max_c'])}, Minimum {fmt(p['min_c'])}"
              + (f", Display „{shown}“" if shown else "")
              + ("" if sent else " (gespeichert, Gerät nicht verbunden)"))
    return web.json_response({"ok": True, "sent": sent})


async def api_timer(request):
    i = probe_index(request)
    b = await request.json()
    action = b.get("action")
    tm = hub.timers[i]
    if action == "start":
        secs = int(float(b.get("minutes", 0)) * 60) if b.get("minutes") else tm["remaining"]
        if secs <= 0:
            raise web.HTTPBadRequest(text="Dauer fehlt")
        sent = await hub.send(P.TIMER + P.timer_bytes(i, P.TIMER_START, secs))
        tm.update(state="running", end=time.time() + secs, remaining=secs)
    elif action == "stop":
        sent = await hub.send(P.TIMER + P.timer_bytes(i, P.TIMER_STOP))
        if tm["state"] == "running":
            tm.update(state="paused", remaining=max(0, int(tm["end"] - time.time())), end=None)
    elif action == "clear":
        sent = await hub.send(P.TIMER + P.timer_bytes(i, P.TIMER_CLEAR))
        tm.update(state="off", end=None, remaining=0)
    else:
        raise web.HTTPBadRequest(text="action: start|stop|clear")
    return web.json_response({"ok": True, "sent": sent})


async def api_ack(request):
    i = probe_index(request)
    sent = await hub.send(P.ALARM + P.alarm_ack(i))
    hub.alarms[i] = None
    if hub.timers[i]["state"] == "done":
        hub.timers[i].update(state="off")
    return web.json_response({"ok": True, "sent": sent})


async def api_settings(request):
    b = await request.json()
    s = hub.cfg["settings"]
    old_unit = s["fahrenheit"]
    for k in ("fahrenheit", "mute", "disconnect_alarm"):
        if k in b:
            s[k] = bool(b[k])
    if "cooldown" in b:
        hub.cfg["cooldown"] = None if b["cooldown"] in (None, "") else max(0, min(255, int(b["cooldown"])))
    if "push_on_connect" in b:
        hub.cfg["push_on_connect"] = bool(b["push_on_connect"])
    hub.save_cfg()
    sent = await hub.push_settings()
    if old_unit != s["fahrenheit"]:  # Grenzwerte gelten in der Anzeige-Einheit
        await asyncio.sleep(0.3)
        await hub.push_thresholds()
    if "cooldown" in b and hub.cfg["cooldown"] is not None:
        await hub.send(P.COOL_DOWN + bytes([hub.cfg["cooldown"]]))
    return web.json_response({"ok": True, "sent": sent})


async def api_notify(request):
    b = await request.json()
    n = hub.cfg["notify"]
    for k in ("enabled",):
        if k in b:
            n[k] = bool(b[k])
    for k in ("url", "priority"):
        if k in b:
            n[k] = str(b[k]).strip()
    if b.get("token"):
        n["token"] = str(b["token"]).strip()
    if b.get("clear_token"):
        n["token"] = ""
    for k in ("offline_s", "approach_c", "battery_low"):
        if k in b and b[k] not in (None, ""):
            n[k] = max(0, int(float(b[k])))
    hub.save_cfg()
    return web.json_response({"ok": True})


async def api_notify_test(request):
    was = hub.cfg["notify"]["enabled"]
    hub.cfg["notify"]["enabled"] = True
    ok = await hub.notify("GrillClaas Test", "Wenn du das liest, kommen die Alarme an.")
    hub.cfg["notify"]["enabled"] = was
    return web.json_response({"ok": ok})


async def api_push(request):
    sent = await hub.send(P.TIME_STAMP)
    if sent:
        await hub.push_all()
    return web.json_response({"ok": True, "sent": sent})


async def index(request):
    return web.FileResponse(STATIC / "index.html")


async def on_startup(app):
    hub.http = ClientSession(timeout=ClientTimeout(total=10))
    app["watchdog"] = asyncio.create_task(hub.watchdog())


async def main():
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    dev_app = web.Application()
    dev_app.router.add_route("GET", "/{tail:.*}", device_ws)

    ui = web.Application(middlewares=[auth_mw])
    ui.router.add_get("/", index)
    ui.router.add_static("/static/", STATIC)
    ui.router.add_get("/api/state", api_state)
    ui.router.add_get("/api/history", api_history)
    ui.router.add_get("/api/log", api_log)
    ui.router.add_post("/api/probe/{i}", api_probe)
    ui.router.add_post("/api/probe/{i}/timer", api_timer)
    ui.router.add_post("/api/probe/{i}/ack", api_ack)
    ui.router.add_post("/api/settings", api_settings)
    ui.router.add_post("/api/notify", api_notify)
    ui.router.add_post("/api/notify/test", api_notify_test)
    ui.router.add_post("/api/push", api_push)
    ui.on_startup.append(on_startup)

    dev_runner, ui_runner = web.AppRunner(dev_app, access_log=None), web.AppRunner(ui, access_log=None)
    await dev_runner.setup()
    await ui_runner.setup()
    await web.TCPSite(dev_runner, "0.0.0.0", DEVICE_PORT, ssl_context=tls_context()).start()
    await web.TCPSite(ui_runner, "0.0.0.0", UI_PORT).start()
    log.info("GrillClaas läuft: Gerät auf %s (TLS), Weboberfläche auf http://0.0.0.0:%s", DEVICE_PORT, UI_PORT)
    await asyncio.Event().wait()


if __name__ == "__main__":
    asyncio.run(main())
