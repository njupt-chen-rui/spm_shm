/**
 * @file spm_xp_consumer.c
 * @brief Cross-platform consumer program
 */

#include "spm_xp_shm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>

#if defined(SPM_XP_WINDOWS) || defined(SPM_XP_CYGWIN) || defined(SPM_XP_MINGW)
    #include <windows.h>
    #define sleep_ms(x) Sleep(x)
    #define getpid() GetCurrentProcessId()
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
    printf("Cross-Platform Consumer Starting\n");
    printf("Platform: %s\n", platform);
    printf("Process ID: %d\n", getpid());
    printf("====================================\n\n");
    
    /* Parse command line arguments */
    const char* channel_name = "spm_xp_channel";
    int poll_interval = 100; /* 100ms */
    int max_messages = 0; /* 0 = infinite */
    bool verbose = false;
    
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--channel") == 0 && i + 1 < argc) {
            channel_name = argv[++i];
        } else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
            poll_interval = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--count") == 0 && i + 1 < argc) {
            max_messages = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose = true;
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: %s [options]\n", argv[0]);
            printf("Options:\n");
            printf("  --channel NAME    Channel name (default: spm_xp_channel)\n");
            printf("  --interval MS     Poll interval in ms (default: 100)\n");
            printf("  --count N         Max messages to receive (default: infinite)\n");
            printf("  --verbose         Show detailed information\n");
            printf("  --help            Show this help\n");
            return 0;
        }
    }
    
    printf("Configuration:\n");
    printf("  Channel: %s\n", channel_name);
    printf("  Poll interval: %d ms\n", poll_interval);
    printf("  Max messages: %s\n", max_messages == 0 ? "infinite" : "limited");
    printf("  Verbose: %s\n", verbose ? "yes" : "no");
    printf("\n");
    
    /* Open shared memory */
    printf("Attempting to connect to shared memory...\n");
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    /* Retry loop for opening shared memory */
    int retry_count = 0;
    const int max_retries = 30; /* 30 seconds */
    
    while (retry_count < max_retries) {
        err = spm_xp_shm_open(&shm, channel_name, false);
        if (err == SPM_XP_SUCCESS) {
            break;
        }
        
        if (retry_count == 0) {
            printf("Waiting for producer to create shared memory");
        }
        printf(".");
        fflush(stdout);
        
        sleep_ms(1000);
        retry_count++;
    }
    printf("\n");
    
    if (err != SPM_XP_SUCCESS) {
        fprintf(stderr, "Failed to open shared memory after %d attempts: %s\n", 
                retry_count, spm_xp_error_string(err));
        return 1;
    }
    
    printf("Connected to shared memory successfully\n");
    
    /* Get header for information */
    spm_xp_shm_header_t* header = spm_xp_shm_get_header(shm);
    if (header) {
        printf("Memory info:\n");
        printf("  Total size: %llu bytes\n", (unsigned long long)header->total_size);
        printf("  Data size: %llu bytes\n", (unsigned long long)header->data_size);
        printf("  Active consumers: %u\n", header->active_consumers);
        
        /* Calculate consumer ID (for display) */
        uint32_t my_consumer_id = header->active_consumers;
        printf("  My consumer ID: %u\n", my_consumer_id);
    }
    printf("\nReceiving messages...\n\n");
    
    /* Message receiving loop */
    char* message_buffer = malloc(65536); /* 64KB buffer */
    if (!message_buffer) {
        fprintf(stderr, "Failed to allocate message buffer\n");
        spm_xp_shm_close(shm);
        return 1;
    }
    
    int message_count = 0;
    int error_count = 0;
    int timeout_count = 0;
    time_t start_time = time(NULL);
    time_t last_message_time = start_time;
    
    while (running && (max_messages == 0 || message_count < max_messages)) {
        /* Try to read a message */
        size_t buffer_size = 65536;
        uint32_t message_type = 0;
        
        err = spm_xp_shm_read(shm, &message_type, message_buffer, 
                         &buffer_size, poll_interval);
        
        if (err == SPM_XP_SUCCESS) {
            /* Successfully received a message */
            time_t current_time = time(NULL);
            last_message_time = current_time;
            message_count++;
            
            /* Calculate and display checksum for debugging */
            uint32_t checksum = spm_xp_crc32(message_buffer, buffer_size);
            
            if (verbose) {
                printf("[%d] Type=%u, Size=%zu, Checksum=0x%08x: %s\n",
                       message_count, message_type, buffer_size, checksum, message_buffer);
            } else {
                /* Display message type along with the message content */
                const char* type_str;
                switch (message_type) {
                    case 1:
                        type_str = "Text";
                        break;
                    case 2:
                        type_str = "Binary";
                        break;
                    case 3:
                        type_str = "Command";
                        break;
                    default:
                        type_str = "Unknown";
                        break;
                }
                printf("Received [%s]: %s\n", type_str, message_buffer);
                printf("  Message length: %zu bytes\n", buffer_size);
                printf("  Message checksum: 0x%08x\n", checksum);
            }
            
            /* Display statistics periodically */
            if (message_count % 10 == 0) {
                uint64_t messages_written = 0, messages_read = 0;
                uint32_t buffer_usage = 0, active_consumers = 0;
                
                spm_xp_shm_get_stats(shm, &messages_written, &messages_read, 
                               &buffer_usage, &active_consumers);
                
                time_t elapsed = current_time - start_time;
                double rate = elapsed > 0 ? (double)message_count / elapsed : 0;
                
                printf("\n--- Statistics ---\n");
                printf("Messages received: %d (%.2f msg/sec)\n", message_count, rate);
                printf("Total written: %llu\n", (unsigned long long)messages_written);
                printf("Total read: %llu\n", (unsigned long long)messages_read);
                printf("Buffer usage: %u%%\n", buffer_usage);
                printf("Active consumers: %u\n", active_consumers);
                printf("Errors: %d, Timeouts: %d\n", error_count, timeout_count);
                printf("------------------\n\n");
            }
        } else if (err == SPM_XP_ERROR_TIMEOUT || err == SPM_XP_ERROR_NO_DATA) {
            /* No data available */
            timeout_count++;
            
            /* Check if producer might have stopped */
            time_t current_time = time(NULL);
            if (current_time - last_message_time > 10) {
                printf("No messages received for 10 seconds, checking if producer is still active...\n");
                
                /* Check if there are any writes happening */
                uint64_t messages_written = 0;
                spm_xp_shm_get_stats(shm, &messages_written, NULL, NULL, NULL);
                
                static uint64_t last_written = 0;
                if (messages_written == last_written && last_written > 0) {
                    printf("Producer appears to have stopped (no new messages)\n");
                    if (message_count > 0) {
                        break; /* Exit if we've received at least one message */
                    }
                }
                last_written = messages_written;
                last_message_time = current_time; /* Reset timer */
            }
        } else {
            /* Error occurred */
            error_count++;
            fprintf(stderr, "Read error: %s\n", spm_xp_error_string(err));
            
            if (error_count > 10) {
                fprintf(stderr, "Too many errors, exiting\n");
                break;
            }
        }
        
        /* Small delay if needed */
        if (poll_interval > 0) {
            sleep_ms(poll_interval);
        }
    }
    
    /* Final statistics */
    printf("\n====================================\n");
    printf("Consumer Shutting Down\n");
    printf("====================================\n");
    
    time_t elapsed = time(NULL) - start_time;
    printf("Total messages received: %d\n", message_count);
    printf("Total errors: %d\n", error_count);
    printf("Total timeouts: %d\n", timeout_count);
    printf("Total time: %ld seconds\n", (long)elapsed);
    if (elapsed > 0 && message_count > 0) {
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
    
    /* Clean up */
    free(message_buffer);
    spm_xp_shm_close(shm);
    
    printf("Consumer exited successfully\n");
    return 0;
}