#define _GNU_SOURCE
#include "engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#include <unistd.h>
#include <time.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <ifaddrs.h>
#include <net/if.h>

/* ============================================================================
 * Dynamic libpulse-simple loader (works on both PipeWire and PulseAudio
 * without requiring libpulse-dev headers at compile time!)
 * ============================================================================ */

typedef enum {
    PA_STREAM_NODIRECTION = 0,
    PA_STREAM_PLAYBACK    = 1,
    PA_STREAM_RECORD      = 2
} pa_stream_direction_t;

typedef enum {
    PA_SAMPLE_S16LE = 3
} pa_sample_format_t;

typedef struct {
    pa_sample_format_t format;
    uint32_t rate;
    uint8_t channels;
} pa_sample_spec;

typedef struct {
    uint32_t maxlength;
    uint32_t tlength;
    uint32_t prebuf;
    uint32_t minreq;
    uint32_t fragsize;
} pa_buffer_attr;

typedef struct pa_simple pa_simple;

typedef pa_simple *(*fn_pa_simple_new)(
    const char *server, const char *name, pa_stream_direction_t dir,
    const char *dev, const char *stream_name, const pa_sample_spec *ss,
    const void *map, const pa_buffer_attr *attr, int *error);
typedef int (*fn_pa_simple_read)(pa_simple *s, void *data, size_t bytes, int *error);
typedef int (*fn_pa_simple_write)(pa_simple *s, const void *data, size_t bytes, int *error);
typedef void (*fn_pa_simple_free)(pa_simple *s);
typedef const char *(*fn_pa_strerror)(int error);

static struct {
    int initialized;
    int available;
    void *handle;
    fn_pa_simple_new   simple_new;
    fn_pa_simple_read  simple_read;
    fn_pa_simple_write simple_write;
    fn_pa_simple_free  simple_free;
    fn_pa_strerror     strerror_fn;
} g_pa = {0};

static pthread_mutex_t g_pa_lock = PTHREAD_MUTEX_INITIALIZER;

static int load_pulse_simple(void) {
    pthread_mutex_lock(&g_pa_lock);
    if (!g_pa.initialized) {
        g_pa.initialized = 1;
        g_pa.handle = dlopen("libpulse-simple.so.0", RTLD_LAZY);
        if (!g_pa.handle) {
            g_pa.handle = dlopen("libpulse-simple.so", RTLD_LAZY);
        }
        if (g_pa.handle) {
            g_pa.simple_new   = (fn_pa_simple_new)dlsym(g_pa.handle, "pa_simple_new");
            g_pa.simple_read  = (fn_pa_simple_read)dlsym(g_pa.handle, "pa_simple_read");
            g_pa.simple_write = (fn_pa_simple_write)dlsym(g_pa.handle, "pa_simple_write");
            g_pa.simple_free  = (fn_pa_simple_free)dlsym(g_pa.handle, "pa_simple_free");
            g_pa.strerror_fn  = (fn_pa_strerror)dlsym(g_pa.handle, "pa_strerror");
            if (g_pa.simple_new && g_pa.simple_read && g_pa.simple_write && g_pa.simple_free) {
                g_pa.available = 1;
            }
        }
    }
    int ok = g_pa.available;
    pthread_mutex_unlock(&g_pa_lock);
    return ok;
}

/* ============================================================================
 * Utilities
 * ============================================================================ */

double lns_now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void get_hostname_safe(char *out, size_t size) {
    if (gethostname(out, size - 1) != 0) {
        snprintf(out, size, "linux-pc");
    } else {
        out[size - 1] = '\0';
    }
}

void lns_get_local_ips(char *out_buf, size_t out_size) {
    out_buf[0] = '\0';
    struct ifaddrs *ifaddr = NULL;
    if (getifaddrs(&ifaddr) != 0) return;

    size_t pos = 0;
    for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;

        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
        char ip[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip))) continue;
        if (strncmp(ip, "169.254.", 8) == 0) continue;

        if (pos > 0 && pos + 5 < out_size) {
            pos += (size_t)snprintf(out_buf + pos, out_size - pos, "  |  ");
        }
        if (pos + strlen(ip) + 1 < out_size) {
            pos += (size_t)snprintf(out_buf + pos, out_size - pos, "%s", ip);
        }
    }
    freeifaddrs(ifaddr);

    if (out_buf[0] == '\0') {
        snprintf(out_buf, out_size, "Sin red LAN detectada");
    }
}

/* Resolve default monitor source name via pactl (or fallback to @DEFAULT_MONITOR@) */
static void resolve_default_monitor(char *out, size_t out_size) {
    out[0] = '\0';
    FILE *fp = popen("pactl get-default-sink 2>/dev/null", "r");
    if (fp) {
        char line[220];
        if (fgets(line, sizeof(line), fp)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ')) {
                line[--len] = '\0';
            }
            if (len > 0) {
                snprintf(out, out_size, "%s.monitor", line);
            }
        }
        pclose(fp);
    }
    if (out[0] == '\0') {
        snprintf(out, out_size, "@DEFAULT_MONITOR@");
    }
}

int lns_list_audio_devices(int capture_monitors, lns_device_info *out_list, int max_count) {
    if (!out_list || max_count <= 0) return 0;
    int count = 0;

    snprintf(out_list[count].id, sizeof(out_list[count].id), "%s", "");
    snprintf(out_list[count].name, sizeof(out_list[count].name), "%s",
             capture_monitors
                 ? "Predeterminado del sistema (Monitor loopback)"
                 : "Predeterminado del sistema (PipeWire / PulseAudio)");
    out_list[count].is_default = 1;
    count++;

    const char *cmd = capture_monitors
        ? "pactl list short sources 2>/dev/null"
        : "pactl list short sinks 2>/dev/null";

    FILE *fp = popen(cmd, "r");
    if (!fp) return count;

    char line[512];
    while (fgets(line, sizeof(line), fp) && count < max_count) {
        /* Format: <index>\t<name>\t<driver>\t<spec>\t<state> */
        char *tab1 = strchr(line, '\t');
        if (!tab1) continue;
        char *name_start = tab1 + 1;
        char *tab2 = strchr(name_start, '\t');
        if (tab2) *tab2 = '\0';
        size_t len = strlen(name_start);
        while (len > 0 && (name_start[len - 1] == '\n' || name_start[len - 1] == '\r')) {
            name_start[--len] = '\0';
        }
        if (len == 0) continue;

        /* For capture mode, prioritize .monitor sources first (include others too) */
        if (capture_monitors && strstr(name_start, ".monitor") == NULL) {
            continue;
        }

        snprintf(out_list[count].id, sizeof(out_list[count].id), "%s", name_start);
        snprintf(out_list[count].name, sizeof(out_list[count].name), "%s", name_start);
        out_list[count].is_default = 0;
        count++;
    }
    pclose(fp);
    return count;
}

/* ============================================================================
 * Configuration & Linux Autostart (~/.config/lansound/config.ini)
 * ============================================================================ */

static void get_config_dir(char *out, size_t size) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        snprintf(out, size, "%s/lansound", xdg);
    } else {
        const char *home = getenv("HOME");
        if (!home) home = "/tmp";
        snprintf(out, size, "%s/.config/lansound", home);
    }
}

static void mkdir_p(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

void lns_config_defaults(lns_config *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->mode, sizeof(cfg->mode), "receiver");
    get_hostname_safe(cfg->stream_name, sizeof(cfg->stream_name));
    cfg->audio_port = LNS_DEFAULT_AUDIO_PORT;
    snprintf(cfg->delivery_mode, sizeof(cfg->delivery_mode), "unicast");
    snprintf(cfg->multicast_group, sizeof(cfg->multicast_group), "%s", LNS_DEFAULT_MULTICAST_GROUP);
    cfg->sample_rate = 48000;
    cfg->channels = 2;
    cfg->latency_ms = 30;
    cfg->volume_percent = 100;
    cfg->autostart_stream = 0;
}

void lns_config_load(lns_config *cfg) {
    lns_config_defaults(cfg);
    char dir[400], path[512];
    get_config_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/config.ini", dir);

    FILE *fp = fopen(path, "r");
    if (!fp) return;

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (len == 0 || line[0] == '#' || line[0] == ';') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line;
        char *v = eq + 1;

        if (strcmp(k, "Mode") == 0 && (strcmp(v, "sender") == 0 || strcmp(v, "receiver") == 0))
            snprintf(cfg->mode, sizeof(cfg->mode), "%s", v);
        else if (strcmp(k, "StreamName") == 0 && v[0])
            snprintf(cfg->stream_name, sizeof(cfg->stream_name), "%s", v);
        else if (strcmp(k, "AudioPort") == 0) {
            int p = atoi(v);
            if (p >= 1024 && p <= 65535) cfg->audio_port = p;
        } else if (strcmp(k, "DeliveryMode") == 0 && (strcmp(v, "unicast") == 0 || strcmp(v, "multicast") == 0))
            snprintf(cfg->delivery_mode, sizeof(cfg->delivery_mode), "%s", v);
        else if (strcmp(k, "MulticastGroup") == 0 && v[0])
            snprintf(cfg->multicast_group, sizeof(cfg->multicast_group), "%s", v);
        else if (strcmp(k, "SampleRate") == 0) {
            int r = atoi(v);
            if (r == 48000 || r == 24000) cfg->sample_rate = r;
        } else if (strcmp(k, "Channels") == 0) {
            int c = atoi(v);
            if (c == 1 || c == 2) cfg->channels = c;
        } else if (strcmp(k, "SenderDevice") == 0)
            snprintf(cfg->sender_device, sizeof(cfg->sender_device), "%s", v);
        else if (strcmp(k, "ReceiverDevice") == 0)
            snprintf(cfg->receiver_device, sizeof(cfg->receiver_device), "%s", v);
        else if (strcmp(k, "LastTargetIp") == 0)
            snprintf(cfg->last_target_ip, sizeof(cfg->last_target_ip), "%s", v);
        else if (strcmp(k, "LatencyMs") == 0) {
            int l = atoi(v);
            if (l >= 10 && l <= 250) cfg->latency_ms = l;
        } else if (strcmp(k, "VolumePercent") == 0) {
            int vol = atoi(v);
            if (vol >= 0 && vol <= 150) cfg->volume_percent = vol;
        } else if (strcmp(k, "AutoStartStream") == 0)
            cfg->autostart_stream = (strcmp(v, "1") == 0 || strcmp(v, "True") == 0 || strcmp(v, "true") == 0);
    }
    fclose(fp);
}

void lns_config_save(const lns_config *cfg) {
    char dir[400], path[512];
    get_config_dir(dir, sizeof(dir));
    mkdir_p(dir);
    snprintf(path, sizeof(path), "%s/config.ini", dir);

    FILE *fp = fopen(path, "w");
    if (!fp) return;
    fprintf(fp, "# LANsound Linux configuration\n");
    fprintf(fp, "Mode=%s\n", cfg->mode);
    fprintf(fp, "StreamName=%s\n", cfg->stream_name);
    fprintf(fp, "AudioPort=%d\n", cfg->audio_port);
    fprintf(fp, "DeliveryMode=%s\n", cfg->delivery_mode);
    fprintf(fp, "MulticastGroup=%s\n", cfg->multicast_group);
    fprintf(fp, "SampleRate=%d\n", cfg->sample_rate);
    fprintf(fp, "Channels=%d\n", cfg->channels);
    fprintf(fp, "SenderDevice=%s\n", cfg->sender_device);
    fprintf(fp, "ReceiverDevice=%s\n", cfg->receiver_device);
    fprintf(fp, "LastTargetIp=%s\n", cfg->last_target_ip);
    fprintf(fp, "LatencyMs=%d\n", cfg->latency_ms);
    fprintf(fp, "VolumePercent=%d\n", cfg->volume_percent);
    fprintf(fp, "AutoStartStream=%s\n", cfg->autostart_stream ? "True" : "False");
    fclose(fp);
}

static void get_autostart_path(char *out, size_t size) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        snprintf(out, size, "%s/autostart/lansound.desktop", xdg);
    } else {
        const char *home = getenv("HOME");
        if (!home) home = "/tmp";
        snprintf(out, size, "%s/.config/autostart/lansound.desktop", home);
    }
}

int lns_autostart_is_enabled(void) {
    char path[512];
    get_autostart_path(path, sizeof(path));
    return access(path, F_OK) == 0 ? 1 : 0;
}

int lns_autostart_set(int enable, const char *exec_path, int autostart_stream) {
    char path[512];
    get_autostart_path(path, sizeof(path));
    if (!enable) {
        unlink(path);
        return 1;
    }

    char dir[512];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        mkdir_p(dir);
    }

    char resolved[512];
    if (exec_path && exec_path[0]) {
        snprintf(resolved, sizeof(resolved), "%s", exec_path);
    } else {
        ssize_t n = readlink("/proc/self/exe", resolved, sizeof(resolved) - 1);
        if (n > 0) resolved[n] = '\0';
        else snprintf(resolved, sizeof(resolved), "lansound-gui");
    }

    FILE *fp = fopen(path, "w");
    if (!fp) return 0;
    fprintf(fp, "[Desktop Entry]\n");
    fprintf(fp, "Type=Application\n");
    fprintf(fp, "Name=LANsound\n");
    fprintf(fp, "Comment=Transmision de audio en tiempo real por LAN\n");
    fprintf(fp, "Exec=\"%s\" --minimized%s\n", resolved, autostart_stream ? " --autostart" : "");
    fprintf(fp, "Icon=audio-card\n");
    fprintf(fp, "Terminal=false\n");
    fprintf(fp, "X-GNOME-Autostart-enabled=true\n");
    fclose(fp);
    return 1;
}

/* ============================================================================
 * Protocol (100% wire-compatible with Windows LANsound.exe)
 * ============================================================================ */

void lns_write_header(uint8_t *buf, uint8_t pkt_type, uint8_t channels, uint8_t bits, uint32_t seq, uint32_t rate) {
    buf[0] = 'L';
    buf[1] = 'N';
    buf[2] = 'S';
    buf[3] = 'A';
    buf[4] = LNS_PROTO_VERSION;
    buf[5] = pkt_type;
    buf[6] = channels;
    buf[7] = bits;

    buf[8]  = (uint8_t)(seq & 0xFF);
    buf[9]  = (uint8_t)((seq >> 8) & 0xFF);
    buf[10] = (uint8_t)((seq >> 16) & 0xFF);
    buf[11] = (uint8_t)((seq >> 24) & 0xFF);

    buf[12] = (uint8_t)(rate & 0xFF);
    buf[13] = (uint8_t)((rate >> 8) & 0xFF);
    buf[14] = (uint8_t)((rate >> 16) & 0xFF);
    buf[15] = (uint8_t)((rate >> 24) & 0xFF);
}

int lns_parse_header(const uint8_t *buf, size_t len, uint8_t *pkt_type, uint8_t *channels, uint8_t *bits, uint32_t *seq, uint32_t *rate) {
    if (len < LNS_HEADER_SIZE) return 0;
    if (buf[0] != 'L' || buf[1] != 'N' || buf[2] != 'S' || buf[3] != 'A') return 0;
    if (buf[4] != LNS_PROTO_VERSION) return 0;

    *pkt_type = buf[5];
    *channels = buf[6];
    *bits     = buf[7];
    *seq  = (uint32_t)buf[8]  | ((uint32_t)buf[9]  << 8) | ((uint32_t)buf[10] << 16) | ((uint32_t)buf[11] << 24);
    *rate = (uint32_t)buf[12] | ((uint32_t)buf[13] << 8) | ((uint32_t)buf[14] << 16) | ((uint32_t)buf[15] << 24);
    return 1;
}

static size_t build_control_packet(uint8_t *buf, size_t buf_size, uint8_t pkt_type, const char *text) {
    lns_write_header(buf, pkt_type, 0, 0, 0, 0);
    size_t tlen = text ? strlen(text) : 0;
    if (LNS_HEADER_SIZE + tlen > buf_size) tlen = buf_size - LNS_HEADER_SIZE;
    if (tlen > 0) memcpy(buf + LNS_HEADER_SIZE, text, tlen);
    return LNS_HEADER_SIZE + tlen;
}

int lns_build_beacon(char *out, size_t out_size, const char *stream_name, const char *hostname,
                     int port, int rate, int channels, const char *mode, const char *mc_group) {
    char safe_name[128], safe_host[128];
    snprintf(safe_name, sizeof(safe_name), "%s", (stream_name && stream_name[0]) ? stream_name : "LinuxPC");
    snprintf(safe_host, sizeof(safe_host), "%s", (hostname && hostname[0]) ? hostname : "linux");
    for (char *p = safe_name; *p; p++) if (*p == '|') *p = ' ';
    for (char *p = safe_host; *p; p++) if (*p == '|') *p = ' ';

    int n = snprintf(out, out_size, "LNS_BEACON|v1|%s|%s|%d|%d|%d|%s|%s",
                     safe_name, safe_host, port, rate, channels,
                     (mode && mode[0]) ? mode : "unicast",
                     (mc_group && mc_group[0]) ? mc_group : LNS_DEFAULT_MULTICAST_GROUP);
    return (n > 0 && (size_t)n < out_size) ? n : 0;
}

int lns_parse_beacon(const char *data, size_t len, const char *source_ip, lns_discovered_sender *out) {
    if (len < 15 || len >= 512) return 0;
    char copy[512];
    memcpy(copy, data, len);
    copy[len] = '\0';

    if (strncmp(copy, "LNS_BEACON|v1|", 14) != 0) return 0;

    char *parts[10];
    int count = 0;
    char *p = copy;
    while (count < 10) {
        parts[count++] = p;
        char *bar = strchr(p, '|');
        if (!bar) break;
        *bar = '\0';
        p = bar + 1;
    }
    if (count < 9) return 0;

    int port = atoi(parts[4]);
    int rate = atoi(parts[5]);
    int ch   = atoi(parts[6]);
    if (port < 1024 || port > 65535 || (rate != 48000 && rate != 24000) || (ch != 1 && ch != 2)) {
        return 0;
    }

    memset(out, 0, sizeof(*out));
    snprintf(out->stream_name, sizeof(out->stream_name), "%s", parts[2]);
    snprintf(out->hostname, sizeof(out->hostname), "%s", parts[3]);
    snprintf(out->ip, sizeof(out->ip), "%s", source_ip);
    out->audio_port = port;
    out->sample_rate = rate;
    out->channels = ch;
    snprintf(out->delivery_mode, sizeof(out->delivery_mode), "%s", parts[7]);
    snprintf(out->multicast_group, sizeof(out->multicast_group), "%s", parts[8]);
    out->last_seen_sec = lns_now_sec();
    return 1;
}

static void join_multicast_all_ifaces(int sock, const char *group_ip) {
    int joined_any = 0;
    struct in_addr grp;
    if (inet_pton(AF_INET, group_ip, &grp) != 1) return;

    struct ifaddrs *ifaddr = NULL;
    if (getifaddrs(&ifaddr) == 0) {
        for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if (!(ifa->ifa_flags & IFF_UP)) continue;
            struct ip_mreq mreq;
            memset(&mreq, 0, sizeof(mreq));
            mreq.imr_multiaddr = grp;
            mreq.imr_interface = ((struct sockaddr_in *)ifa->ifa_addr)->sin_addr;
            if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) == 0) {
                joined_any = 1;
            }
        }
        freeifaddrs(ifaddr);
    }

    if (!joined_any) {
        struct ip_mreq mreq;
        memset(&mreq, 0, sizeof(mreq));
        mreq.imr_multiaddr = grp;
        mreq.imr_interface.s_addr = htonl(INADDR_ANY);
        setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
    }
}

static void send_beacon_all_ifaces(int sock, const char *beacon, size_t len) {
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(LNS_DISCOVERY_PORT);

    /* Global broadcast */
    dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    sendto(sock, beacon, len, 0, (struct sockaddr *)&dst, sizeof(dst));

    /* Directed broadcast on every active IPv4 NIC */
    struct ifaddrs *ifaddr = NULL;
    if (getifaddrs(&ifaddr) == 0) {
        for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
            if (!ifa->ifa_netmask) continue;

            uint32_t ip   = ((struct sockaddr_in *)ifa->ifa_addr)->sin_addr.s_addr;
            uint32_t mask = ((struct sockaddr_in *)ifa->ifa_netmask)->sin_addr.s_addr;
            dst.sin_addr.s_addr = ip | ~mask;
            sendto(sock, beacon, len, 0, (struct sockaddr *)&dst, sizeof(dst));
        }
        freeifaddrs(ifaddr);
    }

    /* Multicast discovery beacon (also works over loopback!) */
    if (inet_pton(AF_INET, LNS_DISCOVERY_MULTICAST, &dst.sin_addr) == 1) {
        sendto(sock, beacon, len, 0, (struct sockaddr *)&dst, sizeof(dst));
    }
}

/* ============================================================================
 * LAN Discovery Listener
 * ============================================================================ */

struct lns_discovery {
    volatile int running;
    int sock;
    pthread_t thread;
    pthread_mutex_t lock;
    lns_discovered_sender list[LNS_MAX_DISCOVERED];
    int count;
};

static void *discovery_thread_fn(void *arg) {
    lns_discovery *d = (lns_discovery *)arg;
    char buf[1024];

    while (d->running) {
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        ssize_t n = recvfrom(d->sock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fromlen);
        if (n <= 0) continue;

        char ip[64];
        if (!inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip))) continue;

        lns_discovered_sender item;
        if (lns_parse_beacon(buf, (size_t)n, ip, &item)) {
            pthread_mutex_lock(&d->lock);
            int found = -1;
            for (int i = 0; i < d->count; i++) {
                if (strcmp(d->list[i].ip, item.ip) == 0 && d->list[i].audio_port == item.audio_port) {
                    found = i;
                    break;
                }
            }
            if (found >= 0) {
                d->list[found] = item;
            } else if (d->count < LNS_MAX_DISCOVERED) {
                d->list[d->count++] = item;
            }
            pthread_mutex_unlock(&d->lock);
        }
    }
    return NULL;
}

lns_discovery *lns_discovery_start(void) {
    lns_discovery *d = (lns_discovery *)calloc(1, sizeof(lns_discovery));
    if (!d) return NULL;
    pthread_mutex_init(&d->lock, NULL);

    d->sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (d->sock < 0) {
        pthread_mutex_destroy(&d->lock);
        free(d);
        return NULL;
    }

    int yes = 1;
    setsockopt(d->sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#ifdef SO_REUSEPORT
    setsockopt(d->sock, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes));
#endif
    struct timeval tv = {0, 400000};
    setsockopt(d->sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(LNS_DISCOVERY_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(d->sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(d->sock);
        pthread_mutex_destroy(&d->lock);
        free(d);
        return NULL;
    }

    join_multicast_all_ifaces(d->sock, LNS_DISCOVERY_MULTICAST);

    d->running = 1;
    if (pthread_create(&d->thread, NULL, discovery_thread_fn, d) != 0) {
        d->running = 0;
        close(d->sock);
        pthread_mutex_destroy(&d->lock);
        free(d);
        return NULL;
    }
    return d;
}

int lns_discovery_get(lns_discovery *d, lns_discovered_sender *out_list, int max_count) {
    if (!d || !out_list || max_count <= 0) return 0;
    double now = lns_now_sec();
    int out_n = 0;

    pthread_mutex_lock(&d->lock);
    int write_idx = 0;
    for (int i = 0; i < d->count; i++) {
        if (now - d->list[i].last_seen_sec <= 5.0) {
            if (write_idx != i) d->list[write_idx] = d->list[i];
            if (out_n < max_count) out_list[out_n++] = d->list[write_idx];
            write_idx++;
        }
    }
    d->count = write_idx;
    pthread_mutex_unlock(&d->lock);
    return out_n;
}

void lns_discovery_stop(lns_discovery *d) {
    if (!d) return;
    d->running = 0;
    if (d->sock >= 0) {
        shutdown(d->sock, SHUT_RDWR);
        close(d->sock);
        d->sock = -1;
    }
    pthread_join(d->thread, NULL);
    pthread_mutex_destroy(&d->lock);
    free(d);
}

/* ============================================================================
 * Audio Sender (PipeWire/PulseAudio Loopback -> UDP Unicast / Multicast)
 * ============================================================================ */

typedef struct {
    struct sockaddr_in addr;
    lns_client_info info;
} sender_client_entry;

struct lns_sender {
    volatile int running;
    int udp_sock;
    int disc_sock;
    pthread_t capture_thread;
    pthread_t control_thread;
    pthread_mutex_t lock;

    char device[256];
    char stream_name[128];
    int audio_port;
    int sample_rate;
    int channels;
    int use_multicast;
    char multicast_group[64];
    struct sockaddr_in multicast_addr;
    int synthetic_test;

    sender_client_entry clients[LNS_MAX_CLIENTS];
    int client_count;

    float peak_l;
    float peak_r;
    int audio_active;
    char status_text[256];
    uint64_t packets_sent;
    uint64_t bytes_window;
    double bitrate_kbps;
    double bitrate_last_sec;
};

static void sender_dispatch_packet(lns_sender *s, const uint8_t *pkt, size_t len) {
    int sock = s->udp_sock;
    if (sock < 0) return;

    if (s->use_multicast) {
        if (sendto(sock, pkt, len, 0, (struct sockaddr *)&s->multicast_addr, sizeof(s->multicast_addr)) > 0) {
            pthread_mutex_lock(&s->lock);
            s->packets_sent++;
            s->bytes_window += len;
            pthread_mutex_unlock(&s->lock);
        }
        return;
    }

    struct sockaddr_in targets[LNS_MAX_CLIENTS];
    int n = 0;
    pthread_mutex_lock(&s->lock);
    n = s->client_count;
    for (int i = 0; i < n; i++) targets[i] = s->clients[i].addr;
    pthread_mutex_unlock(&s->lock);

    for (int i = 0; i < n; i++) {
        if (sendto(sock, pkt, len, 0, (struct sockaddr *)&targets[i], sizeof(targets[i])) > 0) {
            pthread_mutex_lock(&s->lock);
            s->packets_sent++;
            s->bytes_window += len;
            pthread_mutex_unlock(&s->lock);
        }
    }
}

static void *sender_control_thread(void *arg) {
    lns_sender *s = (lns_sender *)arg;
    uint8_t rx[1024];
    uint8_t ack[256];
    size_t ack_len = build_control_packet(ack, sizeof(ack), LNS_PKT_SERVER_ACK, s->stream_name);

    char host[128];
    get_hostname_safe(host, sizeof(host));
    char beacon[512];
    int beacon_len = lns_build_beacon(
        beacon, sizeof(beacon), s->stream_name, host,
        s->audio_port, s->sample_rate, s->channels,
        s->use_multicast ? "multicast" : "unicast",
        s->multicast_group);

    double last_beacon = 0.0;
    double last_prune = lns_now_sec();

    while (s->running) {
        double now = lns_now_sec();
        if (now - last_beacon >= 1.2) {
            last_beacon = now;
            if (beacon_len > 0 && s->disc_sock >= 0) {
                send_beacon_all_ifaces(s->disc_sock, beacon, (size_t)beacon_len);
            }
        }

        if (now - last_prune >= 2.0) {
            last_prune = now;
            pthread_mutex_lock(&s->lock);
            int w = 0;
            for (int i = 0; i < s->client_count; i++) {
                if (now - s->clients[i].info.last_seen_sec <= 8.0) {
                    if (w != i) s->clients[w] = s->clients[i];
                    w++;
                }
            }
            s->client_count = w;
            pthread_mutex_unlock(&s->lock);
        }

        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        ssize_t n = recvfrom(s->udp_sock, rx, sizeof(rx) - 1, 0, (struct sockaddr *)&from, &fromlen);
        if (n < LNS_HEADER_SIZE) continue;

        uint8_t ptype, ch, bits;
        uint32_t seq, rate;
        if (!lns_parse_header(rx, (size_t)n, &ptype, &ch, &bits, &seq, &rate)) continue;

        char ip[64];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        uint16_t port = ntohs(from.sin_port);

        if (ptype == LNS_PKT_CLIENT_HELLO) {
            char chost[128] = {0};
            if (n > LNS_HEADER_SIZE) {
                size_t clen = (size_t)(n - LNS_HEADER_SIZE);
                if (clen >= sizeof(chost)) clen = sizeof(chost) - 1;
                memcpy(chost, rx + LNS_HEADER_SIZE, clen);
                chost[clen] = '\0';
            }
            if (chost[0] == '\0') snprintf(chost, sizeof(chost), "%s", ip);

            pthread_mutex_lock(&s->lock);
            int idx = -1;
            for (int i = 0; i < s->client_count; i++) {
                if (strcmp(s->clients[i].info.ip, ip) == 0 && s->clients[i].info.port == port) {
                    idx = i;
                    break;
                }
            }
            if (idx < 0 && s->client_count < LNS_MAX_CLIENTS) {
                idx = s->client_count++;
            }
            if (idx >= 0) {
                s->clients[idx].addr = from;
                snprintf(s->clients[idx].info.ip, sizeof(s->clients[idx].info.ip), "%s", ip);
                snprintf(s->clients[idx].info.hostname, sizeof(s->clients[idx].info.hostname), "%s", chost);
                s->clients[idx].info.port = port;
                s->clients[idx].info.last_seen_sec = lns_now_sec();
            }
            pthread_mutex_unlock(&s->lock);

            sendto(s->udp_sock, ack, ack_len, 0, (struct sockaddr *)&from, sizeof(from));
        } else if (ptype == LNS_PKT_CLIENT_BYE) {
            pthread_mutex_lock(&s->lock);
            for (int i = 0; i < s->client_count; i++) {
                if (strcmp(s->clients[i].info.ip, ip) == 0 && s->clients[i].info.port == port) {
                    s->clients[i] = s->clients[s->client_count - 1];
                    s->client_count--;
                    break;
                }
            }
            pthread_mutex_unlock(&s->lock);
        }
    }
    return NULL;
}

static void compute_pcm16_peaks(const int16_t *pcm, int frames, int channels, float *pL, float *pR) {
    int maxL = 0, maxR = 0;
    if (channels == 2) {
        for (int i = 0; i < frames; i++) {
            int l = abs((int)pcm[i * 2]);
            int r = abs((int)pcm[i * 2 + 1]);
            if (l > maxL) maxL = l;
            if (r > maxR) maxR = r;
        }
    } else {
        for (int i = 0; i < frames; i++) {
            int m = abs((int)pcm[i]);
            if (m > maxL) maxL = m;
        }
        maxR = maxL;
    }
    *pL = (float)maxL / 32768.0f;
    *pR = (float)maxR / 32768.0f;
}

static void *sender_capture_thread(void *arg) {
    lns_sender *s = (lns_sender *)arg;
    int packet_frames = s->sample_rate / 200; /* 5 ms per packet */
    size_t payload_bytes = (size_t)packet_frames * (size_t)s->channels * sizeof(int16_t);
    uint8_t *pkt = (uint8_t *)malloc(LNS_HEADER_SIZE + payload_bytes);
    if (!pkt) return NULL;

    uint32_t seq = 0;

    if (s->synthetic_test) {
        pthread_mutex_lock(&s->lock);
        snprintf(s->status_text, sizeof(s->status_text), "Transmitiendo prueba sintetica (UDP %d)", s->audio_port);
        pthread_mutex_unlock(&s->lock);

        double phase = 0.0;
        double step = 2.0 * 3.14159265358979323846 * 440.0 / (double)s->sample_rate;
        while (s->running) {
            int16_t *pcm = (int16_t *)(pkt + LNS_HEADER_SIZE);
            for (int f = 0; f < packet_frames; f++) {
                int16_t v = (int16_t)(sin(phase) * 12000.0);
                phase += step;
                if (s->channels == 2) {
                    pcm[f * 2] = v;
                    pcm[f * 2 + 1] = v;
                } else {
                    pcm[f] = v;
                }
            }
            lns_write_header(pkt, LNS_PKT_AUDIO_PCM16, (uint8_t)s->channels, 16, seq++, (uint32_t)s->sample_rate);
            sender_dispatch_packet(s, pkt, LNS_HEADER_SIZE + payload_bytes);

            pthread_mutex_lock(&s->lock);
            s->peak_l = 0.37f;
            s->peak_r = 0.37f;
            s->audio_active = 1;
            pthread_mutex_unlock(&s->lock);
            sleep_ms(5);
        }
        free(pkt);
        return NULL;
    }

    int has_pa = load_pulse_simple();

    while (s->running) {
        char dev_name[256];
        if (s->device[0]) {
            snprintf(dev_name, sizeof(dev_name), "%s", s->device);
        } else {
            resolve_default_monitor(dev_name, sizeof(dev_name));
        }

        if (has_pa) {
            pa_sample_spec ss;
            ss.format = PA_SAMPLE_S16LE;
            ss.rate = (uint32_t)s->sample_rate;
            ss.channels = (uint8_t)s->channels;

            pa_buffer_attr ba;
            ba.maxlength = (uint32_t)-1;
            ba.tlength   = (uint32_t)-1;
            ba.prebuf    = (uint32_t)-1;
            ba.minreq    = (uint32_t)-1;
            ba.fragsize  = (uint32_t)payload_bytes;

            int pa_err = 0;
            pa_simple *pa = g_pa.simple_new(NULL, "LANsound", PA_STREAM_RECORD,
                                            dev_name, "LAN Audio Capture", &ss, NULL, &ba, &pa_err);
            if (!pa && strcmp(dev_name, "@DEFAULT_MONITOR@") != 0) {
                pa = g_pa.simple_new(NULL, "LANsound", PA_STREAM_RECORD,
                                     "@DEFAULT_MONITOR@", "LAN Audio Capture", &ss, NULL, &ba, &pa_err);
            }
            if (!pa) {
                pthread_mutex_lock(&s->lock);
                snprintf(s->status_text, sizeof(s->status_text), "Error audio Pulse/PipeWire: %s",
                         g_pa.strerror_fn ? g_pa.strerror_fn(pa_err) : "no disponible");
                pthread_mutex_unlock(&s->lock);
                sleep_ms(1000);
                continue;
            }

            pthread_mutex_lock(&s->lock);
            if (s->use_multicast)
                snprintf(s->status_text, sizeof(s->status_text), "Transmitiendo (Multicast %s:%d)", s->multicast_group, s->audio_port);
            else
                snprintf(s->status_text, sizeof(s->status_text), "Transmitiendo (Puerto UDP %d)", s->audio_port);
            pthread_mutex_unlock(&s->lock);

            double last_silence_pkt = 0.0;
            double last_sound_sec = lns_now_sec();

            while (s->running) {
                if (g_pa.simple_read(pa, pkt + LNS_HEADER_SIZE, payload_bytes, &pa_err) < 0) {
                    break;
                }
                float pL = 0.0f, pR = 0.0f;
                compute_pcm16_peaks((const int16_t *)(pkt + LNS_HEADER_SIZE), packet_frames, s->channels, &pL, &pR);

                double now = lns_now_sec();
                if (pL > 0.0005f || pR > 0.0005f) {
                    last_sound_sec = now;
                    lns_write_header(pkt, LNS_PKT_AUDIO_PCM16, (uint8_t)s->channels, 16, seq++, (uint32_t)s->sample_rate);
                    sender_dispatch_packet(s, pkt, LNS_HEADER_SIZE + payload_bytes);
                    pthread_mutex_lock(&s->lock);
                    s->peak_l = pL;
                    s->peak_r = pR;
                    s->audio_active = 1;
                    pthread_mutex_unlock(&s->lock);
                } else if (now - last_sound_sec < 0.3) {
                    lns_write_header(pkt, LNS_PKT_AUDIO_PCM16, (uint8_t)s->channels, 16, seq++, (uint32_t)s->sample_rate);
                    sender_dispatch_packet(s, pkt, LNS_HEADER_SIZE + payload_bytes);
                    pthread_mutex_lock(&s->lock);
                    s->peak_l *= 0.8f;
                    s->peak_r *= 0.8f;
                    pthread_mutex_unlock(&s->lock);
                } else {
                    pthread_mutex_lock(&s->lock);
                    s->peak_l *= 0.8f;
                    s->peak_r *= 0.8f;
                    s->audio_active = 0;
                    pthread_mutex_unlock(&s->lock);
                    if (now - last_silence_pkt >= 0.15) {
                        last_silence_pkt = now;
                        uint8_t sil[LNS_HEADER_SIZE];
                        lns_write_header(sil, LNS_PKT_SILENCE, (uint8_t)s->channels, 16, seq++, (uint32_t)s->sample_rate);
                        sender_dispatch_packet(s, sil, LNS_HEADER_SIZE);
                    }
                }
            }
            g_pa.simple_free(pa);
        } else {
            /* Fallback via parec pipe if libpulse-simple.so.0 is missing */
            char cmd[512];
            snprintf(cmd, sizeof(cmd),
                     "parec --format=s16le --rate=%d --channels=%d --latency-msec=10 -d \"%s\" 2>/dev/null",
                     s->sample_rate, s->channels, dev_name);
            FILE *fp = popen(cmd, "r");
            if (!fp) {
                pthread_mutex_lock(&s->lock);
                snprintf(s->status_text, sizeof(s->status_text), "No se encontro PipeWire ni PulseAudio.");
                pthread_mutex_unlock(&s->lock);
                sleep_ms(1000);
                continue;
            }

            pthread_mutex_lock(&s->lock);
            snprintf(s->status_text, sizeof(s->status_text), "Transmitiendo via parec (UDP %d)", s->audio_port);
            pthread_mutex_unlock(&s->lock);

            while (s->running) {
                size_t got = fread(pkt + LNS_HEADER_SIZE, 1, payload_bytes, fp);
                if (got < payload_bytes) break;
                float pL = 0.0f, pR = 0.0f;
                compute_pcm16_peaks((const int16_t *)(pkt + LNS_HEADER_SIZE), packet_frames, s->channels, &pL, &pR);
                lns_write_header(pkt, LNS_PKT_AUDIO_PCM16, (uint8_t)s->channels, 16, seq++, (uint32_t)s->sample_rate);
                sender_dispatch_packet(s, pkt, LNS_HEADER_SIZE + payload_bytes);
                pthread_mutex_lock(&s->lock);
                s->peak_l = pL;
                s->peak_r = pR;
                s->audio_active = (pL > 0.0005f || pR > 0.0005f);
                pthread_mutex_unlock(&s->lock);
            }
            pclose(fp);
            sleep_ms(500);
        }
    }

    free(pkt);
    return NULL;
}

lns_sender *lns_sender_create(void) {
    lns_sender *s = (lns_sender *)calloc(1, sizeof(lns_sender));
    if (!s) return NULL;
    s->udp_sock = -1;
    s->disc_sock = -1;
    pthread_mutex_init(&s->lock, NULL);
    snprintf(s->status_text, sizeof(s->status_text), "Detenido");
    return s;
}

int lns_sender_start(lns_sender *s, const char *device, const char *stream_name,
                     int audio_port, int sample_rate, int channels,
                     int use_multicast, const char *multicast_group,
                     int synthetic_tone_test, char *err_buf, size_t err_size) {
    if (!s || s->running) return 0;

    snprintf(s->device, sizeof(s->device), "%s", device ? device : "");
    if (stream_name && stream_name[0]) {
        snprintf(s->stream_name, sizeof(s->stream_name), "%s", stream_name);
    } else {
        get_hostname_safe(s->stream_name, sizeof(s->stream_name));
    }
    s->audio_port = (audio_port >= 1024 && audio_port <= 65535) ? audio_port : LNS_DEFAULT_AUDIO_PORT;
    s->sample_rate = (sample_rate == 24000) ? 24000 : 48000;
    s->channels = (channels == 1) ? 1 : 2;
    s->use_multicast = use_multicast ? 1 : 0;
    snprintf(s->multicast_group, sizeof(s->multicast_group), "%s",
             (multicast_group && multicast_group[0]) ? multicast_group : LNS_DEFAULT_MULTICAST_GROUP);
    s->synthetic_test = synthetic_tone_test ? 1 : 0;

    memset(&s->multicast_addr, 0, sizeof(s->multicast_addr));
    s->multicast_addr.sin_family = AF_INET;
    s->multicast_addr.sin_port = htons((uint16_t)s->audio_port);
    if (inet_pton(AF_INET, s->multicast_group, &s->multicast_addr.sin_addr) != 1) {
        inet_pton(AF_INET, LNS_DEFAULT_MULTICAST_GROUP, &s->multicast_addr.sin_addr);
    }

    s->udp_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (s->udp_sock < 0) {
        if (err_buf) snprintf(err_buf, err_size, "Error creando socket UDP: %s", strerror(errno));
        return 0;
    }

    int yes = 1;
    setsockopt(s->udp_sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    int sndbuf = 256 * 1024;
    setsockopt(s->udp_sock, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
    struct timeval tv = {0, 250000};
    setsockopt(s->udp_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons((uint16_t)s->audio_port);
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s->udp_sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) != 0) {
        if (err_buf) snprintf(err_buf, err_size, "No se pudo abrir el puerto UDP %d: %s", s->audio_port, strerror(errno));
        close(s->udp_sock);
        s->udp_sock = -1;
        return 0;
    }

    if (s->use_multicast) {
        unsigned char ttl = 2, loop = 1;
        setsockopt(s->udp_sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
        setsockopt(s->udp_sock, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
    }

    s->disc_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (s->disc_sock >= 0) {
        setsockopt(s->disc_sock, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
        unsigned char ttl = 2, loop = 1;
        setsockopt(s->disc_sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
        setsockopt(s->disc_sock, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
    }

    pthread_mutex_lock(&s->lock);
    s->client_count = 0;
    s->packets_sent = 0;
    s->bytes_window = 0;
    s->bitrate_kbps = 0.0;
    s->bitrate_last_sec = lns_now_sec();
    s->peak_l = 0.0f;
    s->peak_r = 0.0f;
    s->audio_active = 0;
    snprintf(s->status_text, sizeof(s->status_text), "Iniciando captura de audio...");
    pthread_mutex_unlock(&s->lock);

    s->running = 1;
    pthread_create(&s->control_thread, NULL, sender_control_thread, s);
    pthread_create(&s->capture_thread, NULL, sender_capture_thread, s);
    return 1;
}

void lns_sender_stop(lns_sender *s) {
    if (!s || !s->running) return;
    s->running = 0;

    if (s->udp_sock >= 0) {
        shutdown(s->udp_sock, SHUT_RDWR);
        close(s->udp_sock);
        s->udp_sock = -1;
    }
    if (s->disc_sock >= 0) {
        close(s->disc_sock);
        s->disc_sock = -1;
    }

    pthread_join(s->capture_thread, NULL);
    pthread_join(s->control_thread, NULL);

    pthread_mutex_lock(&s->lock);
    s->client_count = 0;
    s->peak_l = 0.0f;
    s->peak_r = 0.0f;
    s->audio_active = 0;
    s->bitrate_kbps = 0.0;
    snprintf(s->status_text, sizeof(s->status_text), "Detenido");
    pthread_mutex_unlock(&s->lock);
}

void lns_sender_get_stats(lns_sender *s, lns_sender_stats *out) {
    memset(out, 0, sizeof(*out));
    if (!s) return;

    pthread_mutex_lock(&s->lock);
    double now = lns_now_sec();
    double dt = now - s->bitrate_last_sec;
    if (dt >= 0.5) {
        s->bitrate_kbps = ((double)s->bytes_window * 8.0) / (dt * 1000.0);
        s->bytes_window = 0;
        s->bitrate_last_sec = now;
    }
    out->is_running = s->running;
    out->is_audio_active = s->audio_active;
    snprintf(out->status_text, sizeof(out->status_text), "%s", s->status_text);
    out->peak_l = s->peak_l;
    out->peak_r = s->peak_r;
    out->bitrate_kbps = s->bitrate_kbps;
    out->packets_sent = s->packets_sent;
    out->client_count = s->client_count;
    for (int i = 0; i < s->client_count; i++) {
        out->clients[i] = s->clients[i].info;
    }
    pthread_mutex_unlock(&s->lock);
}

int lns_sender_is_running(lns_sender *s) {
    return s ? s->running : 0;
}

void lns_sender_destroy(lns_sender *s) {
    if (!s) return;
    lns_sender_stop(s);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

/* ============================================================================
 * Adaptive Jitter Ring Buffer with Smooth PLL Clock-Drift Compensation
 * ============================================================================ */

#define JB_CAPACITY 48000

typedef struct {
    pthread_mutex_t lock;
    float ring_l[JB_CAPACITY];
    float ring_r[JB_CAPACITY];
    int64_t write_pos;
    double read_pos;
    int primed;
    int target_frames;
} jitter_buffer;

static void jb_init(jitter_buffer *jb, int target_frames) {
    memset(jb, 0, sizeof(*jb));
    pthread_mutex_init(&jb->lock, NULL);
    jb->target_frames = target_frames < 240 ? 240 : target_frames;
}

static void jb_reset(jitter_buffer *jb) {
    pthread_mutex_lock(&jb->lock);
    jb->write_pos = 0;
    jb->read_pos = 0.0;
    jb->primed = 0;
    memset(jb->ring_l, 0, sizeof(jb->ring_l));
    memset(jb->ring_r, 0, sizeof(jb->ring_r));
    pthread_mutex_unlock(&jb->lock);
}

static void jb_set_target(jitter_buffer *jb, int target_frames) {
    if (target_frames < 240) target_frames = 240;
    if (target_frames > JB_CAPACITY / 2) target_frames = JB_CAPACITY / 2;
    pthread_mutex_lock(&jb->lock);
    jb->target_frames = target_frames;
    pthread_mutex_unlock(&jb->lock);
}

static void jb_push_pcm16(jitter_buffer *jb, const uint8_t *payload, int frames, int channels) {
    if (frames <= 0) return;
    pthread_mutex_lock(&jb->lock);

    double avail = (double)jb->write_pos - jb->read_pos;
    int max_allowed = jb->target_frames * 3 + 1920;
    if (max_allowed > JB_CAPACITY - frames - 64) max_allowed = JB_CAPACITY - frames - 64;
    if (avail > max_allowed) {
        jb->read_pos = (double)(jb->write_pos - jb->target_frames);
    }

    int idx = 0;
    for (int i = 0; i < frames; i++) {
        int slot = (int)(jb->write_pos % JB_CAPACITY);
        int16_t sL = (int16_t)(payload[idx] | (payload[idx + 1] << 8));
        idx += 2;
        float fL = (float)sL / 32768.0f;
        float fR = fL;
        if (channels == 2) {
            int16_t sR = (int16_t)(payload[idx] | (payload[idx + 1] << 8));
            idx += 2;
            fR = (float)sR / 32768.0f;
        }
        jb->ring_l[slot] = fL;
        jb->ring_r[slot] = fR;
        jb->write_pos++;
    }

    if (!jb->primed && ((double)jb->write_pos - jb->read_pos) >= jb->target_frames) {
        jb->primed = 1;
    }
    pthread_mutex_unlock(&jb->lock);
}

static void jb_push_silence(jitter_buffer *jb, int frames) {
    if (frames <= 0) return;
    pthread_mutex_lock(&jb->lock);
    for (int i = 0; i < frames; i++) {
        int slot = (int)(jb->write_pos % JB_CAPACITY);
        jb->ring_l[slot] = 0.0f;
        jb->ring_r[slot] = 0.0f;
        jb->write_pos++;
    }
    pthread_mutex_unlock(&jb->lock);
}

static int jb_read_s16_stereo(jitter_buffer *jb, int16_t *out_stereo, int out_frames,
                              double base_step, float gain, float *peak_l, float *peak_r, double *buf_frames) {
    *peak_l = 0.0f;
    *peak_r = 0.0f;
    pthread_mutex_lock(&jb->lock);

    double avail = (double)jb->write_pos - jb->read_pos;
    *buf_frames = avail > 0.0 ? avail : 0.0;

    if (!jb->primed || avail < (out_frames * base_step + 4.0)) {
        jb->primed = 0;
        if (avail < 0.0) jb->read_pos = (double)jb->write_pos;
        memset(out_stereo, 0, (size_t)out_frames * 2 * sizeof(int16_t));
        pthread_mutex_unlock(&jb->lock);
        return 0;
    }

    /* Smooth PLL drift compensation (max +/-0.15%) */
    double err = avail - (double)jb->target_frames;
    double drift = err * 0.0000015;
    if (drift > 0.0015) drift = 0.0015;
    if (drift < -0.0015) drift = -0.0015;
    double step = base_step * (1.0 + drift);

    for (int i = 0; i < out_frames; i++) {
        int64_t i0 = (int64_t)floor(jb->read_pos);
        float frac = (float)(jb->read_pos - (double)i0);
        int s0 = (int)(i0 % JB_CAPACITY);
        int s1 = (s0 + 1) % JB_CAPACITY;

        float l = (jb->ring_l[s0] + (jb->ring_l[s1] - jb->ring_l[s0]) * frac) * gain;
        float r = (jb->ring_r[s0] + (jb->ring_r[s1] - jb->ring_r[s0]) * frac) * gain;

        if (l > 1.0f) l = 1.0f; else if (l < -1.0f) l = -1.0f;
        if (r > 1.0f) r = 1.0f; else if (r < -1.0f) r = -1.0f;

        out_stereo[i * 2]     = (int16_t)(l * 32767.0f);
        out_stereo[i * 2 + 1] = (int16_t)(r * 32767.0f);

        float al = fabsf(l);
        float ar = fabsf(r);
        if (al > *peak_l) *peak_l = al;
        if (ar > *peak_r) *peak_r = ar;

        jb->read_pos += step;
    }

    double rem = (double)jb->write_pos - jb->read_pos;
    *buf_frames = rem > 0.0 ? rem : 0.0;
    pthread_mutex_unlock(&jb->lock);
    return 1;
}

/* ============================================================================
 * Audio Receiver (UDP Unicast/Multicast -> Jitter Buffer PLL -> PipeWire/Pulse)
 * ============================================================================ */

struct lns_receiver {
    volatile int running;
    int udp_sock;
    pthread_t net_thread;
    pthread_t play_thread;
    pthread_mutex_t lock;

    char device[256];
    char target_ip[128];
    struct sockaddr_in target_addr;
    int audio_port;
    int use_multicast;
    char multicast_group[64];
    int latency_ms;
    int null_sink_test;

    float volume_gain;
    int muted;

    volatile int stream_rate;
    volatile int stream_channels;
    float peak_l;
    float peak_r;
    int receiving_audio;
    char status_text[256];

    uint64_t packets_received;
    uint64_t packets_lost;
    uint64_t bytes_window;
    double bitrate_kbps;
    double bitrate_last_sec;
    double buffer_ms;
    double last_pkt_sec;

    jitter_buffer jb;
};

static void *receiver_net_thread(void *arg) {
    lns_receiver *r = (lns_receiver *)arg;
    uint8_t rx[4096];
    uint8_t hello[256];
    char host[128];
    get_hostname_safe(host, sizeof(host));
    size_t hello_len = build_control_packet(hello, sizeof(hello), LNS_PKT_CLIENT_HELLO, host);

    double last_hello = 0.0;
    int has_seq = 0;
    uint32_t expected_seq = 0;

    while (r->running) {
        double now = lns_now_sec();
        if (!r->use_multicast && now - last_hello >= 2.0) {
            last_hello = now;
            sendto(r->udp_sock, hello, hello_len, 0, (struct sockaddr *)&r->target_addr, sizeof(r->target_addr));
        }

        if (r->last_pkt_sec > 0.0 && now - r->last_pkt_sec > 3.5) {
            pthread_mutex_lock(&r->lock);
            r->receiving_audio = 0;
            if (r->use_multicast)
                snprintf(r->status_text, sizeof(r->status_text), "Esperando audio en Multicast %s:%d...", r->multicast_group, r->audio_port);
            else
                snprintf(r->status_text, sizeof(r->status_text), "Esperando respuesta de %s:%d...", r->target_ip, r->audio_port);
            pthread_mutex_unlock(&r->lock);
        }

        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        ssize_t n = recvfrom(r->udp_sock, rx, sizeof(rx), 0, (struct sockaddr *)&from, &fromlen);
        if (n < LNS_HEADER_SIZE) continue;

        uint8_t ptype, ch, bits;
        uint32_t seq, rate;
        if (!lns_parse_header(rx, (size_t)n, &ptype, &ch, &bits, &seq, &rate)) continue;

        if (ptype == LNS_PKT_SERVER_ACK) {
            r->last_pkt_sec = lns_now_sec();
            pthread_mutex_lock(&r->lock);
            if (!r->receiving_audio) {
                snprintf(r->status_text, sizeof(r->status_text), "Conectado a %s:%d (en espera de audio)", r->target_ip, r->audio_port);
            }
            pthread_mutex_unlock(&r->lock);
            continue;
        }

        if (ptype == LNS_PKT_SILENCE) {
            r->last_pkt_sec = lns_now_sec();
            pthread_mutex_lock(&r->lock);
            r->receiving_audio = 0;
            snprintf(r->status_text, sizeof(r->status_text), "Conectado a %s (silencio)",
                     r->use_multicast ? r->multicast_group : r->target_ip);
            pthread_mutex_unlock(&r->lock);
            expected_seq = seq + 1;
            has_seq = 1;
            continue;
        }

        if (ptype == LNS_PKT_AUDIO_PCM16 && bits == 16 && (ch == 1 || ch == 2) && (rate == 48000 || rate == 24000)) {
            int payload_bytes = (int)n - LNS_HEADER_SIZE;
            int bpf = (int)ch * 2;
            if (payload_bytes <= 0 || (payload_bytes % bpf) != 0) continue;
            int frames = payload_bytes / bpf;

            if ((int)rate != r->stream_rate || (int)ch != r->stream_channels) {
                r->stream_rate = (int)rate;
                r->stream_channels = (int)ch;
                jb_set_target(&r->jb, (r->stream_rate * r->latency_ms) / 1000);
                jb_reset(&r->jb);
                has_seq = 0;
            }

            if (has_seq) {
                int32_t diff = (int32_t)(seq - expected_seq);
                if (diff < 0 && diff > -50) continue;
                if (diff > 0 && diff <= 20) {
                    pthread_mutex_lock(&r->lock);
                    r->packets_lost += (uint64_t)diff;
                    pthread_mutex_unlock(&r->lock);
                    if (diff <= 4) jb_push_silence(&r->jb, frames * diff);
                }
            }
            expected_seq = seq + 1;
            has_seq = 1;

            jb_push_pcm16(&r->jb, rx + LNS_HEADER_SIZE, frames, ch);

            r->last_pkt_sec = lns_now_sec();
            pthread_mutex_lock(&r->lock);
            r->packets_received++;
            r->bytes_window += (uint64_t)n;
            r->receiving_audio = 1;
            snprintf(r->status_text, sizeof(r->status_text), "Recibiendo de %s (%u kHz %s)",
                     r->use_multicast ? r->multicast_group : r->target_ip,
                     rate / 1000, ch == 2 ? "Estereo" : "Mono");
            pthread_mutex_unlock(&r->lock);
        }
    }
    return NULL;
}

static void *receiver_play_thread(void *arg) {
    lns_receiver *r = (lns_receiver *)arg;
    const int dev_rate = 48000;
    const int chunk_frames = 240; /* 5 ms @ 48 kHz */
    int16_t out_pcm[240 * 2];

    if (r->null_sink_test) {
        while (r->running) {
            double step = (double)r->stream_rate / (double)dev_rate;
            float pL = 0.0f, pR = 0.0f;
            double buf_f = 0.0;
            pthread_mutex_lock(&r->lock);
            float gain = r->muted ? 0.0f : r->volume_gain;
            pthread_mutex_unlock(&r->lock);

            int ok = jb_read_s16_stereo(&r->jb, out_pcm, chunk_frames, step, gain, &pL, &pR, &buf_f);
            pthread_mutex_lock(&r->lock);
            r->buffer_ms = (r->stream_rate > 0) ? (buf_f * 1000.0 / (double)r->stream_rate) : 0.0;
            r->peak_l = ok ? pL : (r->peak_l * 0.8f);
            r->peak_r = ok ? pR : (r->peak_r * 0.8f);
            pthread_mutex_unlock(&r->lock);
            sleep_ms(5);
        }
        return NULL;
    }

    int has_pa = load_pulse_simple();

    while (r->running) {
        if (has_pa) {
            pa_sample_spec ss;
            ss.format = PA_SAMPLE_S16LE;
            ss.rate = (uint32_t)dev_rate;
            ss.channels = 2;

            pa_buffer_attr ba;
            ba.maxlength = (uint32_t)-1;
            ba.tlength   = (uint32_t)(chunk_frames * 4 * 4); /* ~20 ms device buffer */
            ba.prebuf    = (uint32_t)-1;
            ba.minreq    = (uint32_t)(chunk_frames * 4);
            ba.fragsize  = (uint32_t)-1;

            int pa_err = 0;
            const char *dev = r->device[0] ? r->device : NULL;
            pa_simple *pa = g_pa.simple_new(NULL, "LANsound", PA_STREAM_PLAYBACK,
                                            dev, "LAN Audio Playback", &ss, NULL, &ba, &pa_err);
            if (!pa) {
                pthread_mutex_lock(&r->lock);
                snprintf(r->status_text, sizeof(r->status_text), "Error salida Pulse/PipeWire: %s",
                         g_pa.strerror_fn ? g_pa.strerror_fn(pa_err) : "no disponible");
                pthread_mutex_unlock(&r->lock);
                sleep_ms(1000);
                continue;
            }

            while (r->running) {
                double step = (double)r->stream_rate / (double)dev_rate;
                float pL = 0.0f, pR = 0.0f;
                double buf_f = 0.0;

                pthread_mutex_lock(&r->lock);
                float gain = r->muted ? 0.0f : r->volume_gain;
                pthread_mutex_unlock(&r->lock);

                int ok = jb_read_s16_stereo(&r->jb, out_pcm, chunk_frames, step, gain, &pL, &pR, &buf_f);

                pthread_mutex_lock(&r->lock);
                r->buffer_ms = (r->stream_rate > 0) ? (buf_f * 1000.0 / (double)r->stream_rate) : 0.0;
                if (ok) {
                    r->peak_l = pL;
                    r->peak_r = pR;
                } else {
                    r->peak_l *= 0.8f;
                    r->peak_r *= 0.8f;
                }
                pthread_mutex_unlock(&r->lock);

                if (g_pa.simple_write(pa, out_pcm, sizeof(out_pcm), &pa_err) < 0) {
                    break;
                }
            }
            g_pa.simple_free(pa);
        } else {
            /* Fallback via pacat or aplay */
            FILE *fp = popen("pacat --format=s16le --rate=48000 --channels=2 --latency-msec=20 2>/dev/null || aplay -q -f S16_LE -r 48000 -c 2 -t raw 2>/dev/null", "w");
            if (!fp) {
                sleep_ms(1000);
                continue;
            }
            while (r->running) {
                double step = (double)r->stream_rate / (double)dev_rate;
                float pL = 0.0f, pR = 0.0f;
                double buf_f = 0.0;
                pthread_mutex_lock(&r->lock);
                float gain = r->muted ? 0.0f : r->volume_gain;
                pthread_mutex_unlock(&r->lock);

                int ok = jb_read_s16_stereo(&r->jb, out_pcm, chunk_frames, step, gain, &pL, &pR, &buf_f);
                pthread_mutex_lock(&r->lock);
                r->buffer_ms = (r->stream_rate > 0) ? (buf_f * 1000.0 / (double)r->stream_rate) : 0.0;
                r->peak_l = ok ? pL : (r->peak_l * 0.8f);
                r->peak_r = ok ? pR : (r->peak_r * 0.8f);
                pthread_mutex_unlock(&r->lock);

                if (fwrite(out_pcm, 1, sizeof(out_pcm), fp) < sizeof(out_pcm)) break;
                fflush(fp);
            }
            pclose(fp);
            sleep_ms(500);
        }
    }
    return NULL;
}

lns_receiver *lns_receiver_create(void) {
    lns_receiver *r = (lns_receiver *)calloc(1, sizeof(lns_receiver));
    if (!r) return NULL;
    r->udp_sock = -1;
    r->volume_gain = 1.0f;
    r->stream_rate = 48000;
    r->stream_channels = 2;
    r->latency_ms = 30;
    pthread_mutex_init(&r->lock, NULL);
    jb_init(&r->jb, 1440);
    snprintf(r->status_text, sizeof(r->status_text), "Desconectado");
    return r;
}

int lns_receiver_start(lns_receiver *r, const char *device, const char *target_ip,
                       int audio_port, int use_multicast, const char *multicast_group,
                       int latency_ms, int volume_percent, int muted,
                       int null_sink_test, char *err_buf, size_t err_size) {
    if (!r || r->running) return 0;

    snprintf(r->device, sizeof(r->device), "%s", device ? device : "");
    snprintf(r->target_ip, sizeof(r->target_ip), "%s", target_ip ? target_ip : "");
    r->audio_port = (audio_port >= 1024 && audio_port <= 65535) ? audio_port : LNS_DEFAULT_AUDIO_PORT;
    r->use_multicast = use_multicast ? 1 : 0;
    snprintf(r->multicast_group, sizeof(r->multicast_group), "%s",
             (multicast_group && multicast_group[0]) ? multicast_group : LNS_DEFAULT_MULTICAST_GROUP);
    r->latency_ms = latency_ms < 10 ? 10 : (latency_ms > 250 ? 250 : latency_ms);
    r->null_sink_test = null_sink_test ? 1 : 0;
    lns_receiver_set_volume(r, volume_percent, muted);

    if (!r->use_multicast) {
        memset(&r->target_addr, 0, sizeof(r->target_addr));
        r->target_addr.sin_family = AF_INET;
        r->target_addr.sin_port = htons((uint16_t)r->audio_port);

        if (inet_pton(AF_INET, r->target_ip, &r->target_addr.sin_addr) != 1) {
            struct addrinfo hints, *res = NULL;
            memset(&hints, 0, sizeof(hints));
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            if (getaddrinfo(r->target_ip, NULL, &hints, &res) != 0 || !res) {
                if (err_buf) snprintf(err_buf, err_size, "No se pudo resolver la IP o equipo '%s'.", r->target_ip);
                return 0;
            }
            r->target_addr.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
            inet_ntop(AF_INET, &r->target_addr.sin_addr, r->target_ip, sizeof(r->target_ip));
            freeaddrinfo(res);
        }
    }

    r->udp_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (r->udp_sock < 0) {
        if (err_buf) snprintf(err_buf, err_size, "Error creando socket UDP: %s", strerror(errno));
        return 0;
    }

    int rcvbuf = 512 * 1024;
    setsockopt(r->udp_sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    struct timeval tv = {0, 250000};
    setsockopt(r->udp_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (r->use_multicast) {
        int yes = 1;
        setsockopt(r->udp_sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#ifdef SO_REUSEPORT
        setsockopt(r->udp_sock, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes));
#endif
        bind_addr.sin_port = htons((uint16_t)r->audio_port);
        if (bind(r->udp_sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) != 0) {
            if (err_buf) snprintf(err_buf, err_size, "No se pudo abrir puerto multicast %d: %s", r->audio_port, strerror(errno));
            close(r->udp_sock);
            r->udp_sock = -1;
            return 0;
        }
        join_multicast_all_ifaces(r->udp_sock, r->multicast_group);
    } else {
        bind_addr.sin_port = 0;
        if (bind(r->udp_sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) != 0) {
            if (err_buf) snprintf(err_buf, err_size, "Error en bind UDP: %s", strerror(errno));
            close(r->udp_sock);
            r->udp_sock = -1;
            return 0;
        }
    }

    r->stream_rate = 48000;
    r->stream_channels = 2;
    jb_set_target(&r->jb, (48000 * r->latency_ms) / 1000);
    jb_reset(&r->jb);

    pthread_mutex_lock(&r->lock);
    r->packets_received = 0;
    r->packets_lost = 0;
    r->bytes_window = 0;
    r->bitrate_kbps = 0.0;
    r->bitrate_last_sec = lns_now_sec();
    r->buffer_ms = 0.0;
    r->peak_l = 0.0f;
    r->peak_r = 0.0f;
    r->receiving_audio = 0;
    r->last_pkt_sec = 0.0;
    if (r->use_multicast)
        snprintf(r->status_text, sizeof(r->status_text), "Escuchando Multicast %s:%d...", r->multicast_group, r->audio_port);
    else
        snprintf(r->status_text, sizeof(r->status_text), "Conectando con %s:%d...", r->target_ip, r->audio_port);
    pthread_mutex_unlock(&r->lock);

    r->running = 1;
    pthread_create(&r->net_thread, NULL, receiver_net_thread, r);
    pthread_create(&r->play_thread, NULL, receiver_play_thread, r);
    return 1;
}

void lns_receiver_stop(lns_receiver *r) {
    if (!r || !r->running) return;

    if (!r->use_multicast && r->udp_sock >= 0) {
        uint8_t bye[256];
        char host[128];
        get_hostname_safe(host, sizeof(host));
        size_t bye_len = build_control_packet(bye, sizeof(bye), LNS_PKT_CLIENT_BYE, host);
        sendto(r->udp_sock, bye, bye_len, 0, (struct sockaddr *)&r->target_addr, sizeof(r->target_addr));
    }

    r->running = 0;
    if (r->udp_sock >= 0) {
        shutdown(r->udp_sock, SHUT_RDWR);
        close(r->udp_sock);
        r->udp_sock = -1;
    }

    pthread_join(r->net_thread, NULL);
    pthread_join(r->play_thread, NULL);

    pthread_mutex_lock(&r->lock);
    r->peak_l = 0.0f;
    r->peak_r = 0.0f;
    r->receiving_audio = 0;
    r->bitrate_kbps = 0.0;
    r->buffer_ms = 0.0;
    snprintf(r->status_text, sizeof(r->status_text), "Desconectado");
    pthread_mutex_unlock(&r->lock);
}

void lns_receiver_set_volume(lns_receiver *r, int volume_percent, int muted) {
    if (!r) return;
    if (volume_percent < 0) volume_percent = 0;
    if (volume_percent > 150) volume_percent = 150;
    pthread_mutex_lock(&r->lock);
    r->volume_gain = (float)volume_percent / 100.0f;
    r->muted = muted ? 1 : 0;
    pthread_mutex_unlock(&r->lock);
}

void lns_receiver_set_latency(lns_receiver *r, int latency_ms) {
    if (!r) return;
    if (latency_ms < 10) latency_ms = 10;
    if (latency_ms > 250) latency_ms = 250;
    r->latency_ms = latency_ms;
    jb_set_target(&r->jb, (r->stream_rate * latency_ms) / 1000);
}

void lns_receiver_get_stats(lns_receiver *r, lns_receiver_stats *out) {
    memset(out, 0, sizeof(*out));
    if (!r) return;

    pthread_mutex_lock(&r->lock);
    double now = lns_now_sec();
    double dt = now - r->bitrate_last_sec;
    if (dt >= 0.5) {
        r->bitrate_kbps = ((double)r->bytes_window * 8.0) / (dt * 1000.0);
        r->bytes_window = 0;
        r->bitrate_last_sec = now;
    }
    out->is_running = r->running;
    out->is_receiving_audio = r->receiving_audio;
    snprintf(out->status_text, sizeof(out->status_text), "%s", r->status_text);
    out->peak_l = r->peak_l;
    out->peak_r = r->peak_r;
    out->buffer_ms = r->buffer_ms;
    out->bitrate_kbps = r->bitrate_kbps;
    out->packets_received = r->packets_received;
    out->packets_lost = r->packets_lost;
    uint64_t total = r->packets_received + r->packets_lost;
    out->packet_loss_pct = total > 0 ? ((double)r->packets_lost * 100.0 / (double)total) : 0.0;
    out->stream_sample_rate = r->stream_rate;
    out->stream_channels = r->stream_channels;
    pthread_mutex_unlock(&r->lock);
}

int lns_receiver_is_running(lns_receiver *r) {
    return r ? r->running : 0;
}

void lns_receiver_destroy(lns_receiver *r) {
    if (!r) return;
    lns_receiver_stop(r);
    pthread_mutex_destroy(&r->jb.lock);
    pthread_mutex_destroy(&r->lock);
    free(r);
}

/* ============================================================================
 * Automated Self-Test (runs cleanly even in headless Linux CI)
 * ============================================================================ */

int lns_run_selftest(void) {
    printf("=== LANsound Linux Self-Test ===\n");

    /* 1. Protocol header round-trip */
    uint8_t hdr[LNS_HEADER_SIZE];
    lns_write_header(hdr, LNS_PKT_AUDIO_PCM16, 2, 16, 987654, 48000);
    uint8_t pt, ch, bits;
    uint32_t seq, rate;
    if (!lns_parse_header(hdr, sizeof(hdr), &pt, &ch, &bits, &seq, &rate) ||
        pt != LNS_PKT_AUDIO_PCM16 || ch != 2 || bits != 16 || seq != 987654 || rate != 48000) {
        fprintf(stderr, "FAIL: Protocol header round-trip\n");
        return 1;
    }
    printf("[1/4] Protocol header round-trip: OK\n");

    /* 2. Discovery beacon round-trip */
    char beacon[256];
    int blen = lns_build_beacon(beacon, sizeof(beacon), "LinuxStudio", "archbox", 55188, 48000, 2, "unicast", LNS_DEFAULT_MULTICAST_GROUP);
    lns_discovered_sender parsed;
    if (blen <= 0 || !lns_parse_beacon(beacon, (size_t)blen, "192.168.1.50", &parsed) ||
        strcmp(parsed.stream_name, "LinuxStudio") != 0 || parsed.audio_port != 55188) {
        fprintf(stderr, "FAIL: Discovery beacon parse\n");
        return 1;
    }
    printf("[2/4] Discovery beacon round-trip: OK\n");

    /* 3. JitterBuffer PLL test */
    jitter_buffer jb;
    jb_init(&jb, 1440);
    uint8_t pkt_payload[240 * 4];
    for (int f = 0; f < 240; f++) {
        int16_t v = 10000;
        pkt_payload[f * 4 + 0] = (uint8_t)(v & 0xFF);
        pkt_payload[f * 4 + 1] = (uint8_t)((v >> 8) & 0xFF);
        pkt_payload[f * 4 + 2] = pkt_payload[f * 4 + 0];
        pkt_payload[f * 4 + 3] = pkt_payload[f * 4 + 1];
    }
    for (int p = 0; p < 10; p++) jb_push_pcm16(&jb, pkt_payload, 240, 2);
    int16_t out_pcm[480 * 2];
    float pL, pR;
    double bufF;
    if (!jb_read_s16_stereo(&jb, out_pcm, 480, 1.0, 1.0f, &pL, &pR, &bufF) || pL < 0.25f) {
        fprintf(stderr, "FAIL: JitterBuffer PLL read\n");
        return 1;
    }
    pthread_mutex_destroy(&jb.lock);
    printf("[3/4] JitterBuffer PLL read: OK (peak=%.2f, buffered=%.0f frames)\n", pL, bufF);

    /* 4. Live localhost UDP Sender <-> Receiver + Discovery */
    int test_port = 55193;
    lns_discovery *disc = lns_discovery_start();
    lns_sender *sender = lns_sender_create();
    lns_receiver *receiver = lns_receiver_create();
    char err[256] = {0};

    if (!lns_sender_start(sender, "", "LinuxSelfTest", test_port, 48000, 2, 0, LNS_DEFAULT_MULTICAST_GROUP, 1, err, sizeof(err))) {
        fprintf(stderr, "FAIL: Sender start: %s\n", err);
        return 1;
    }
    if (!lns_receiver_start(receiver, "", "127.0.0.1", test_port, 0, LNS_DEFAULT_MULTICAST_GROUP, 30, 100, 0, 1, err, sizeof(err))) {
        fprintf(stderr, "FAIL: Receiver start: %s\n", err);
        return 1;
    }

    sleep_ms(1600);

    lns_sender_stats ss;
    lns_receiver_stats rs;
    lns_sender_get_stats(sender, &ss);
    lns_receiver_get_stats(receiver, &rs);

    lns_discovered_sender found[8];
    int nf = disc ? lns_discovery_get(disc, found, 8) : 0;
    int saw_self = 0;
    for (int i = 0; i < nf; i++) {
        if (strcmp(found[i].stream_name, "LinuxSelfTest") == 0) saw_self = 1;
    }

    printf("[4/4] Live UDP loopback: sent=%llu (clients=%d) | recv=%llu lost=%llu (buf=%.1f ms, peak=%.2f) | discovered=%s\n",
           (unsigned long long)ss.packets_sent, ss.client_count,
           (unsigned long long)rs.packets_received, (unsigned long long)rs.packets_lost,
           rs.buffer_ms, rs.peak_l, saw_self ? "YES" : "NO");

    lns_receiver_destroy(receiver);
    lns_sender_destroy(sender);
    if (disc) lns_discovery_stop(disc);

    if (ss.client_count < 1 || rs.packets_received < 100 || rs.peak_l < 0.2f) {
        fprintf(stderr, "FAIL: Live UDP loopback criteria not met\n");
        return 1;
    }

    printf("ALL LINUX SELF-TESTS PASSED!\n");
    return 0;
}
