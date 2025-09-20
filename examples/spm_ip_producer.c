/**
 * @file spm_ip_producer.c
 * @brief Producer example using spm_ip interface (named allocation)
 *
 * This program creates an spm_ip shared memory region and allocates a named
 * data buffer using spm_ip_shm_named_allocate(). Consumers can open the same
 * shared memory manager (spm_ip_open_shm) and use spm_ip_find_address_by_name()
 * to retrieve the data address (note: the current spm_ip implementation keeps
 * named allocation metadata in the manager, so cross-process lookup depends on
 * manager behavior; this example follows the requested API usage).
 *
 * Synchronization between producer and consumer is implemented with a named
 * mutex and a named semaphore provided by the spm_ip interface.
 *
 * Usage:
 *   spm_ip_producer [--name NAME] [--size BYTES] [--interval MS] [--count N]
 *
 */
#include "spm_ip_shm.h"
#include "spm_xp_shm.h" /* used only to get sizeof(spm_xp_shm_header_t) */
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

void handle_signal(int sig) {
    (void)sig;
    running = 0;
}

int main(int argc, char* argv[]) {
    const char* shm_name = "spm_ip_channel";
    size_t shm_size = 1024 * 1024; /* 1 MB by default */
    int interval_ms = 1000;
    int max_messages = 0; /* 0 = infinite */

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
            shm_name = argv[++i];
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            shm_size = (size_t)atol(argv[++i]);
        } else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
            interval_ms = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--count") == 0 && i + 1 < argc) {
            max_messages = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: %s [--name NAME] [--size BYTES] [--interval MS] [--count N]\n", argv[0]);
            return 0;
        }
    }

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    printf("spm_ip producer starting\n");
    printf("  name: %s\n  size: %zu\n  interval: %d ms\n  max_messages: %d\n\n",
           shm_name, shm_size, interval_ms, max_messages);

    /* Create shared memory manager */
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_error_t rc = spm_ip_create_shm(&mgr, shm_name, shm_size);
    if (rc != SPM_IP_SUCCESS || !mgr) {
        fprintf(stderr, "Failed to create spm_ip shared memory\n");
        return 1;
    }

    /* Create named mutex and semaphore for data sync */
    spm_ip_mutex_t* data_mutex = NULL;
    rc = spm_ip_named_mutex_create(mgr, "data_mutex", &data_mutex);
    if (rc != SPM_IP_SUCCESS || !data_mutex) {
        fprintf(stderr, "Failed to create named mutex\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 1;
    }

    spm_ip_semaphore_t* data_sem = NULL;
    rc = spm_ip_named_semaphore_create(mgr, "data_sem", &data_sem, 0);
    if (rc != SPM_IP_SUCCESS || !data_sem) {
        fprintf(stderr, "Failed to create named semaphore\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 1;
    }

    /* Determine a data region size inside the logical shared memory.
     * Subtract both the low-level xp-shm header and the spm_ip shared metadata
     * which resides at the start of the data area.
     */
    size_t total = spm_ip_get_shm_size(mgr);
    size_t header_size = sizeof(spm_xp_shm_header_t);
    size_t meta_size = spm_ip_get_metadata_size();
    if (total <= header_size + meta_size) {
        fprintf(stderr, "Shared memory too small for data region\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 1;
    }
    size_t data_region_size = total - header_size - meta_size;

    /* Allocate a named data buffer using spm_ip_shm_named_allocate */
    void* data_addr = NULL;
    rc = spm_ip_shm_named_allocate(mgr, "data", data_region_size, &data_addr);
    if (rc != SPM_IP_SUCCESS || !data_addr) {
        fprintf(stderr, "Failed to allocate named data buffer\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 1;
    }

    printf("Named data buffer allocated (name=\"data\") size=%zu bytes\n", data_region_size);

    int sent = 0;
    while (running && (max_messages == 0 || sent < max_messages)) {
        time_t now = time(NULL);
        char msg[512];
        struct tm* tm_info = localtime(&now);
        char ts[64];
        strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", tm_info);

        snprintf(msg, sizeof(msg), "[%s] Message #%d from %s (pid=%d)",
                 ts, sent + 1, shm_name,
                 (int)getpid());

        size_t msg_len = strlen(msg) + 1;
        if (msg_len > data_region_size) {
            fprintf(stderr, "Message too large for data region\n");
            break;
        }

        /* Write under mutex protection */
        if (spm_ip_mutex_lock(data_mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Failed to lock data mutex\n");
            break;
        }

        /* Single-slot copy */
        memcpy(data_addr, msg, msg_len);

        if (spm_ip_mutex_unlock(data_mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Failed to unlock data mutex\n");
            break;
        }

        /* Notify consumer that new data is available */
        if (spm_ip_semaphore_post(data_sem) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Failed to post semaphore\n");
            break;
        }

        printf("Produced: %s\n", msg);
        sent++;

        sleep_ms(interval_ms);
    }

    printf("Producer shutting down, sent %d messages\n", sent);

    /* Keep shared memory alive briefly to let consumers finish */
    sleep_ms(2000);

    /* Cleanup: deallocate named buffer and destroy shared memory */
    rc = spm_ip_shm_named_deallocate(mgr, "data");
    if (rc != SPM_IP_SUCCESS) {
        fprintf(stderr, "Warning: failed to deallocate named buffer\n");
    }

    if (spm_ip_destroy_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
        fprintf(stderr, "Warning: failed to destroy shared memory manager\n");
    }

    return 0;
}