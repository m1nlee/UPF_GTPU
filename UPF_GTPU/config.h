#ifndef CONFIG_H
#define CONFIG_H

#define _GNU_SOURCE                     
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <time.h>
#include <signal.h>
#include <pthread.h>
#include <math.h>
#include <sys/time.h>
#include <stdint.h>

/* Network Configuration */
#define SERVER_IP "127.0.0.1"
#define SERVER_PORT 2152                // GTP-U standard port
#define MAX_UE 1000
#define PACKET_SIZE 1400
#define SIMULATION_TIME 300
#define SOCKET_BUFFER_SIZE (8 * 1024 * 1024)
#define DEFAULT_APN_ID 1
#define TEID_BASE 0x11111111            // Base TEID for direct indexing
#define MAX_WORKER_THREADS 16           // Maximum worker threads

/* UE Configuration Structure */
typedef struct {
    uint16_t ue_id;                     // Unique UE identifier
    uint32_t teid;                      // GTP-U Tunnel Endpoint ID
    uint8_t data_rate_mbps;             // UE transmission rate
} ue_config_t;

/* SRTCM Packet Colors (RFC 2697) */
typedef enum {
    COLOR_GREEN = 0,                    // Conforms to CIR
    COLOR_YELLOW = 1,                   // Exceeds CIR, within EIR
    COLOR_RED = 2                       // Exceeds both CIR and EIR
} packet_color_t;

/* Single Rate Three Color Marker Structure */
typedef struct {
    double cir;                         // Committed Information Rate (bytes/sec)
    double cbs;                         // Committed Burst Size (bytes)
    double ebs;                         // Excess Burst Size (bytes)
    double tc_tokens, te_tokens;        // Token buckets
    double last_update_time;
    uint64_t green_packets;
    uint64_t yellow_packets;
    uint64_t red_packets;
    uint64_t green_bytes;
    uint64_t yellow_bytes;
    uint64_t red_bytes;
    pthread_mutex_t mutex;
} srtcm_t;

/* Traffic Enforcement Statistics */
typedef struct {
    uint64_t packets_conforming;
    uint64_t packets_exceeding;
    uint64_t bytes_conforming;
    uint64_t bytes_exceeding;
    double avg_rate_mbps;
    double peak_rate_mbps;
} enforcement_stats_t;

/* Minimal GTP-U Header (RFC 29060) */
typedef struct {
    uint8_t flags;                      // Version=1, PT=1, others=0
    uint8_t message_type;               // 255 for T-PDU
    uint16_t length;                    // Length of payload
    uint32_t teid;                      // Tunnel Endpoint Identifier
} __attribute__((packed)) gtpu_header_t;

/* Per-UE Statistics */
typedef struct {
    uint16_t ue_id;
    uint64_t packets_sent;
    uint64_t packets_received;
    uint64_t packets_dropped_session;   // Session-level drops
    uint64_t packets_dropped_apn;       // APN-level drops
    uint64_t bytes_sent;
    uint64_t bytes_received;
    double start_time;
    double last_display_time;
    srtcm_t session_srtcm;              // Per-UE enforcer
    enforcement_stats_t enforcement;
    pthread_mutex_t mutex;
} ue_stats_t;

/* APN Statistics - Single APN */
typedef struct {
    srtcm_t apn_srtcm;                  // Aggregate enforcer
    uint64_t total_packets;
    uint64_t dropped_packets;
    double current_rate_mbps;
    pthread_mutex_t mutex;
} apn_stats_t;

/* Worker Thread Structure */
typedef struct {
    int thread_id;
    int sockfd;
    uint64_t packets_processed;         // Per-thread statistics
    pthread_t thread;
} worker_thread_t;

/* Global Variables */
extern uint16_t NUM_UE;
extern ue_config_t* ue_config;
extern apn_stats_t apn_stats;           // Single APN instance

/* Function Prototypes */
double get_current_time(void);
void print_separator(void);
const char* color_to_string(packet_color_t color);
void generate_ue_config(uint16_t num_ues);
void cleanup_ue_config(void);
void print_ue_info(void);
void init_srtcm(srtcm_t* srtcm, double rate_mbps, double cbs_mb, double ebs_mb);
packet_color_t srtcm_color_packet(srtcm_t* srtcm, uint16_t packet_size);
uint8_t get_ue_allowed_rate(uint16_t ue_index);  // Calculate UPF allowed rate
int get_ue_index_by_teid(uint32_t teid);        // Direct TEID to index conversion
int validate_gtpu_header(gtpu_header_t* header, uint16_t packet_size);
int apply_srtcm_enforcement(uint16_t ue_index, uint16_t packet_size);

#endif /* CONFIG_H */
