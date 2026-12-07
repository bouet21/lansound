<div align="center">

# 🔊 LANsound

**Transmite el audio de un PC a uno o varios PCs en tu red local (LAN / Wi-Fi) en tiempo real.**

*Windows ↔ Linux totalmente compatibles · Ultra ligero (< 90 KB) · Sin drivers virtuales · Cero dependencias*

[![Release](https://img.shields.io/github/v/release/bouet21/lansound?style=for-the-badge&color=3B82F6&label=Descarga)](https://github.com/bouet21/lansound/releases/latest)
[![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/bouet21/lansound/releases/latest)
[![Linux](https://img.shields.io/badge/Linux-PipeWire%20%7C%20PulseAudio-FCC624?style=for-the-badge&logo=linux&logoColor=black)](https://github.com/bouet21/lansound/releases/latest)
[![Size](https://img.shields.io/badge/Tama%C3%B1o-55--86%20KB-22C55E?style=for-the-badge)](https://github.com/bouet21/lansound/releases/latest)
[![License](https://img.shields.io/badge/Licencia-MIT-A855F7?style=for-the-badge)](LICENSE)

</div>

---

## ✨ Características

- **🌍 Multiplataforma Windows ↔ Linux**: Emite desde Windows hacia Linux, desde Linux hacia Windows, o entre varios PCs de cualquier combinación usando el mismo protocolo binario ligero (`LNSA`).
- **⚡ Ultra ligero y portátil**:
  - **Windows**: un único `LANsound.exe` de **~86 KB** (cero DLLs ni instaladores).
  - **Linux**: binario nativo en C de **~55 KB** (CLI/daemon) y **~84 KB** (interfaz gráfica GTK3 oscura).
- **🎧 Captura de audio del sistema nativa**:
  - **Windows**: **WASAPI Loopback** (sin *Mezcla Estéreo* ni cables virtuales) con seguimiento automático si cambias de altavoces a auriculares.
  - **Linux**: **PipeWire / PulseAudio** (`libpulse-simple` cargado dinámicamente, con fallback a `parec`/`pacat`/`aplay`).
- **📡 1 a muchos PCs simultáneos**:
  - **Unicast automático *(Recomendado)***: Funciona perfecto tanto en Wi-Fi como en Ethernet; conecta todos los PCs que quieras a la vez y visualiza en tiempo real quién está escuchando.
  - **Multicast (`239.255.77.77`)**: Envía un único flujo UDP para redes cableadas con muchos receptores.
- **🔍 Autodescubrimiento en LAN**: Los receptores detectan automáticamente cualquier emisor activo en tu red (UDP `55124`) para conectarse con un doble clic (o sin escribir ninguna IP en Linux CLI).
- **⏱️ Baja latencia y sin desincronización**: Buffer adaptativo configurable (`15 / 30 / 60 / 120 ms`) con compensación suave de deriva de reloj (**PLL**) y prioridad de audio en tiempo real.
- **🪟🐧 Integración total con el sistema**:
  - **Windows**: tema oscuro DWM, HiDPI, medidor VU estéreo, bandeja del sistema, **Iniciar con Windows** (silencioso + autoarranque) y botón **Firewall LAN**.
  - **Linux**: interfaz oscura GTK3 con VU meter Cairo, lanzador `.desktop`, autoinicio XDG (`~/.config/autostart`) y servicio **`systemd --user`** para arranque automático en segundo plano.

---

## 🚀 Inicio rápido

### 🪟 Windows (10 / 11)
1. Descarga **`LANsound.exe`** desde [**Releases**](https://github.com/bouet21/lansound/releases/latest).
2. **En el PC Emisor**: abre `LANsound.exe` → pestaña **Transmitir (Emisor)** → pulsa **Iniciar transmisión** *(la primera vez, pulsa **Firewall LAN** abajo a la derecha si Windows bloquea la red local)*.
3. **En los PCs Receptores**: abre `LANsound.exe` → pestaña **Recibir (Receptor)** → haz **doble clic** sobre tu emisor detectado y listo.

### 🐧 Linux (Ubuntu, Debian, Fedora, Arch, Mint, SteamOS, Raspberry Pi...)
1. Descarga y descomprime **`lansound-linux-x86_64.tar.gz`** desde [**Releases**](https://github.com/bouet21/lansound/releases/latest):
   ```bash
   tar -xzf lansound-linux-x86_64.tar.gz
   cd lansound-linux-x86_64
   ./install.sh
   ```
2. **Con interfaz gráfica (GTK3 oscura)**:
   ```bash
   lansound-gui
   ```
   *(También aparecerá **LANsound** directamente en tu menú de aplicaciones).*
3. **Desde terminal / headless / servidor**:
   ```bash
   lansound scan            # Ver emisores Windows/Linux activos en la LAN
   lansound recv            # Autodetectar emisor en la LAN y reproducir audio
   lansound recv 192.168.1.10 --latency 15
   lansound send            # Transmitir el audio de tu PC Linux a Windows/Linux
   ```
4. **Inicio automático en segundo plano (`systemd --user`)**:
   ```bash
   ./install.sh --enable-service recv    # Arranca como receptor al iniciar sesión
   # o bien:
   ./install.sh --enable-service send    # Arranca como emisor al iniciar sesión
   ```

---

## 🏗️ Arquitectura

```mermaid
flowchart LR
    subgraph Emisor["🖥️ Emisor (Windows WASAPI / Linux PipeWire·Pulse)"]
        W1["Loopback del sistema"] --> R1["PCM16 (48/24 kHz · 5 ms/pkt)"]
        R1 --> S1["Motor UDP\n(Puerto 55123 + Beacon 55124)"]
    end

    S1 -- "UDP Unicast / Multicast\n(Red Local LAN / Wi-Fi)" --> RX1["🪟 PC Windows\nJitter Buffer + PLL → WASAPI"]
    S1 -- "UDP Unicast / Multicast" --> RX2["🐧 PC Linux\nJitter Buffer + PLL → PipeWire/Pulse"]
    S1 -- "UDP Unicast / Multicast" --> RX3["💻 Otros PCs en la LAN"]
```

### Perfiles de calidad y puertos

| Perfil | Formato | Ancho de banda | Uso recomendado |
| :--- | :--- | :---: | :--- |
| **Estudio** *(por defecto)* | 48 kHz · 16-bit Estéreo | ~1.54 Mbps | Música, juegos, películas (calidad sin pérdida) |
| **Compacto** | 48 kHz · 16-bit Mono | ~768 kbps | Voz, altavoces mono, ahorro de red |
| **Ligero** | 24 kHz · 16-bit Estéreo | ~768 kbps | Wi-Fi saturado o señal débil |

| Puerto | Protocolo | Función |
| :---: | :---: | :--- |
| `55123` *(configurable)* | UDP | Flujo de audio PCM + registro/keepalive de receptores |
| `55124` | UDP | Autodescubrimiento de emisores en LAN (Broadcast + Multicast `239.255.77.78`) |

---

## ⌨️ Argumentos de línea de comandos

### Windows (`LANsound.exe`) y Linux GUI (`lansound-gui`)
| Argumento | Descripción |
| :--- | :--- |
| `--minimized` / `-m` | Inicia oculto/minimizado |
| `--autostart` / `-a` | Inicia automáticamente la transmisión o conexión al abrirse |
| `--mode sender\|receiver` | Fuerza el modo Emisor o Receptor |
| `--target <IP>` | Define la IP o nombre de equipo del emisor en modo Receptor |
| `--port <puerto>` | Define el puerto UDP de audio (por defecto `55123`) |
| `--multi` *(solo Windows)* | Permite abrir varias instancias en el mismo PC |
| `--selftest` | Ejecuta las pruebas automáticas de protocolo, jitter buffer y loopback UDP |

---

## 🛠️ Compilar desde el código fuente

### En Windows (sin instalar Visual Studio ni SDKs)
Usa el compilador integrado de Windows (`.NET Framework 4.8`):
```powershell
git clone https://github.com/bouet21/lansound.git
cd lansound
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

### En Linux (x86_64, ARM64, Raspberry Pi...)
Solo necesitas `gcc` para la versión CLI (no requiere `libpulse-dev`); añade `libgtk-3-dev` si deseas también la interfaz gráfica:
```bash
git clone https://github.com/bouet21/lansound.git
cd lansound/linux
./build.sh
./lansound --selftest
```

### Estructura del proyecto

```text
LANsound/
├── src/                      # Código fuente Windows (C# · WASAPI + WinForms oscuro)
│   ├── Program.cs
│   ├── MainForm.cs
│   ├── AudioSender.cs
│   ├── AudioReceiver.cs
│   ├── WasapiInterop.cs
│   ├── AudioDevices.cs
│   ├── Resampler.cs
│   ├── Protocol.cs
│   ├── Config.cs
│   └── TrayIconGenerator.cs
├── linux/                    # Código fuente Linux (C99 · PipeWire/PulseAudio + GTK3)
│   ├── engine.h / engine.c   # Motor de audio, protocolo LNSA y Jitter Buffer PLL
│   ├── main_cli.c            # Binario CLI / daemon ultra ligero (lansound)
│   ├── main_gui.c            # Interfaz gráfica nativa oscura GTK3 (lansound-gui)
│   ├── build.sh              # Compilador rápido (CLI + GTK3 opcional)
│   ├── install.sh            # Instalador de usuario + lanzador .desktop + systemd
│   └── lansound.svg          # Icono vectorial
├── .github/workflows/        # CI automático en Ubuntu (compilación + --selftest)
├── app.manifest              # Manifiesto Win32 (Per-Monitor V2 DPI)
├── build.ps1                 # Script de compilación Windows
├── LICENSE                   # Licencia MIT
└── README.md
```

---

## 📄 Licencia

Distribuido bajo licencia **MIT**. Consulta [LICENSE](LICENSE) para más información.
