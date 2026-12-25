"""TLS-Testserver: prüft, ob die GrillEye ein selbstsigniertes Zertifikat annimmt.

Bietet TLS 1.2 mit den alten CC3200-Suites an (ECDHE-RSA-AES256-SHA, AES256-SHA usw.).
Protokolliert Handshake-Ergebnis bzw. TLS-Alert des Clients und danach alle
entschlüsselten Daten. Antwortet nichts (nur Mitschreiben), bis man es erweitert.

Aufruf: tls_listener.py CERT KEY [PORT]
"""
import datetime
import os
import socket
import ssl
import sys
import threading

CERT, KEY = sys.argv[1], sys.argv[2]
PORT = int(sys.argv[3]) if len(sys.argv) > 3 else 443
LOG = "/log/tls.log" if os.path.isdir("/log") else None


def log(msg):
    line = f"{datetime.datetime.now().isoformat(timespec='seconds')} {msg}"
    print(line, flush=True)
    if LOG:
        with open(LOG, "a") as f:
            f.write(line + "\n")


def printable(b):
    return "".join(chr(c) if 32 <= c < 127 or c in (10, 13) else "." for c in b)


ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.minimum_version = ssl.TLSVersion.TLSv1
ctx.maximum_version = ssl.TLSVersion.TLSv1_2
ctx.set_ciphers("ECDHE-RSA-AES256-SHA:DHE-RSA-AES256-SHA:AES256-SHA:AES256-SHA256:"
                "ECDHE-RSA-AES128-SHA256:AES128-SHA:@SECLEVEL=0")
ctx.load_cert_chain(CERT, KEY)


def handle(raw, peer):
    log(f"Verbindung von {peer[0]}:{peer[1]}")
    raw.settimeout(20)
    try:
        s = ctx.wrap_socket(raw, server_side=True)
    except ssl.SSLError as e:
        log(f"  HANDSHAKE ABGEBROCHEN: {e.reason or e}  ({e})")
        log("  -> Client lehnt das Zertifikat ab (prüft also) oder Cipher passt nicht")
        raw.close()
        return
    except Exception as e:
        log(f"  Handshake-Fehler: {type(e).__name__}: {e}")
        raw.close()
        return
    log(f"  HANDSHAKE OK: {s.version()} {s.cipher()[0]} -> Client nimmt selbstsigniertes Zertifikat an")
    total = b""
    try:
        while True:
            data = s.recv(4096)
            if not data:
                log("  Client hat geschlossen")
                break
            total += data
            log(f"  DATEN ({len(data)} Byte): {printable(data[:1500])}")
            log(f"  hex: {data[:200].hex(' ')}")
    except socket.timeout:
        log(f"  20 s keine weiteren Daten (insgesamt {len(total)} Byte)")
    except Exception as e:
        log(f"  Lesefehler: {type(e).__name__}: {e}")
    finally:
        try:
            s.close()
        except Exception:
            pass


srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("0.0.0.0", PORT))
srv.listen(8)
log(f"TLS-Lauscher auf {PORT}, Zertifikat {CERT}")
while True:
    c, peer = srv.accept()
    threading.Thread(target=handle, args=(c, peer), daemon=True).start()
