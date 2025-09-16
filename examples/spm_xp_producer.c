/**
 * @file spm_xp_producer.c
 * @brief Cross-platform producer program
 */

#include "spm_xp_shm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <inttypes.h>

#if defined(SPM_XP_WINDOWS) || defined(SPM_XP_CYGWIN) || defined(SPM_XP_MINGW)
    #include <windows.h>
    #define sleep_ms(x) Sleep(x)
#else
    #include <unistd.h>
    #define sleep_ms(x) usleep((x) * 1000)
#endif

static volatile int running = 1;

void signal_handler(int sig) {
    printf("\nReceived signal %d, shutting down...\n", sig);
    running = 0;
}

int main(int argc, char* argv[]) {
    /* Immediate debug output to see if we reach main */
    printf("DEBUG: main() function entered\n");
    fflush(stdout);
    
    /* Set up signal handling */
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    /* Platform detection */
    const char* platform;
    #if defined(SPM_XP_WINDOWS) 
        #if defined(SPM_XP_MINGW)
            platform = "MinGW_Windows";
        #elif defined(SPM_XP_CYGWIN)
            platform = "Cygwin_Windows";
        #else
            platform = "Windows";
        #endif
    #elif defined(SPM_XP_LINUX)
        #if defined(SPM_XP_MINGW)
            platform = "MinGW_Linux";
        #elif defined(SPM_XP_CYGWIN)
            platform = "Cygwin_Linux";
        #else
            platform = "Linux";
        #endif
    #elif defined(__APPLE__)
        platform = "macOS";
    #else
        platform = "Unknown";
    #endif
    
    printf("====================================\n");
    printf("Cross-Platform Producer Starting\n");
    printf("Platform: %s\n", platform);
    printf("====================================\n\n");
    
    /* Parse command line arguments */
    const char* channel_name = "spm_xp_channel";
    size_t buffer_size = 1024 * 1024; /* 1MB */
    int message_interval = 1000; /* 1 second */
    int max_messages = 0; /* 0 = infinite */
    
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--channel") == 0 && i + 1 < argc) {
            channel_name = argv[++i];
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            buffer_size = atol(argv[++i]);
        } else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
            message_interval = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--count") == 0 && i + 1 < argc) {
            max_messages = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: %s [options]\n", argv[0]);
            printf("Options:\n");
            printf("  --channel NAME    Channel name (default: spm_xp_channel)\n");
            printf("  --size BYTES      Buffer size in bytes (default: 1048576)\n");
            printf("  --interval MS     Message interval in ms (default: 1000)\n");
            printf("  --count N         Max messages to send (default: infinite)\n");
            printf("  --help            Show this help\n");
            return 0;
        }
    }
    
    printf("Configuration:\n");
    printf("  Channel: %s\n", channel_name);
    printf("  Buffer size: %zu bytes\n", buffer_size);
    printf("  Message interval: %d ms\n", message_interval);
    printf("  Max messages: %s\n", max_messages == 0 ? "infinite" : "limited");
    printf("\n");
    
    /* Create shared memory */
    printf("DEBUG: About to create shared memory...\n");
    printf("  channel_name: %s\n", channel_name);
    printf("  buffer_size: %zu\n", buffer_size);
    printf("  header_size: %zu\n", sizeof(spm_xp_shm_header_t));
    printf("  total_size_needed: %zu\n", buffer_size + sizeof(spm_xp_shm_header_t));
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err = spm_xp_shm_create(&shm, channel_name, buffer_size,
                                   SPM_XP_FLAG_ZERO_INIT);
    
    printf("DEBUG: spm_xp_shm_create returned: %d\n", err);
    printf("DEBUG: shm handle pointer: %p\n", (void*)shm);
    
    if (err != SPM_XP_SUCCESS) {
        fprintf(stderr, "Failed to create shared memory: %s\n",
                spm_xp_error_string(err));
        return 1;
    }
    
    printf("DEBUG: Shared memory created successfully, about to get header...\n");
    
    printf("Shared memory created successfully\n");
    
    /* Get header for statistics */
    spm_xp_shm_header_t* header = spm_xp_shm_get_header(shm);
    printf("DEBUG: header pointer = %p\n", (void*)header);
    
    /* Additional validation checks */
    void* shm_addr = spm_xp_shm_get_address(shm);
    size_t shm_size = spm_xp_shm_get_size(shm);
    printf("DEBUG: shared memory address = %p, size = %zu\n", shm_addr, shm_size);
    
    if (header && shm_addr) {
        /* Validate header is within shared memory bounds */
        uintptr_t header_start = (uintptr_t)header;
        uintptr_t shm_start = (uintptr_t)shm_addr;
        uintptr_t shm_end = shm_start + shm_size;
        
        printf("DEBUG: header_start = %p, shm_start = %p, shm_end = %p\n",
               (void*)header_start, (void*)shm_start, (void*)shm_end);
        
        if (header_start < shm_start || header_start + sizeof(spm_xp_shm_header_t) > shm_end) {
            printf("ERROR: Header is outside shared memory bounds!\n");
            printf("  Expected range: %p - %p\n", (void*)shm_start, (void*)shm_end);
            printf("  Header location: %p - %p\n",
                   (void*)header_start, (void*)(header_start + sizeof(spm_xp_shm_header_t)));
        } else {
            printf("Memory info:\n");
            printf("  Total size: %llu bytes\n", (unsigned long long)header->total_size);
            printf("  Data size: %llu bytes\n", (unsigned long long)header->data_size);
            printf("  Max consumers: %u\n", header->max_consumers);
        }
    } else {
        printf("ERROR: Failed to get shared memory header or address!\n");
    }
    printf("\nSending messages...\n\n");
    
    /* Message sending loop */
    char message_buffer[1024];
    int message_count = 0;
    time_t start_time = time(NULL);
    
    while (running && (max_messages == 0 || message_count < max_messages)) {
        /* Prepare message */
        time_t current_time = time(NULL);
        struct tm* tm_info = localtime(&current_time);
        char time_str[64];
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);
        
        snprintf(message_buffer, sizeof(message_buffer),
                 "[%s] Message #%d from %s producer at %s",
                 platform, message_count + 1, channel_name, time_str);

        /* Debug: print initial position information */
        if (header) {
            printf("Initial positions: write_pos=%" PRIu64 ", read_pos=%" PRIu64 ", data_size=%" PRIu64 "\n",
                   header->write_pos, header->read_pos, header->data_size);
        } else {
            printf("ERROR: Cannot print positions - header is NULL!\n");
        }

        /* Send message */
        size_t msg_len = strlen(message_buffer) + 1;
        printf("DEBUG: About to write message, length=%zu\n", msg_len);
        err = spm_xp_shm_write(shm, 1, message_buffer, msg_len, 5000);
        printf("DEBUG: Write result: %s\n", spm_xp_error_string(err));
        
        if (err == SPM_XP_SUCCESS) {
            /* Calculate and display checksum for debugging */
            uint32_t checksum = spm_xp_crc32(message_buffer, msg_len);
            printf("Sent: %s\n", message_buffer);
            printf("  Message length: %zu bytes\n", msg_len);
            printf("  Message checksum: 0x%08x\n", checksum);
            message_count++;
        } else if (err == SPM_XP_ERROR_TIMEOUT) {
            printf("Timeout waiting for space (buffer full)\n");
        } else if (err == SPM_XP_ERROR_BUFFER_FULL) {
            printf("Buffer full, waiting...\n");
            sleep_ms(100);
        } else {
            fprintf(stderr, "Write error: %s\n", spm_xp_error_string(err));
            break;
        }
        
        /* Display statistics periodically */
        if (message_count % 10 == 0 && message_count > 0) {
            uint64_t messages_written = 0, messages_read = 0;
            uint32_t buffer_usage = 0, active_consumers = 0;
            
            spm_xp_shm_get_stats(shm, &messages_written, &messages_read, 
                           &buffer_usage, &active_consumers);
            
            time_t elapsed = time(NULL) - start_time;
            double rate = elapsed > 0 ? (double)message_count / elapsed : 0;
            
            printf("\n--- Statistics ---\n");
            printf("Messages sent: %d (%.2f msg/sec)\n", message_count, rate);
            printf("Total written: %llu\n", (unsigned long long)messages_written);
            printf("Total read: %llu\n", (unsigned long long)messages_read);
            printf("Buffer usage: %u%%\n", buffer_usage);
            printf("Active consumers: %u\n", active_consumers);
            printf("------------------\n\n");
        }
        
        /* Wait before next message */
        sleep_ms(message_interval);
    }
    
    /* Final statistics */
    printf("\n====================================\n");
    printf("Producer Shutting Down\n");
    printf("====================================\n");
    
    time_t elapsed = time(NULL) - start_time;
    printf("Total messages sent: %d\n", message_count);
    printf("Total time: %ld seconds\n", (long)elapsed);
    if (elapsed > 0) {
        printf("Average rate: %.2f messages/second\n", 
               (double)message_count / elapsed);
    }
    
    if (header) {
        printf("\nFinal memory statistics:\n");
        printf("  Total writes: %llu\n", (unsigned long long)header->total_writes);
        printf("  Total reads: %llu\n", (unsigned long long)header->total_reads);
        printf("  Overflow count: %u\n", header->overflow_count);
        printf("  Error count: %u\n", header->error_count);
        printf("  Active consumers: %u\n", header->active_consumers);
    }
    
    /* Keep shared memory alive for a bit so consumers can finish */
    printf("\nKeeping shared memory alive for 5 seconds...\n");
    sleep_ms(5000);
    
    /* Clean up */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(channel_name);
    
    printf("Producer exited successfully\n");
    return 0;
}