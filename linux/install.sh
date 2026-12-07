#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_DIR="$HOME/.local/bin"
APP_DIR="$HOME/.local/share/applications"
ICON_DIR="$HOME/.local/share/icons/hicolor/scalable/apps"
SYSTEMD_DIR="$HOME/.config/systemd/user"

mkdir -p "$BIN_DIR" "$APP_DIR" "$ICON_DIR"

if [ ! -x "$DIR/lansound" ]; then
    echo "Compilando binarios primero..."
    bash "$DIR/build.sh"
fi

install -m 755 "$DIR/lansound" "$BIN_DIR/lansound"
echo "Instalado: $BIN_DIR/lansound"

if [ -x "$DIR/lansound-gui" ]; then
    install -m 755 "$DIR/lansound-gui" "$BIN_DIR/lansound-gui"
    echo "Instalado: $BIN_DIR/lansound-gui"

    if [ -f "$DIR/lansound.svg" ]; then
        install -m 644 "$DIR/lansound.svg" "$ICON_DIR/lansound.svg"
    fi

    cat > "$APP_DIR/lansound.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=LANsound
Comment=Transmision de audio en tiempo real por red local (LAN)
Exec=$BIN_DIR/lansound-gui
Icon=lansound
Terminal=false
Categories=AudioVideo;Audio;Network;
EOF
    echo "Lanzador instalado: $APP_DIR/lansound.desktop"
fi

if [ "${1:-}" = "--enable-service" ]; then
    MODE="${2:-recv}"
    mkdir -p "$SYSTEMD_DIR"
    cat > "$SYSTEMD_DIR/lansound.service" <<EOF
[Unit]
Description=LANsound Audio Streaming ($MODE)
After=network-online.target pipewire-pulse.service pulseaudio.service

[Service]
Type=simple
ExecStart=$BIN_DIR/lansound $MODE --quiet
Restart=always
RestartSec=3

[Install]
WantedBy=default.target
EOF
    systemctl --user daemon-reload
    systemctl --user enable --now lansound.service
    echo "Servicio systemd activado: lansound.service (modo: $MODE)"
fi

echo ""
echo "Listo. Asegurate de que $BIN_DIR esta en tu PATH."
echo "Comandos rapidos:"
echo "  lansound scan            # Buscar emisores Windows/Linux en la LAN"
echo "  lansound recv            # Conectarse automaticamente al emisor y escuchar"
echo "  lansound send            # Transmitir audio de este PC a la LAN"
echo "  lansound-gui             # Abrir interfaz grafica GTK3"
