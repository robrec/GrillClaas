#!/bin/sh
# Testet die Protokoll-Schicht auf dem PC (kein ESP nötig): sh test/run.sh
set -e
cd "$(dirname "$0")/.."
cc -Wall -Wextra -Wno-unused-parameter -I main -o /tmp/gc_test test/test_protocol.c main/gc_protocol.c
/tmp/gc_test
