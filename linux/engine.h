#ifndef LANSOUND_ENGINE_H
#define LANSOUND_ENGINE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LNS_DEFAULT_AUDIO_PORT      55123
#define LNS_DISCOVERY_PORT          55124
#define LNS_DEFAULT_MULTICAST_GROUP "239.255.77.77"
#define LNS_DISCOVERY_MULTICAST     "239.255.77.78"

#define LNS_PROTO_VERSION           1
#define LNS_HEADER_SIZE             16

#define LNS_PKT_AUDIO_PCM16         1
#define LNS_PKT_SILENCE             2
#define LNS_PKT_CLIENT_HELLO        3
#define LNS_PKT_CLIENT_BYE          4
#define LNS_PKT_SERVER_ACK          5

#define LNS_MAX_CLIENTS             32
#define LNS_MAX_DISCOVERED          32
#define LNS_MAX_DEVICES             32

typedef struct {
    char id[256];
    char name[256];
    int is_default;
} lns_device_info;

typedef struct {
    char stream_name[128];
    char hostname[128];
    char ip[64];
    int audio_port;
    int sample_rate;
    int channels;
    char delivery_mode[32];
    char multicast_group[64];
    double last_seen_sec;
} lns_discovered_sender;

typedef struct {
    char hostname[128];
    char ip[64];
    uint16_t port;
    double last_seen_sec;
} lns_client_info;

typedef struct {
    int is_running;
    int is_audio_active;
    char status_text[256];
    float peak_l;
    float peak_r;
    double bitrate_kbps;
    uint64_t packets_sent;
    int client_count;
    lns_client_info clients[LNS_MAX_CLIENTS];
} lns_sender_stats;

typedef struct {
    int is_running;
    int is_receiving_audio;
    char status_text[256];
    float peak_l;
    float peak_r;
    double buffer_ms;
    double bitrate_kbps;
    double packet_loss_pct;
    uint64_t packets_received;
    uint64_t packets_lost;
    int stream_sample_rate;
    int stream_channels;
} lns_receiver_stats;

typedef struct {
    char mode[16];              /* "sender" or "receiver" */
    char stream_name[128];
    int audio_port;
    char delivery_mode[16];     /* "unicast" or "multicast" */
    char multicast_group[64];
    int sample_rate;            /* 48000 or 24000 */
    int channels;               /* 2 or 1 */
    char sender_device[256];    /* "" = auto default monitor */
    char receiver_device[256];  /* "" = auto default sink */
    char last_target_ip[128];
    int latency_ms;             /* 15, 30, 60, 120 */
    int volume_percent;         /* 0..150 */
    int autostart_stream;       /* 0 or 1 */
} lns_config;

/* Opaque engine handles */
typedef struct lns_sender lns_sender;
typedef struct lns_receiver lns_receiver;
typedef struct lns_discovery lns_discovery;

/* Time & utility helpers */
double lns_now_sec(void);
void lns_get_local_ips(char *out_buf, size_t out_size);
int lns_list_audio_devices(int capture_monitors, lns_device_info *out_list, int max_count);

/* Config & Linux desktop integration */
void lns_config_defaults(lns_config *cfg);
void lns_config_load(lns_config *cfg);
void lns_config_save(const lns_config *cfg);
int lns_autostart_is_enabled(void);
int lns_autostart_set(int enable, const char *exec_path, int autostart_stream);

/* Protocol helpers (exposed for self-test) */
void lns_write_header(uint8_t *buf, uint8_t pkt_type, uint8_t channels, uint8_t bits, uint32_t seq, uint32_t rate);
int lns_parse_header(const uint8_t *buf, size_t len, uint8_t *pkt_type, uint8_t *channels, uint8_t *bits, uint32_t *seq, uint32_t *rate);
int lns_build_beacon(char *out, size_t out_size, const char *stream_name, const char *hostname,
                     int port, int rate, int channels, const char *mode, const char *mc_group);
int lns_parse_beacon(const char *data, size_t len, const char *source_ip, lns_discovered_sender *out);

/* LAN Discovery */
lns_discovery *lns_discovery_start(void);
int lns_discovery_get(lns_discovery *d, lns_discovered_sender *out_list, int max_count);
void lns_discovery_stop(lns_discovery *d);

/* Audio Sender */
lns_sender *lns_sender_create(void);
int lns_sender_start(lns_sender *s, const char *device, const char *stream_name,
                     int audio_port, int sample_rate, int channels,
                     int use_multicast, const char *multicast_group,
                     int synthetic_tone_test, char *err_buf, size_t err_size);
void lns_sender_stop(lns_sender *s);
void lns_sender_get_stats(lns_sender *s, lns_sender_stats *out);
int lns_sender_is_running(lns_sender *s);
void lns_sender_destroy(lns_sender *s);

/* Audio Receiver */
lns_receiver *lns_receiver_create(void);
int lns_receiver_start(lns_receiver *r, const char *device, const char *target_ip,
                       int audio_port, int use_multicast, const char *multicast_group,
                       int latency_ms, int volume_percent, int muted,
                       int null_sink_test, char *err_buf, size_t err_size);
void lns_receiver_stop(lns_receiver *r);
void lns_receiver_set_volume(lns_receiver *r, int volume_percent, int muted);
void lns_receiver_set_latency(lns_receiver *r, int latency_ms);
void lns_receiver_get_stats(lns_receiver *r, lns_receiver_stats *out);
int lns_receiver_is_running(lns_receiver *r);
void lns_receiver_destroy(lns_receiver *r);

/* Self-test (returns 0 on pass) */
int lns_run_selftest(void);

#ifdef __cplusplus
}
#endif

#endif /* LANSOUND_ENGINE_H */
