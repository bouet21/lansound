<div align="center">

# 🔊 LANsound

**Transmite el audio de un PC a uno o varios PCs en tu red local (LAN / Wi-Fi) en tiempo real.**

*Ultra ligero (~86 KB) · Un solo ejecutable portátil · Sin drivers virtuales · Nativo para Windows 10/11*

[![Release](https://img.shields.io/github/v/release/bouet21/lansound?style=for-the-badge&color=3B82F6&label=Descarga)](https://github.com/bouet21/lansound/releases/latest)
[![Platform](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/bouet21/lansound/releases/latest)
[![Size](https://img.shields.io/badge/Tama%C3%B1o-~86%20KB-22C55E?style=for-the-badge)](https://github.com/bouet21/lansound/releases/latest)
[![Dependencies](https://img.shields.io/badge/Dependencias-Cero-10B981?style=for-the-badge)](#compilar-desde-el-c%C3%B3digo-fuente)
[![License](https://img.shields.io/badge/Licencia-MIT-A855F7?style=for-the-badge)](LICENSE)

</div>

---

## ✨ Características

- **⚡ Ultra ligero y portátil**: Un único archivo `LANsound.exe` de **~86 KB**, sin instalador, sin DLLs ni runtimes que instalar (usa .NET Framework 4.8 y APIs nativas de Windows). Solo cópialo a los otros PCs de tu red y ejecútalo.
- **🎧 Captura WASAPI Loopback nativa**: Captura exactamente lo que suena en tu PC sin activar *Mezcla Estéreo* ni instalar cables virtuales. Si cambias de altavoces a auriculares en Windows, **te sigue automáticamente**.
- **📡 1 a muchos PCs simultáneos**:
  - **Unicast automático *(Recomendado)***: Funciona perfecto tanto en Wi-Fi como en Ethernet; conecta todos los PCs que quieras a la vez y visualiza en tiempo real quién está escuchando.
  - **Multicast (`239.255.77.77`)**: Envía un único flujo UDP para redes cableadas con muchos receptores.
- **🔍 Autodescubrimiento en LAN**: Los receptores detectan automáticamente los emisores activos en tu red (UDP `55124`) para conectarse con un simple doble clic.
- **⏱️ Baja latencia y sin desincronización**: Buffer adaptativo configurable (`15 / 30 / 60 / 120 ms`) con compensación suave de deriva de reloj (**PLL**) y prioridad **MMCSS Pro Audio** en Windows.
- **🪟 Integración total con Windows**:
  - Tema oscuro nativo (barra de título DWM oscura y soporte HiDPI Per-Monitor V2) con medidores VU estéreo en tiempo real.
  - Icono en la **bandeja del sistema** (System Tray) con indicador visual de estado y menú rápido.
  - **Iniciar con Windows** (arranque silencioso en la bandeja + transmisión/conexión automática).
  - Botón **Firewall LAN** integrado para abrir los puertos UDP `55123–55124` en red privada con un clic.

---

## 🚀 Inicio rápido

### 1. Descarga
Descarga **`LANsound.exe`** desde la sección de [**Releases**](https://github.com/bouet21/lansound/releases/latest) y cópialo tanto en el PC que emitirá el audio como en los PCs que lo escucharán.

### 2. En el PC Emisor (envía el audio)
1. Abre `LANsound.exe` en la pestaña **Transmitir (Emisor)**.
2. Deja el dispositivo en **Predeterminado de Windows (automático)** o elige una salida concreta.
3. Pulsa **Iniciar transmisión**.
4. *(Primera vez)* Si el Firewall de Windows bloquea la conexión en tu red local, pulsa **Firewall LAN** abajo a la derecha.

### 3. En los PCs Receptores (escuchan el audio)
1. Abre `LANsound.exe` y cambia a la pestaña **Recibir (Receptor)**.
2. Haz **doble clic** sobre tu PC emisor en la lista de emisores detectados (o escribe su IP LAN manualmente).
3. Ajusta la latencia (`15 ms` en cable, `30 ms` recomendado en Wi-Fi) y el volumen local si lo deseas.
4. Pulsa **Conectar y escuchar**.

---

## 🏗️ Cómo funciona

```mermaid
flowchart LR
    subgraph PC_Emisor["🖥️ PC Emisor"]
        W1["WASAPI Loopback\n(Audio del sistema)"] --> R1["Resampler PCM16\n(48/24 kHz · 5 ms/pkt)"]
        R1 --> S1["Motor UDP\n(Puerto 55123 + Beacon 55124)"]
    end

    S1 -- "UDP Unicast / Multicast\n(Red Local LAN / Wi-Fi)" --> RX1["💻 PC Receptor 1\nJitter Buffer + PLL → WASAPI"]
    S1 -- "UDP Unicast / Multicast" --> RX2["💻 PC Receptor 2\nJitter Buffer + PLL → WASAPI"]
    S1 -- "UDP Unicast / Multicast" --> RX3["💻 PC Receptor N\nJitter Buffer + PLL → WASAPI"]
```

### Perfiles de calidad y consumo de red

| Perfil | Formato | Ancho de banda | Uso recomendado |
| :--- | :--- | :---: | :--- |
| **Estudio** *(por defecto)* | 48 kHz · 16-bit Estéreo | ~1.54 Mbps | Música, juegos, películas (calidad sin pérdida) |
| **Compacto** | 48 kHz · 16-bit Mono | ~768 kbps | Voz, altavoces mono, ahorro de red |
| **Ligero** | 24 kHz · 16-bit Estéreo | ~768 kbps | Wi-Fi saturado o señal débil |

### Puertos de red utilizados

| Puerto | Protocolo | Función |
| :---: | :---: | :--- |
| `55123` *(configurable)* | UDP | Flujo de audio PCM + registro/keepalive de receptores |
| `55124` | UDP | Autodescubrimiento de emisores en la red local (Broadcast + Multicast `239.255.77.78`) |

---

## ⌨️ Argumentos de línea de comandos

Puedes automatizar el inicio o crear accesos directos personalizados con estos flags:

| Argumento | Descripción |
| :--- | :--- |
| `--minimized` / `-m` | Inicia oculto directamente en la bandeja del sistema |
| `--autostart` / `-a` | Inicia automáticamente la transmisión o conexión al abrirse |
| `--mode sender\|receiver` | Fuerza el modo Emisor o Receptor |
| `--target <IP>` | Define la IP o nombre de equipo del emisor en modo Receptor |
| `--port <puerto>` | Define el puerto UDP de audio (por defecto `55123`) |
| `--multi` | Permite abrir varias instancias en el mismo PC (útil para pruebas) |
| `--selftest` | Ejecuta el autodiagnóstico de WASAPI, resampleo y loopback UDP local |

**Ejemplo** (iniciar un PC receptor silenciosamente y conectado automáticamente):
```powershell
LANsound.exe --mode receiver --target 192.168.1.10 --minimized --autostart
```

---

## 🛠️ Compilar desde el código fuente

**No necesitas instalar Visual Studio ni ningún SDK externo.** El script `build.ps1` compila directamente usando el compilador C# integrado en Windows (`csc.exe` de .NET Framework 4.8):

```powershell
git clone https://github.com/bouet21/lansound.git
cd lansound
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

Esto generará `LANsound.exe` (~86 KB) con el icono y manifiesto DPI embebidos. Para verificar que todo funciona en tu equipo:

```powershell
.\LANsound.exe --selftest
```

### Estructura del proyecto

```text
LANsound/
├── src/
│   ├── Program.cs            # Punto de entrada, CLI y autodiagnóstico (--selftest)
│   ├── MainForm.cs           # Interfaz nativa Windows 11 oscura, VU meter y System Tray
│   ├── AudioSender.cs        # Captura WASAPI Loopback, control de clientes y envío UDP
│   ├── AudioReceiver.cs      # Recepción UDP, descubrimiento LAN, Jitter Buffer PLL y WASAPI Render
│   ├── WasapiInterop.cs      # Definiciones COM Core Audio (WASAPI), MMCSS y DWM
│   ├── AudioDevices.cs       # Enumeración y seguimiento automático de dispositivos Windows
│   ├── Resampler.cs          # Conversor PCM (Float32/Int16/Int24/Int32, downmix y resampleo)
│   ├── Protocol.cs           # Protocolo binario ligero LNSA y beacons de descubrimiento
│   ├── Config.cs             # Persistencia en %APPDATA%, Inicio con Windows y Firewall
│   └── TrayIconGenerator.cs  # Generación vectorial de iconos de estado en memoria
├── app.manifest              # Manifiesto Win32 (Per-Monitor V2 DPI y estilos visuales)
├── build.ps1                 # Script de compilación sin dependencias
├── LICENSE                   # Licencia MIT
└── README.md
```

---

## 📄 Licencia

Distribuido bajo licencia **MIT**. Consulta [LICENSE](LICENSE) para más información.
