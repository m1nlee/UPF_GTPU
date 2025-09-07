#include "config.h"

/*
 * 5G gNodeB (gNB) Simulator
 * Multi-threaded UE traffic generator using GTP-U protocol
 * Features: Rate-controlled transmission, Per-UE threads, Real-time stats
 */

/* Global Variables */
uint16_t NUM_UE = 10;
ue_config_t* ue_config = NULL;

/* gNB-specific Globals */
volatile int running = 1;
ue_stats_t* gnb_stats = NULL;
pthread_mutex_t display_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Thread Parameters Structure */
typedef struct {
    uint16_t ue_index;
    int sockfd;
    struct sockaddr_in server_addr;
} thread_params_t;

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
    printf("%-4s %-10s %-8s\n", "UE", "TEID", "Data");
    printf("%-4s %-10s %-8s\n", "ID", "Tunnel", "Rate");
    print_separator();
    
    int show = (NUM_UE > 10) ? 10 : NUM_UE;
    for (int i = 0; i < show; i++) {
        printf("%-4d 0x%08X %-8d\n",
               ue_config[i].ue_id, 
               ue_config[i].teid,
               ue_config[i].data_rate_mbps);
    }
    if (NUM_UE > 10) printf("... and %d more\n", NUM_UE - 10);
    print_separator();
}

/* ========================================================================
 * gNB CORE FUNCTIONALITY
 * ======================================================================== */

/* Signal handler for graceful shutdown */
void signal_handler(int sig) {
    running = 0;
    printf("\nStopping gNB...\n");
}

/* Create minimal GTP-U header */
void create_gtpu_header(gtpu_header_t* header, uint32_t teid, uint16_t payload_len) {
    header->flags = 0x20;              // Version=1, PT=1, others=0
    header->message_type = 255;        // T-PDU
    header->length = htons(payload_len);
    header->teid = htonl(teid);
}

/* Generate realistic user data payload */
void create_user_data(char* buffer, uint16_t size, uint16_t ue_id, uint32_t seq) {
    snprintf(buffer, size, "UE%u_SEQ%u_", ue_id, seq);
    uint16_t prefix_len = strlen(buffer);
    
    // Fill remaining space with pattern
    for (uint16_t i = prefix_len; i < size - 1; i++) {
        buffer[i] = 'A' + ((i + seq + ue_id) % 26);
    }
    buffer[size - 1] = '\0';
}

/* Display gNB statistics for all UEs */
void display_all_gnb_stats(void) {
    pthread_mutex_lock(&display_mutex);
    
    double current_time = get_current_time();
    uint64_t total_packets = 0;
    double total_throughput = 0;
    
    printf("\n--- gNB Stats (%.1fs) - %u UEs ---\n", current_time - gnb_stats[0].start_time, NUM_UE);
    
    if (NUM_UE <= 10) {
        // Detailed view for small deployments
        printf("%-4s %-10s %-8s\n", "UE", "Sent", "Rate");
        print_separator();
        
        for (uint16_t i = 0; i < NUM_UE; i++) {
            // Read-only access to stats - minimal locking needed
            double elapsed = current_time - gnb_stats[i].start_time;
            double throughput_mbps = (gnb_stats[i].bytes_sent * 8.0) / (elapsed * 1024 * 1024);
            
            printf("%-4u %-10lu %-7.2f\n", 
                   gnb_stats[i].ue_id, gnb_stats[i].packets_sent, 
                   throughput_mbps);
            
            total_packets += gnb_stats[i].packets_sent;
            total_throughput += throughput_mbps;
        }
    } else {
        // Summary view for large deployments
        printf("Summary Mode - Showing first 5 UEs + totals\n");
        printf("%-4s %-10s %-8s\n", "UE", "Sent", "Rate");
        print_separator();
        
        for (uint16_t i = 0; i < 5; i++) {
            double elapsed = current_time - gnb_stats[i].start_time;
            double throughput_mbps = (gnb_stats[i].bytes_sent * 8.0) / (elapsed * 1024 * 1024);
            
            printf("%-4u %-10lu %-7.2f\n", 
                   gnb_stats[i].ue_id, gnb_stats[i].packets_sent, 
                   throughput_mbps);
        }
        printf("... and %u more UEs\n", NUM_UE - 5);
        
        // Calculate totals for all UEs
        for (uint16_t i = 0; i < NUM_UE; i++) {
            double elapsed = current_time - gnb_stats[i].start_time;
            double throughput_mbps = (gnb_stats[i].bytes_sent * 8.0) / (elapsed * 1024 * 1024);
            
            total_packets += gnb_stats[i].packets_sent;
            total_throughput += throughput_mbps;
        }
    }
    
    print_separator();
    printf("TOTAL: Sent=%lu, Rate=%.2f Mbps\n", total_packets, total_throughput);
    print_separator();
    pthread_mutex_unlock(&display_mutex);
}

/* Per-UE sender thread function */
void* ue_sender_thread(void* arg) {
    thread_params_t* params = (thread_params_t*)arg;
    uint16_t ue_index = params->ue_index;
    ue_config_t* ue = &ue_config[ue_index];
    ue_stats_t* stats = &gnb_stats[ue_index];
    
    // Initialize UE statistics
    stats->ue_id = ue->ue_id;
    stats->start_time = get_current_time();
    stats->last_display_time = stats->start_time;
    memset(&stats->packets_sent, 0, sizeof(uint64_t) * 6);
    pthread_mutex_init(&stats->mutex, NULL);
    
    // Calculate transmission parameters
    uint16_t payload_size = PACKET_SIZE - sizeof(gtpu_header_t);
    double data_rate_bps = ue->data_rate_mbps * 1024.0 * 1024.0;  // Convert to bps
    double bytes_per_second = data_rate_bps / 8.0;                // Convert to bytes/sec
    double packets_per_second = bytes_per_second / PACKET_SIZE;    // Packets per second
    double send_interval_ns = 1000000000.0 / packets_per_second;  // Nanoseconds between sends
    
    // Structured packet buffer - no memcpy needed
    struct {
        gtpu_header_t header;
        char payload[PACKET_SIZE - sizeof(gtpu_header_t)];
    } packet;
    
    uint32_t sequence = 1;
    
    // Initialize precise timing
    struct timespec next_send_time;
    clock_gettime(CLOCK_MONOTONIC, &next_send_time);
    
    // Main transmission loop
    while (running) {
        // Create packet payload directly in structure
        create_user_data(packet.payload, payload_size, ue->ue_id, sequence);
        create_gtpu_header(&packet.header, ue->teid, payload_size);
        sequence++;
        
        // Send structured packet - no memcpy needed
        ssize_t sent = sendto(params->sockfd, &packet, PACKET_SIZE, 0,
                             (struct sockaddr*)&params->server_addr, 
                             sizeof(params->server_addr));
        
        if (sent > 0) {
            // Thread-local update - no mutex needed for local stats
            stats->packets_sent++;
            stats->bytes_sent += sent;
        }
        
        // Check simulation time limit
        if (get_current_time() - stats->start_time >= SIMULATION_TIME) break;
        
        // Precise rate control using nanosleep
        next_send_time.tv_nsec += (long)send_interval_ns;
        if (next_send_time.tv_nsec >= 1000000000L) {
            next_send_time.tv_sec += 1;
            next_send_time.tv_nsec -= 1000000000L;
        }
        
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next_send_time, NULL);
    }
    
    return NULL;
}

/* ========================================================================
 * MAIN FUNCTION
 * ======================================================================== */

int main(int argc, char* argv[]) {
    printf("=== gNodeB Multi-UE Client ===\n");
    
    // Parse command line arguments
    if (argc > 1) {
        int32_t temp_ue = atoi(argv[1]);
        if (temp_ue <= 0 || temp_ue > MAX_UE) {
            printf("Invalid UE count. Use 1-%u\n", MAX_UE);
            return -1;
        }
        NUM_UE = (uint16_t)temp_ue;
    }
    
    generate_ue_config(NUM_UE);
    print_ue_info();
    signal(SIGINT, signal_handler);
    srand(time(NULL));
    
    // Allocate statistics memory
    gnb_stats = malloc(sizeof(ue_stats_t) * NUM_UE);
    if (!gnb_stats) { 
        printf("Memory allocation failed\n"); 
        cleanup_ue_config(); 
        return -1; 
    }
    
    // Create UDP socket
    int32_t sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) { 
        perror("Socket failed"); 
        free(gnb_stats); 
        cleanup_ue_config(); 
        return -1; 
    }
    
    // Configure socket options
    int32_t buffer_size = SOCKET_BUFFER_SIZE, reuse = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_SNDBUF, &buffer_size, sizeof(buffer_size));
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    
    // Configure server address
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);
    server_addr.sin_addr.s_addr = inet_addr(SERVER_IP);
    
    // Allocate thread resources
    pthread_t* ue_threads = malloc(sizeof(pthread_t) * NUM_UE);
    thread_params_t* thread_params = malloc(sizeof(thread_params_t) * NUM_UE);
    
    if (!ue_threads || !thread_params) {
        printf("Thread allocation failed\n");
        free(gnb_stats); 
        cleanup_ue_config(); 
        return -1;
    }
    
    printf("Starting %u UE threads to %s:%d\n", NUM_UE, SERVER_IP, SERVER_PORT);
    print_separator();
    
    // Create UE sender threads
    for (uint16_t i = 0; i < NUM_UE; i++) {
        thread_params[i].ue_index = i;
        thread_params[i].sockfd = sockfd;
        thread_params[i].server_addr = server_addr;
        
        if (pthread_create(&ue_threads[i], NULL, ue_sender_thread, &thread_params[i]) != 0) {
            printf("Thread creation failed for UE %u\n", i+1);
        }
        usleep(10000);  // Small delay between thread creation
    }
    
    // Main monitoring loop
    double last_display = get_current_time();
    while (running) {
        sleep(1);
        
        // Display stats every 3 seconds
        if (get_current_time() - last_display >= 3.0) {
            display_all_gnb_stats();
            last_display = get_current_time();
        }
        
        // Check simulation time limit
        if (get_current_time() - gnb_stats[0].start_time >= SIMULATION_TIME) {
            running = 0;
        }
    }
    
    // Wait for all threads to complete
    for (uint16_t i = 0; i < NUM_UE; i++) {
        pthread_join(ue_threads[i], NULL);
    }
    
    close(sockfd);
    
    printf("\n=== FINAL RESULTS ===\n");
    display_all_gnb_stats();
    
    // Cleanup
    free(ue_threads); 
    free(thread_params); 
    free(gnb_stats);
    cleanup_ue_config();
    return 0;
}
