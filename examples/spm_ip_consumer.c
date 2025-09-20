/**
 * @file spm_ip_consumer.c
 * @brief Consumer example using spm_ip interface
 *
 * This program opens an spm_ip shared memory manager created by a producer
 * and reads messages placed into a named data buffer ("data"). It synchronizes
 * with the producer using a named mutex ("data_mutex") and a named semaphore
 * ("data_sem").
 *
 * The consumer first attempts to resolve the named allocation via
 * spm_ip_find_address_by_name(). Because the current spm_ip implementation
 * stores named allocation metadata in the manager (not in shared memory), the
 * lookup may fail across processes. In that case the consumer falls back to
 * computing the data address using an offset equal to sizeof(spm_xp_shm_header_t).
 *
 * Usage:
 *   spm_ip_consumer [--name NAME] [--interval MS] [--count N] [--verbose]
 */
#include "spm_ip_shm.h"
#include "spm_xp_shm.h" /* for sizeof(spm_xp_shm_header_t) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <inttypes.h>

#if defined(SPM_XP_WINDOWS) || defined(SPM_XP_CYGWIN) || defined(SPM_XP_MINGW)
    #include <windows.h>
    #define sleep_ms(x) Sleep(x)
    #define getpid() GetCurrentProcessId()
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
    int interval_ms = 100;
    int max_messages = 0; /* 0 = infinite */
    int verbose = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
            shm_name = argv[++i];
        } else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
            interval_ms = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--count") == 0 && i + 1 < argc) {
            max_messages = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose = 1;
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: %s [--name NAME] [--interval MS] [--count N] [--verbose]\n", argv[0]);
            return 0;
        }
    }

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    printf("spm_ip consumer starting\n");
    printf("  name: %s\n  interval: %d ms\n  max_messages: %d\n  verbose: %s\n\n",
           shm_name, interval_ms, max_messages, verbose ? "yes" : "no");

    /* Open shared memory manager (retry until producer creates it) */
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_error_t rc;
    int retries = 0;
    const int max_retries = 30;

    while (retries < max_retries) {
        rc = spm_ip_open_shm(&mgr, shm_name);
        if (rc == SPM_IP_SUCCESS && mgr) break;
        if (retries == 0) printf("Waiting for producer to create shared memory");
        printf(".");
        fflush(stdout);
        sleep_ms(1000);
        retries++;
    }
    printf("\n");

    if (rc != SPM_IP_SUCCESS || !mgr) {
        fprintf(stderr, "Failed to open spm_ip shared memory after %d attempts\n", retries);
        return 1;
    }

    /* Resolve data buffer address by name first, then fallback to offset */
    void* data_addr = NULL;
    rc = spm_ip_find_address_by_name(mgr, "data", &data_addr);
    if (rc == SPM_IP_SUCCESS && data_addr) {
        printf("Found named allocation \"data\" at address %p\n", data_addr);
    } else {
        /* Fallback: compute address from offset (after shared metadata in data area) */
        spm_ip_shm_offset_t offset = (spm_ip_shm_offset_t)spm_ip_get_metadata_size();
        rc = spm_ip_get_address_from_offset(mgr, offset, &data_addr);
        if (rc != SPM_IP_SUCCESS || !data_addr) {
            fprintf(stderr, "Failed to obtain data address (named lookup and offset fallback failed)\n");
            spm_ip_delete_shm_mgr(&mgr);
            return 1;
        }
        printf("Using fallback data address computed from metadata offset: %p\n", data_addr);
    }

    /* Compute data region size */
    size_t total = spm_ip_get_shm_size(mgr);
    size_t header_size = sizeof(spm_xp_shm_header_t);
    size_t data_region_size = (total > header_size) ? (total - header_size) : 0;
    if (data_region_size == 0) {
        fprintf(stderr, "No data region available in shared memory\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 1;
    }

    /* Open named mutex and semaphore */
    spm_ip_mutex_t* data_mutex = NULL;
    rc = spm_ip_named_mutex_find(mgr, "data_mutex", &data_mutex);
    if (rc != SPM_IP_SUCCESS || !data_mutex) {
        fprintf(stderr, "Failed to find named mutex \"data_mutex\"\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 1;
    }

    spm_ip_semaphore_t* data_sem = NULL;
    rc = spm_ip_named_semaphore_find(mgr, "data_sem", &data_sem);
    if (rc != SPM_IP_SUCCESS || !data_sem) {
        fprintf(stderr, "Failed to find named semaphore \"data_sem\"\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 1;
    }

    /* Message buffer for safe copying */
    size_t local_buf_size = data_region_size < 65536 ? data_region_size : 65536;
    char* local_buf = malloc(local_buf_size);
    if (!local_buf) {
        fprintf(stderr, "Failed to allocate local buffer\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 1;
    }

    printf("Consumer ready (pid=%d). Waiting for messages...\n", (int)getpid());

    int received = 0;
    while (running && (max_messages == 0 || received < max_messages)) {
        /* Wait for producer to post semaphore */
        rc = spm_ip_semaphore_wait(data_sem);
        if (rc != SPM_IP_SUCCESS) {
            /* treat as timeout/error; allow retry */
            if (!running) break;
            sleep_ms(interval_ms);
            continue;
        }

        /* Lock mutex and read data */
        if (spm_ip_mutex_lock(data_mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Failed to lock data mutex\n");
            break;
        }

        /* Copy as a safety measure (ensure NUL termination) */
        size_t copy_len = strnlen((const char*)data_addr, data_region_size);
        if (copy_len >= local_buf_size) copy_len = local_buf_size - 1;
        memcpy(local_buf, data_addr, copy_len);
        local_buf[copy_len] = '\0';

        if (spm_ip_mutex_unlock(data_mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Failed to unlock data mutex\n");
            break;
        }

        /* Print message */
        printf("Consumed: %s\n", local_buf);
        if (verbose) {
            printf("  raw_address=%p copy_len=%zu\n", data_addr, copy_len);
        }

        received++;
    }

    printf("Consumer shutting down, received %d messages\n", received);

    free(local_buf);
    /* Do not destroy the shared memory here; just free manager resources */
    if (spm_ip_delete_shm_mgr(&mgr) != SPM_IP_SUCCESS) {
        fprintf(stderr, "Warning: failed to delete shm manager\n");
    }

    return 0;
}