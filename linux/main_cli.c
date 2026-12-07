#define _GNU_SOURCE
#include "engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;

static void handle_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

static void print_usage(void) {
    printf(
        "LANsound para Linux — Audio en tiempo real por LAN (compatible con Windows)\n\n"
        "Uso:\n"
        "  lansound send [opciones]         Transmite el audio de este PC (loopback PipeWire/PulseAudio)\n"
        "  lansound recv [IP] [opciones]    Recibe y reproduce audio de un emisor (auto-detecta si omites IP)\n"
        "  lansound scan                    Busca emisores LANsound activos en tu red local\n"
        "  lansound devices                 Lista dispositivos de audio disponibles\n"
        "  lansound --selftest              Ejecuta pruebas automaticas de red y buffer\n\n"
        "Opciones:\n"
        "  --port <puerto>                  Puerto UDP (por defecto: %d)\n"
        "  --name <nombre>                  Nombre visible en LAN (emisor)\n"
        "  --multicast                      Usa modo Multicast (%s)\n"
        "  --rate <48000|24000>             Frecuencia de muestreo (emisor, por defecto: 48000)\n"
        "  --channels <2|1>                 Canales: 2=Estereo, 1=Mono (emisor, por defecto: 2)\n"
        "  --latency <ms>                   Buffer de recepcion en ms (15, 30, 60, 120; defecto: 30)\n"
        "  --volume <0..150>                Volumen local en %% (receptor, por defecto: 100)\n"
        "  --device <nombre>                Dispositivo PulseAudio/PipeWire especifico\n"
        "  --quiet                          Sin barra de estado animada (ideal para systemd)\n",
        LNS_DEFAULT_AUDIO_PORT, LNS_DEFAULT_MULTICAST_GROUP);
}

static void render_vu_bar(float level, char *out, int width) {
    int filled = (int)(level * (float)width + 0.5f);
    if (filled < 0) filled = 0;
    if (filled > width) filled = width;
    for (int i = 0; i < width; i++) {
        out[i] = (i < filled) ? '#' : '-';
    }
    out[width] = '\0';
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 0;
    }

    if (strcmp(argv[1], "--selftest") == 0) {
        return lns_run_selftest();
    }
    if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        print_usage();
        return 0;
    }

    signal(SIGINT, handle_sig);
    signal(SIGTERM, handle_sig);

    if (strcmp(argv[1], "devices") == 0) {
        lns_device_info list[LNS_MAX_DEVICES];
        printf("=== Fuentes de captura (Loopback / Monitor) ===\n");
        int n = lns_list_audio_devices(1, list, LNS_MAX_DEVICES);
        for (int i = 0; i < n; i++) {
            printf("  [%d] %s%s\n", i, list[i].name, list[i].id[0] ? "" : " (auto)");
        }
        printf("\n=== Dispositivos de salida (Reproduccion) ===\n");
        n = lns_list_audio_devices(0, list, LNS_MAX_DEVICES);
        for (int i = 0; i < n; i++) {
            printf("  [%d] %s%s\n", i, list[i].name, list[i].id[0] ? "" : " (auto)");
        }
        return 0;
    }

    if (strcmp(argv[1], "scan") == 0) {
        lns_discovery *disc = lns_discovery_start();
        if (!disc) {
            fprintf(stderr, "Error: no se pudo abrir puerto UDP %d para descubrimiento.\n", LNS_DISCOVERY_PORT);
            return 1;
        }
        printf("Buscando emisores LANsound en la red local (Ctrl+C para salir)...\n");
        int last_n = -1;
        while (!g_stop) {
            lns_discovered_sender found[LNS_MAX_DISCOVERED];
            int n = lns_discovery_get(disc, found, LNS_MAX_DISCOVERED);
            if (n != last_n) {
                last_n = n;
                if (n == 0) {
                    printf("  (Sin emisores detectados aun...)\n");
                } else {
                    for (int i = 0; i < n; i++) {
                        printf("  * %s  (%s:%d)  %d kHz %s [%s]\n",
                               found[i].stream_name, found[i].ip, found[i].audio_port,
                               found[i].sample_rate / 1000,
                               found[i].channels == 2 ? "Estereo" : "Mono",
                               found[i].delivery_mode);
                    }
                }
                fflush(stdout);
            }
            usleep(300000);
        }
        lns_discovery_stop(disc);
        return 0;
    }

    int is_send = (strcmp(argv[1], "send") == 0);
    int is_recv = (strcmp(argv[1], "recv") == 0);
    if (!is_send && !is_recv) {
        fprintf(stderr, "Comando desconocido: %s\n\n", argv[1]);
        print_usage();
        return 1;
    }

    int port = LNS_DEFAULT_AUDIO_PORT;
    int rate = 48000;
    int channels = 2;
    int multicast = 0;
    int latency_ms = 30;
    int volume = 100;
    int quiet = 0;
    const char *name = "";
    const char *device = "";
    char target_ip[128] = {0};

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) name = argv[++i];
        else if (strcmp(argv[i], "--rate") == 0 && i + 1 < argc) rate = atoi(argv[++i]);
        else if (strcmp(argv[i], "--channels") == 0 && i + 1 < argc) channels = atoi(argv[++i]);
        else if (strcmp(argv[i], "--latency") == 0 && i + 1 < argc) latency_ms = atoi(argv[++i]);
        else if (strcmp(argv[i], "--volume") == 0 && i + 1 < argc) volume = atoi(argv[++i]);
        else if (strcmp(argv[i], "--device") == 0 && i + 1 < argc) device = argv[++i];
        else if (strcmp(argv[i], "--multicast") == 0) multicast = 1;
        else if (strcmp(argv[i], "--quiet") == 0) quiet = 1;
        else if (argv[i][0] != '-' && is_recv && target_ip[0] == '\0') {
            snprintf(target_ip, sizeof(target_ip), "%s", argv[i]);
        }
    }

    char err[256] = {0};

    if (is_send) {
        lns_sender *sender = lns_sender_create();
        if (!lns_sender_start(sender, device, name, port, rate, channels, multicast, LNS_DEFAULT_MULTICAST_GROUP, 0, err, sizeof(err))) {
            fprintf(stderr, "Error al iniciar emisor: %s\n", err);
            lns_sender_destroy(sender);
            return 1;
        }

        char ips[256];
        lns_get_local_ips(ips, sizeof(ips));
        printf("LANsound Emisor activo | Tu IP LAN: %s | Puerto UDP: %d (%s)\n",
               ips, port, multicast ? "Multicast" : "Unicast");
        printf("Pulsa Ctrl+C para detener.\n");
        fflush(stdout);

        while (!g_stop) {
            if (!quiet) {
                lns_sender_stats st;
                lns_sender_get_stats(sender, &st);
                char vu[17];
                float pk = st.peak_l > st.peak_r ? st.peak_l : st.peak_r;
                render_vu_bar(pk, vu, 16);
                printf("\r[%s] %-34s | %6.1f kbps | Clientes: %d | Pkts: %llu   ",
                       vu, st.status_text, st.bitrate_kbps, st.client_count,
                       (unsigned long long)st.packets_sent);
                fflush(stdout);
            }
            usleep(120000);
        }
        if (!quiet) printf("\n");
        lns_sender_destroy(sender);
        return 0;
    }

    /* Receiver mode: if no IP specified and not multicast, auto-discover first LAN sender */
    if (!multicast && target_ip[0] == '\0') {
        lns_discovery *disc = lns_discovery_start();
        if (!disc) {
            fprintf(stderr, "Especifica la IP del emisor: lansound recv <IP>\n");
            return 1;
        }
        printf("Buscando emisor LANsound automaticamente en la LAN (Ctrl+C para cancelar)...\n");
        fflush(stdout);
        while (!g_stop && target_ip[0] == '\0') {
            lns_discovered_sender found[8];
            int n = lns_discovery_get(disc, found, 8);
            if (n > 0) {
                snprintf(target_ip, sizeof(target_ip), "%s", found[0].ip);
                port = found[0].audio_port;
                multicast = (strcmp(found[0].delivery_mode, "multicast") == 0);
                printf("Detectado: %s (%s:%d) [%s]\n",
                       found[0].stream_name, target_ip, port, found[0].delivery_mode);
                fflush(stdout);
                break;
            }
            usleep(200000);
        }
        lns_discovery_stop(disc);
        if (g_stop) return 0;
    }

    lns_receiver *recv = lns_receiver_create();
    if (!lns_receiver_start(recv, device, target_ip, port, multicast, LNS_DEFAULT_MULTICAST_GROUP,
                            latency_ms, volume, 0, 0, err, sizeof(err))) {
        fprintf(stderr, "Error al iniciar receptor: %s\n", err);
        lns_receiver_destroy(recv);
        return 1;
    }

    printf("LANsound Receptor conectado | Latencia: %d ms | Volumen: %d%% | Ctrl+C para salir.\n",
           latency_ms, volume);
    fflush(stdout);

    while (!g_stop) {
        if (!quiet) {
            lns_receiver_stats st;
            lns_receiver_get_stats(recv, &st);
            char vu[17];
            float pk = st.peak_l > st.peak_r ? st.peak_l : st.peak_r;
            render_vu_bar(pk, vu, 16);
            printf("\r[%s] Buf:%5.1fms | %6.1f kbps | Loss:%4.2f%% | Pkts:%llu   ",
                   vu, st.buffer_ms, st.bitrate_kbps, st.packet_loss_pct,
                   (unsigned long long)st.packets_received);
            fflush(stdout);
        }
        usleep(120000);
    }
    if (!quiet) printf("\n");
    lns_receiver_destroy(recv);
    return 0;
}
