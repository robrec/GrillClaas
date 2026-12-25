"""Lauscher für den Ersatz-Server: protokolliert jede Verbindung auf mehreren Ports.

Erkennt TLS am ersten Byte (0x16) und zerlegt den ClientHello (Version, SNI, Cipher-Suites,
Erweiterungen). Alles andere wird als Rohdaten (hex + Text) geloggt; auf HTTP-Anfragen
antwortet er mit einem leeren 200. Kein TLS-Handshake, keine Antworten an TLS-Clients.

Aufruf: listener.py [PORT ...]   (Standard: 80 443 1883 8883 8080 8443)
Log: stdout und /log/listener.log (wenn /log existiert)
"""
import asyncio
import datetime
import os
import struct
import sys

PORTS = [int(p) for p in sys.argv[1:]] or [80, 443, 1883, 8883, 8080, 8443]
LOG = "/log/listener.log" if os.path.isdir("/log") else None

CIPHERS = {
    0x002F: "TLS_RSA_WITH_AES_128_CBC_SHA", 0x0035: "TLS_RSA_WITH_AES_256_CBC_SHA",
    0x003C: "TLS_RSA_WITH_AES_128_CBC_SHA256", 0x003D: "TLS_RSA_WITH_AES_256_CBC_SHA256",
    0x0005: "TLS_RSA_WITH_RC4_128_SHA", 0x0004: "TLS_RSA_WITH_RC4_128_MD5",
    0x0033: "TLS_DHE_RSA_WITH_AES_128_CBC_SHA", 0x0039: "TLS_DHE_RSA_WITH_AES_256_CBC_SHA",
    0xC013: "TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA", 0xC014: "TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA",
    0xC009: "TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA", 0xC00A: "TLS_ECDHE_ECDSA_WITH_AES_256_CBC_SHA",
    0xC011: "TLS_ECDHE_RSA_WITH_RC4_128_SHA", 0xC007: "TLS_ECDHE_ECDSA_WITH_RC4_128_SHA",
    0xC02F: "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", 0xC02B: "TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256",
    0xC027: "TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA256", 0xC023: "TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA256",
    0x1301: "TLS_AES_128_GCM_SHA256", 0x1302: "TLS_AES_256_GCM_SHA384", 0x1303: "TLS_CHACHA20_POLY1305_SHA256",
    0x00FF: "TLS_EMPTY_RENEGOTIATION_INFO_SCSV",
}
VERSIONS = {0x0300: "SSL 3.0", 0x0301: "TLS 1.0", 0x0302: "TLS 1.1", 0x0303: "TLS 1.2", 0x0304: "TLS 1.3"}
EXTS = {0: "server_name", 1: "max_fragment_length", 5: "status_request", 10: "supported_groups",
        11: "ec_point_formats", 13: "signature_algorithms", 16: "alpn", 23: "extended_master_secret",
        35: "session_ticket", 43: "supported_versions", 51: "key_share", 0xFF01: "renegotiation_info"}


def log(msg: str):
    line = f"{datetime.datetime.now().isoformat(timespec='seconds')} {msg}"
    print(line, flush=True)
    if LOG:
        with open(LOG, "a") as f:
            f.write(line + "\n")


def printable(b: bytes) -> str:
    return "".join(chr(c) if 32 <= c < 127 else "." for c in b)


def parse_client_hello(data: bytes) -> list[str]:
    out = []
    try:
        rec_ver = struct.unpack(">H", data[1:3])[0]
        out.append(f"TLS-Record-Version {VERSIONS.get(rec_ver, hex(rec_ver))}")
        if data[5] != 1:
            return out + [f"Handshake-Typ {data[5]} (kein ClientHello)"]
        p = 9
        ver = struct.unpack(">H", data[p:p + 2])[0]
        out.append(f"ClientHello-Version {VERSIONS.get(ver, hex(ver))}")
        p += 2 + 32
        sid_len = data[p]; p += 1 + sid_len
        cs_len = struct.unpack(">H", data[p:p + 2])[0]; p += 2
        suites = [struct.unpack(">H", data[p + i:p + i + 2])[0] for i in range(0, cs_len, 2)]
        p += cs_len
        out.append("Cipher-Suites: " + ", ".join(CIPHERS.get(s, f"0x{s:04X}") for s in suites))
        comp_len = data[p]; p += 1 + comp_len
        if p + 2 > len(data):
            return out + ["keine Erweiterungen"]
        ext_total = struct.unpack(">H", data[p:p + 2])[0]; p += 2
        end = p + ext_total
        names = []
        while p + 4 <= end and p + 4 <= len(data):
            et, el = struct.unpack(">HH", data[p:p + 4]); p += 4
            body = data[p:p + el]; p += el
            names.append(EXTS.get(et, str(et)))
            if et == 0 and len(body) > 5:
                n = struct.unpack(">H", body[3:5])[0]
                out.append(f"SNI: {body[5:5 + n].decode(errors='replace')}")
            if et == 43:
                vs = [struct.unpack(">H", body[1 + i:3 + i])[0] for i in range(0, body[0], 2)]
                out.append("supported_versions: " + ", ".join(VERSIONS.get(v, hex(v)) for v in vs))
        out.append("Erweiterungen: " + ", ".join(names))
        if not any(l.startswith("SNI") for l in out):
            out.append("SNI: (keins)")
    except Exception as e:  # unvollständiger Hello
        out.append(f"Parserfehler: {e}")
    return out


def handler(port):
    async def handle(reader: asyncio.StreamReader, writer: asyncio.StreamWriter):
        peer = writer.get_extra_info("peername")
        log(f"[{port}] Verbindung von {peer[0]}:{peer[1]}")
        try:
            data = await asyncio.wait_for(reader.read(4096), 15)
        except asyncio.TimeoutError:
            data = b""
            log(f"[{port}] 15 s nichts gesendet (wartet der Client auf den Server, z. B. Banner?)")
        if data:
            if data[0] == 0x16:
                log(f"[{port}] >>> TLS erkannt ({len(data)} Byte), Daten sind VERSCHLÜSSELT")
                for l in parse_client_hello(data):
                    log(f"[{port}]     {l}")
            else:
                log(f"[{port}] >>> KLARTEXT ({len(data)} Byte)")
                log(f"[{port}]     text: {printable(data[:600])}")
            log(f"[{port}]     hex: {data[:300].hex(' ')}")
            if data[:4] in (b"GET ", b"POST", b"PUT ", b"HEAD"):
                writer.write(b"HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                await writer.drain()
        writer.close()
        log(f"[{port}] geschlossen")
    return handle


async def main():
    servers = []
    for p in PORTS:
        try:
            servers.append(await asyncio.start_server(handler(p), "0.0.0.0", p))
            log(f"lausche auf {p}")
        except OSError as e:
            log(f"Port {p} nicht möglich: {e}")
    await asyncio.gather(*(s.serve_forever() for s in servers))


asyncio.run(main())
