#include "config.h"

/*
 * 5G UPF (User Plane Function) Simulator
 * Implements bit-rate enforcement using SRTCM algorithm
 * Features: Session-AMBR, APN-AMBR, GTP-U processing, Multi-UE support
 */

/* Global Variables Definition */
uint16_t NUM_UE = 10;
ue_config_t* ue_config = NULL;

/* UPF-specific Globals */
volatile int running = 1;
ue_stats_t* upf_stats = NULL;
apn_stats_t apn_stats;                  // Single APN instance (not array)
pthread_mutex_t display_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Multi-threading globals */
uint16_t num_worker_threads = 4;        // Default 4 worker threads
worker_thread_t* workers = NULL;

/* ========================================================================
 * UTILITY FUNCTIONS
 * ======================================================================== */

/* Get current time in seconds with nanosecond precision */
double get_current_time(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1000000000.0;
}

/* Print visual separator for output formatting */
void print_separator(void) {
    printf("================================================================\n");
}

/* Convert packet color enum to string */
const char* color_to_string(packet_color_t color) {
    switch(color) {
        case COLOR_GREEN: return "GREEN";
        case COLOR_YELLOW: return "YELLOW";
        case COLOR_RED: return "RED";
        default: return "UNKNOWN";
    }
}

/* Calculate UPF allowed rate for a UE (80-90% of data rate) */
uint8_t get_ue_allowed_rate(uint16_t ue_index) {
    if (ue_index >= NUM_UE) return 1;
    
    uint8_t percentage = 80 + (ue_index % 11);  // 80-90% range
    uint8_t allowed_rate = (uint8_t)((ue_config[ue_index].data_rate_mbps * percentage) / 100);
    
    return (allowed_rate < 1) ? 1 : allowed_rate;  // Minimum 1 Mbps
}

/* ========================================================================
 * UE CONFIGURATION MANAGEMENT
 * ======================================================================== */

/* Generate UE configurations with realistic parameters */
void generate_ue_config(uint16_t num_ues) {
    NUM_UE = num_ues;
    
    ue_config = malloc(sizeof(ue_config_t) * NUM_UE);
    if (!ue_config) {
        printf("Error: Cannot allocate memory\n");
        exit(1);
    }
    
    for (uint16_t i = 0; i < NUM_UE; i++) {
        ue_config[i].ue_id = i + 1;
        
        // Generate sequential TEID for direct indexing
        ue_config[i].teid = TEID_BASE + i;
        
        // Data rate: 5-15 Mbps
        ue_config[i].data_rate_mbps = 5 + (i % 11);
    }
    printf("Generated %u UE configurations\n", NUM_UE);
}

/* Free UE configuration memory */
void cleanup_ue_config(void) {
    if (ue_config) { 
        free(ue_config); 
        ue_config = NULL; 
    }
}

/* Display UE configuration table */
void print_ue_info(void) {
    printf("UE Configuration: %d UEs\n", NUM_UE);
    print_separator();
    printf("%-4s %-10s %-8s %-8s\n", "UE", "TEID", "Data", "UPF");
    printf("%-4s %-10s %-8s %-8s\n", "ID", "Tunnel", "Rate", "Limit");
    print_separator();
    
    int show = (NUM_UE > 10) ? 10 : NUM_UE;
    for (int i = 0; i < show; i++) {
        printf("%-4d 0x%08X %-8d %-8d\n",
               ue_config[i].ue_id, 
               ue_config[i].teid,
               ue_config[i].data_rate_mbps,
               get_ue_allowed_rate(i));
    }
    if (NUM_UE > 10) printf("... and %d more\n", NUM_UE - 10);
    print_separator();
}

/* ========================================================================
 * SRTCM TRAFFIC POLICING (RFC 2697)
 * ======================================================================== */

/* Initialize SRTCM with rate and burst parameters */
void init_srtcm(srtcm_t* srtcm, double rate_mbps, double cbs_mb, double ebs_mb) {
    srtcm->cir = rate_mbps * 1024 * 1024 / 8;  // Convert to bytes/sec
    srtcm->cbs = cbs_mb * 1024 * 1024;         // Convert to bytes
    srtcm->ebs = ebs_mb * 1024 * 1024;
    srtcm->tc_tokens = srtcm->cbs;              // Start with full buckets
    srtcm->te_tokens = srtcm->ebs;
    srtcm->last_update_time = get_current_time();
    srtcm->green_packets = srtcm->yellow_packets = srtcm->red_packets = 0;
    srtcm->green_bytes = srtcm->yellow_bytes = srtcm->red_bytes = 0;
    pthread_mutex_init(&srtcm->mutex, NULL);
}

/* SRTCM packet coloring: GREEN/YELLOW/RED based on token availability */
packet_color_t srtcm_color_packet(srtcm_t* srtcm, uint16_t packet_size) {
    pthread_mutex_lock(&srtcm->mutex);
    
    double current_time = get_current_time();
    double time_elapsed = current_time - srtcm->last_update_time;
    if (time_elapsed > 1.0) time_elapsed = 1.0;  // Prevent overflow
    
    // Add tokens based on CIR
    double tokens_to_add = srtcm->cir * time_elapsed;
    srtcm->tc_tokens += tokens_to_add;
    
    // Handle committed bucket overflow
    if (srtcm->tc_tokens > srtcm->cbs) {
        double overflow = srtcm->tc_tokens - srtcm->cbs;
        srtcm->tc_tokens = srtcm->cbs;
        srtcm->te_tokens += overflow;
        if (srtcm->te_tokens > srtcm->ebs) srtcm->te_tokens = srtcm->ebs;
    }
    srtcm->last_update_time = current_time;
    
    // Determine packet color
    packet_color_t color;
    if (srtcm->tc_tokens >= packet_size) {
        srtcm->tc_tokens -= packet_size;
        color = COLOR_GREEN;
        srtcm->green_packets++; srtcm->green_bytes += packet_size;
    } else if (srtcm->te_tokens >= packet_size) {
        srtcm->te_tokens -= packet_size;
        color = COLOR_YELLOW;
        srtcm->yellow_packets++; srtcm->yellow_bytes += packet_size;
    } else {
        color = COLOR_RED;
        srtcm->red_packets++; srtcm->red_bytes += packet_size;
    }
    
    pthread_mutex_unlock(&srtcm->mutex);
    return color;
}

/* ========================================================================
 * MULTI-THREADED PACKET PROCESSING
 * ======================================================================== */

/* Worker thread function - each thread processes packets independently */
void* packet_worker_thread(void* arg) {
    worker_thread_t* worker = (worker_thread_t*)arg;
    char packet_buffer[PACKET_SIZE * 2];
    struct sockaddr_in client_addr;
    socklen_t client_len = sizeof(client_addr);
    
    // Set receive timeout for non-blocking behavior
    struct timeval timeout;
    timeout.tv_sec = 0;
    timeout.tv_usec = 100000;  // 100ms timeout
    setsockopt(worker->sockfd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    
    printf("Worker thread %d started\n", worker->thread_id);
    
    while (running) {
        // Each worker thread calls recvfrom() with timeout
        ssize_t received = recvfrom(worker->sockfd, packet_buffer, sizeof(packet_buffer), 0,
                                   (struct sockaddr*)&client_addr, &client_len);
        
        if (received >= sizeof(gtpu_header_t)) {
            gtpu_header_t* gtp_header = (gtpu_header_t*)packet_buffer;
            
            if (validate_gtpu_header(gtp_header, (uint16_t)received)) {
                uint32_t teid = ntohl(gtp_header->teid);
                int ue_index = get_ue_index_by_teid(teid);  
                
                if (ue_index >= 0) {
                    // Thread-safe UE statistics update
                    pthread_mutex_lock(&upf_stats[ue_index].mutex);
                    
                    if (apply_srtcm_enforcement((uint16_t)ue_index, (uint16_t)received) == 0) {
                        upf_stats[ue_index].packets_received++;
                        upf_stats[ue_index].bytes_received += received;
                    }
                    
                    pthread_mutex_unlock(&upf_stats[ue_index].mutex);
                    
                    // Update worker thread statistics (no mutex needed - thread local)
                    worker->packets_processed++;
                }
            }
        } 
    }
    
    printf("Worker thread %d stopping (processed %lu packets)\n", 
           worker->thread_id, worker->packets_processed);
    return NULL;
}

/* Initialize worker thread pool */
void init_worker_threads(int sockfd) {
    workers = malloc(sizeof(worker_thread_t) * num_worker_threads);
    if (!workers) {
        printf("Failed to allocate worker threads\n");
        exit(1);
    }
    
    printf("Creating %u worker threads for packet processing...\n", num_worker_threads);
    
    for (uint16_t i = 0; i < num_worker_threads; i++) {
        workers[i].thread_id = i + 1;
        workers[i].sockfd = sockfd;
        workers[i].packets_processed = 0;
        
        if (pthread_create(&workers[i].thread, NULL, packet_worker_thread, &workers[i]) != 0) {
            printf("Failed to create worker thread %d\n", i + 1);
            exit(1);
        }
    }
}

/* Wait for all worker threads to complete */
void cleanup_worker_threads(void) {
    if (!workers) return;
    
    printf("Waiting for worker threads to complete...\n");
    
    uint64_t total_processed = 0;
    for (uint16_t i = 0; i < num_worker_threads; i++) {
        pthread_join(workers[i].thread, NULL);
        total_processed += workers[i].packets_processed;
    }
    
    printf("All worker threads completed. Total packets processed: %lu\n", total_processed);
    free(workers);
    workers = NULL;
}

/* ========================================================================
 * UPF CORE FUNCTIONALITY
 * ======================================================================== */
void signal_handler(int sig) {
    running = 0;
    printf("\nStopping UPF...\n");
}

/* Direct TEID to UE index conversion - O(1) lookup */
int get_ue_index_by_teid(uint32_t teid) {
    if (teid < TEID_BASE) return -1;
    
    uint32_t index = teid - TEID_BASE;
    return (index < NUM_UE) ? (int)index : -1;
}

/* Find UE index by TEID - deprecated, use get_ue_index_by_teid() */
int find_ue_by_teid(uint32_t teid) {
    return get_ue_index_by_teid(teid);
}

/* Initialize UPF enforcement: session-level and APN-level SRTCM */
void init_upf_enforcement(void) {
    double start_time = get_current_time();
    
    upf_stats = malloc(sizeof(ue_stats_t) * NUM_UE);
    if (!upf_stats) { printf("Memory allocation failed\n"); exit(1); }
    
    uint16_t total_apn_ambr = 0;
    for (uint16_t i = 0; i < NUM_UE; i++) {
        upf_stats[i].ue_id = ue_config[i].ue_id;
        upf_stats[i].start_time = start_time;
        upf_stats[i].last_display_time = start_time;
        memset(&upf_stats[i].packets_sent, 0, sizeof(uint64_t) * 6);
        pthread_mutex_init(&upf_stats[i].mutex, NULL);
        
        // Session SRTCM: More generous burst to allow traffic bursts
        uint8_t allowed_rate = get_ue_allowed_rate(i);
        double cbs_mb = (allowed_rate * 5.0) / 8.0;  // 5 sec burst (was 3)
        double ebs_mb = (allowed_rate * 8.0) / 8.0;  // 8 sec excess (was 5)
        init_srtcm(&upf_stats[i].session_srtcm, allowed_rate, cbs_mb, ebs_mb);
        
        total_apn_ambr += allowed_rate;
    }
    
    // APN SRTCM: Tighter burst control to create realistic contention
    apn_stats.total_packets = apn_stats.dropped_packets = 0;
    double apn_cbs_mb = (total_apn_ambr * 1.5) / 8.0;  // Smaller burst window
    double apn_ebs_mb = (total_apn_ambr * 2.0) / 8.0;  // Limited excess burst
    
    init_srtcm(&apn_stats.apn_srtcm, total_apn_ambr, apn_cbs_mb, apn_ebs_mb);
    pthread_mutex_init(&apn_stats.mutex, NULL);
    
    printf("UPF initialized: %u UEs, APN-AMBR: %u Mbps (session bursts allowed to test APN limits)\n", 
           NUM_UE, total_apn_ambr);
}

/* Validate GTP-U header - simplified */
int validate_gtpu_header(gtpu_header_t* header, uint16_t packet_size) {
    return ((header->flags & 0xE0) == 0x20 &&        // Version=1, PT=1
            header->message_type == 255 &&            // T-PDU
            get_ue_index_by_teid(ntohl(header->teid)) != -1);  // Valid TEID
}

/* Apply two-level SRTCM enforcement: session then APN */
int apply_srtcm_enforcement(uint16_t ue_index, uint16_t packet_size) {
    ue_stats_t* ue_stat = &upf_stats[ue_index];
    
    // Check session-level first
    packet_color_t ue_color = srtcm_color_packet(&ue_stat->session_srtcm, packet_size);
    
    if (ue_color == COLOR_RED) {
        // Session limit exceeded - drop without checking APN
        ue_stat->packets_dropped_session++;
        ue_stat->enforcement.packets_exceeding++;
        ue_stat->enforcement.bytes_exceeding += packet_size;
        return 1;
    }
    
    // Check APN-level if session passed
    packet_color_t apn_color = srtcm_color_packet(&apn_stats.apn_srtcm, packet_size);
    
    if (apn_color == COLOR_RED) {
        ue_stat->packets_dropped_apn++;
        pthread_mutex_lock(&apn_stats.mutex);
        apn_stats.dropped_packets++;
        pthread_mutex_unlock(&apn_stats.mutex);
        return 2;
    }
    
    // Both passed
    ue_stat->enforcement.packets_conforming++;
    ue_stat->enforcement.bytes_conforming += packet_size;
    pthread_mutex_lock(&apn_stats.mutex);
    apn_stats.total_packets++;
    pthread_mutex_unlock(&apn_stats.mutex);
    return 0;
}

/* Display comprehensive UPF statistics */
void display_srtcm_enforcement_stats(void) {
    pthread_mutex_lock(&display_mutex);
    
    double current_time = get_current_time();
    uint64_t total_received = 0, total_session_drops = 0, total_apn_drops = 0;
    uint64_t total_green = 0, total_yellow = 0, total_red = 0;
    double total_throughput = 0;
    
    printf("\n--- UPF Stats (%.1fs) - %u UEs ---\n", current_time - upf_stats[0].start_time, NUM_UE);
    
    // Collect totals
    for (uint16_t i = 0; i < NUM_UE; i++) {
        pthread_mutex_lock(&upf_stats[i].mutex);
        pthread_mutex_lock(&upf_stats[i].session_srtcm.mutex);
        
        double elapsed = current_time - upf_stats[i].start_time;
        double throughput_mbps = (upf_stats[i].bytes_received * 8.0) / (elapsed * 1024 * 1024);
        
        total_received += upf_stats[i].packets_received;
        total_session_drops += upf_stats[i].packets_dropped_session;
        total_apn_drops += upf_stats[i].packets_dropped_apn;
        total_green += upf_stats[i].session_srtcm.green_packets;
        total_yellow += upf_stats[i].session_srtcm.yellow_packets;
        total_red += upf_stats[i].session_srtcm.red_packets;
        total_throughput += throughput_mbps;
        
        pthread_mutex_unlock(&upf_stats[i].session_srtcm.mutex);
        pthread_mutex_unlock(&upf_stats[i].mutex);
    }
    
    if (NUM_UE <= 10) {
        // Detailed view for small deployments
        printf("%-4s %-8s %-8s %-8s %-8s %-6s %-6s %-6s %-8s %-10s\n",
               "UE", "Recv", "U-Drop", "A-Drop", "Drop%", "Green", "Yellow", "Red", "Rate", "Status");
        print_separator();
        
        for (uint16_t i = 0; i < NUM_UE; i++) {
            pthread_mutex_lock(&upf_stats[i].mutex);
            pthread_mutex_lock(&upf_stats[i].session_srtcm.mutex);
            
            double elapsed = current_time - upf_stats[i].start_time;
            double throughput_mbps = (upf_stats[i].bytes_received * 8.0) / (elapsed * 1024 * 1024);
            
            uint64_t total_attempts = upf_stats[i].packets_received + 
                                     upf_stats[i].packets_dropped_session + 
                                     upf_stats[i].packets_dropped_apn;
            
            double drop_percentage = total_attempts > 0 ? 
                ((double)(upf_stats[i].packets_dropped_session + upf_stats[i].packets_dropped_apn) / total_attempts) * 100 : 0;
            
            const char* status = "OK";
            if (upf_stats[i].packets_dropped_session > 0) status = "UE-LIMIT";
            if (upf_stats[i].packets_dropped_apn > 0) status = "AGG-LIMIT";
            
            printf("%-4u %-8lu %-8lu %-8lu %-7.1f%% %-6lu %-6lu %-6lu %-7.2f %-10s\n",
                   upf_stats[i].ue_id, upf_stats[i].packets_received,
                   upf_stats[i].packets_dropped_session, upf_stats[i].packets_dropped_apn,
                   drop_percentage, upf_stats[i].session_srtcm.green_packets, 
                   upf_stats[i].session_srtcm.yellow_packets, upf_stats[i].session_srtcm.red_packets,
                   throughput_mbps, status);
            
            pthread_mutex_unlock(&upf_stats[i].session_srtcm.mutex);
            pthread_mutex_unlock(&upf_stats[i].mutex);
        }
    } else {
        // Summary view for large deployments
        printf("Summary Mode - Showing first 5 UEs + totals\n");
        printf("%-4s %-8s %-8s %-8s %-8s %-8s\n", "UE", "Recv", "U-Drop", "A-Drop", "Drop%", "Rate");
        print_separator();
        
        for (uint16_t i = 0; i < 5; i++) {
            pthread_mutex_lock(&upf_stats[i].mutex);
            
            double elapsed = current_time - upf_stats[i].start_time;
            double throughput_mbps = (upf_stats[i].bytes_received * 8.0) / (elapsed * 1024 * 1024);
            
            uint64_t total_attempts = upf_stats[i].packets_received + 
                                     upf_stats[i].packets_dropped_session + 
                                     upf_stats[i].packets_dropped_apn;
            
            double drop_percentage = total_attempts > 0 ? 
                ((double)(upf_stats[i].packets_dropped_session + upf_stats[i].packets_dropped_apn) / total_attempts) * 100 : 0;
            
            printf("%-4u %-8lu %-8lu %-8lu %-7.1f%% %-7.2f\n",
                   upf_stats[i].ue_id, upf_stats[i].packets_received,
                   upf_stats[i].packets_dropped_session, upf_stats[i].packets_dropped_apn,
                   drop_percentage, throughput_mbps);
            
            pthread_mutex_unlock(&upf_stats[i].mutex);
        }
        printf("... and %u more UEs\n", NUM_UE - 5);
    }
    
    print_separator();
    printf("TOTAL: Recv=%lu, U-Drop=%lu, A-Drop=%lu, Rate=%.2f Mbps\n",
           total_received, total_session_drops, total_apn_drops, total_throughput);
    
    // Worker thread statistics
    if (workers) {
        uint64_t total_worker_processed = 0;
        printf("WORKER THREADS: ");
        for (uint16_t i = 0; i < num_worker_threads; i++) {
            printf("T%d:%lu ", workers[i].thread_id, workers[i].packets_processed);
            total_worker_processed += workers[i].packets_processed;
        }
        printf("(Total:%lu)\n", total_worker_processed);
    }
    
    // Color distribution
    uint64_t total_colored = total_green + total_yellow + total_red;
    if (total_colored > 0) {
        printf("COLOR: Green=%lu (%.1f%%), Yellow=%lu (%.1f%%), Red=%lu (%.1f%%)\n",
               total_green, (double)total_green/total_colored*100,
               total_yellow, (double)total_yellow/total_colored*100,
               total_red, (double)total_red/total_colored*100);
    }
    
    // APN aggregate stats
    uint16_t total_allowed = 0;
    for (uint16_t i = 0; i < NUM_UE; i++) total_allowed += get_ue_allowed_rate(i);
    
    pthread_mutex_lock(&apn_stats.apn_srtcm.mutex);
    printf("Aggregate: %.2f/%.2f Mbps, Colors(G:%lu Y:%lu R:%lu)\n",
           total_throughput, (double)total_allowed,
           apn_stats.apn_srtcm.green_packets,
           apn_stats.apn_srtcm.yellow_packets,
           apn_stats.apn_srtcm.red_packets);
    pthread_mutex_unlock(&apn_stats.apn_srtcm.mutex);
    
    print_separator();
    pthread_mutex_unlock(&display_mutex);
}

/* ========================================================================
 * MAIN FUNCTION
 * ======================================================================== */

int main(int argc, char* argv[]) {
    printf("=== UPF Bit-rate Enforcement (Multi-threaded) ===\n");
    
    // Parse command line arguments
    if (argc > 1) {
        int32_t temp_ue = atoi(argv[1]);
        if (temp_ue <= 0 || temp_ue > MAX_UE) {
            printf("Invalid UE count. Use 1-%u\n", MAX_UE);
            return -1;
        }
        NUM_UE = (uint16_t)temp_ue;
    }
    
    // Parse optional worker thread count
    if (argc > 2) {
        int32_t temp_threads = atoi(argv[2]);
        if (temp_threads > 0 && temp_threads <= MAX_WORKER_THREADS) {
            num_worker_threads = (uint16_t)temp_threads;
        } else {
            printf("Invalid thread count. Using default: %u (max: %u)\n", 
                   num_worker_threads, MAX_WORKER_THREADS);
        }
    }
    
    generate_ue_config(NUM_UE);
    print_ue_info();
    signal(SIGINT, signal_handler);
    init_upf_enforcement();
    
    // Create UDP socket
    int32_t sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) { perror("Socket failed"); cleanup_ue_config(); return -1; }
    
    // Bind to server address
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);
    server_addr.sin_addr.s_addr = INADDR_ANY;
    
    if (bind(sockfd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("Bind failed"); close(sockfd); cleanup_ue_config(); return -1;
    }
    
    printf("UPF listening on %s:%d for %u UEs\n", SERVER_IP, SERVER_PORT, NUM_UE);
    printf("Using %u worker threads for packet processing\n", num_worker_threads);
    print_separator();
    
    // Initialize and start worker threads
    init_worker_threads(sockfd);
    
    // Main thread handles statistics display
    double last_display = get_current_time();
    
    while (running) {
        sleep(1);  // Main thread just waits and displays stats
        
        // Display stats every 3 seconds
        if (get_current_time() - last_display >= 3.0) {
            display_srtcm_enforcement_stats();
            last_display = get_current_time();
        }
    }
    
    // Cleanup
    cleanup_worker_threads();
    close(sockfd);
    
    printf("\n=== FINAL RESULTS ===\n");
    display_srtcm_enforcement_stats();
    
    if (upf_stats) free(upf_stats);
    cleanup_ue_config();
    return 0;
}
