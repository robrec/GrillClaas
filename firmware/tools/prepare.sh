#!/bin/sh
# Erzeugt das TLS-Zertifikat und packt die Weboberfläche. Vor dem ersten Build ausführen.
set -e
cd "$(dirname "$0")/.."
mkdir -p main/certs
if [ ! -f main/certs/servercert.pem ]; then
  openssl req -x509 -newkey rsa:2048 -nodes -sha256 -days 7300 \
    -subj "/CN=api.grilleye.com" \
    -addext "subjectAltName=DNS:api.grilleye.com,DNS:grilleye.com" \
    -keyout main/certs/prvtkey.pem -out main/certs/servercert.pem 2>/dev/null
  echo "Zertifikat erzeugt: main/certs/servercert.pem"
else
  echo "Zertifikat vorhanden"
fi
gzip -9 -c main/web/index.html > main/web/index.html.gz
echo "Weboberfläche gepackt: $(wc -c < main/web/index.html.gz) Byte"
