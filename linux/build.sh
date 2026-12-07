#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$DIR"

CC="${CC:-gcc}"
CFLAGS="-O2 -Wall -Wextra -std=gnu99"

echo "Compilando lansound (CLI / daemon)..."
$CC $CFLAGS engine.c main_cli.c -o lansound -lpthread -lm -ldl
strip --strip-unneeded lansound 2>/dev/null || true
echo "  -> $(pwd)/lansound ($(du -h lansound | cut -f1))"

if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists gtk+-3.0; then
    echo "Compilando lansound-gui (GTK3)..."
    $CC $CFLAGS engine.c main_gui.c -o lansound-gui $(pkg-config --cflags --libs gtk+-3.0) -lpthread -lm -ldl
    strip --strip-unneeded lansound-gui 2>/dev/null || true
    echo "  -> $(pwd)/lansound-gui ($(du -h lansound-gui | cut -f1))"
else
    echo "Aviso: GTK3 dev (libgtk-3-dev / gtk3-devel) no instalado; solo se compilo 'lansound' (CLI)."
fi

echo "Compilacion completada."
