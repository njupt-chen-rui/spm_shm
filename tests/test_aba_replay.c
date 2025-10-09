/*
 * tests/test_aba_replay.c
 *
 * High-contention test to try to exercise ABA on the shared L3 free-list.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif
/* Platform-yield macro used in worker loop */
#ifdef _WIN32
#define THREAD_YIELD() Sleep(0)
#else
#define THREAD_YIELD() sched_yield()
#endif
#include "include/spm_ip_shm.h"

#define SHM_NAME "spm_ip_test_aba_replay"
#define SHM_SIZE (16 * 1024 * 1024) /* 16MB */
#define NUM_THREADS 8
#define ITERS_PER_THREAD 20000
#define ALLOC_SIZE 64

typedef struct {
    spm_ip_shm_mgr_t* mgr;
    int id;
} worker_arg_t;

#ifndef _WIN32
static void* worker_thread(void* arg)
#else
static DWORD WINAPI worker_thread(LPVOID arg)
#endif
{
    worker_arg_t* a = (worker_arg_t*)arg;
    spm_ip_shm_mgr_t* mgr = a->mgr;
    void* addr = NULL;
    for (int i = 0; i < ITERS_PER_THREAD; ++i) {
        /* allocate then immediately deallocate to stress free-list reuse */
        if (spm_ip_shm_allocate(mgr, ALLOC_SIZE, &addr) != SPM_IP_SUCCESS || addr == NULL) {
            /* best-effort: on allocation failure, yield and retry */
            THREAD_YIELD();
#ifndef _WIN32
            continue;
#else
            continue;
#endif
        }
        /* Deallocate immediately to push back into free-lists */
        if (spm_ip_shm_deallocate(mgr, addr) != SPM_IP_SUCCESS) {
            /* ignore and continue */
        }
        addr = NULL;
        /* small pause every few iterations to allow other threads to run */
        if ((i & 0xFF) == 0) {
            THREAD_YIELD();
        }
    }
#ifndef _WIN32
    return NULL;
#else
    return 0;
#endif
}

int main(void)
{
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_error_t rc;

    /* Remove any pre-existing shm with same name by trying destroy (best-effort) */
    (void)spm_ip_destroy_shm(&mgr, SHM_NAME);

    /* Create shared memory region */
    rc = spm_ip_create_shm(&mgr, SHM_NAME, SHM_SIZE);
    if (rc != SPM_IP_SUCCESS || mgr == NULL) {
        fprintf(stderr, "test_aba_replay: spm_ip_create_shm failed rc=%d\n", rc);
        return 1;
    }

#ifdef _WIN32
    HANDLE threads[NUM_THREADS];
#else
    pthread_t threads[NUM_THREADS];
#endif
    worker_arg_t args[NUM_THREADS];
    for (int t = 0; t < NUM_THREADS; ++t) {
        args[t].mgr = mgr;
        args[t].id = t;
#ifdef _WIN32
        threads[t] = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)worker_thread, &args[t], 0, NULL);
        if (threads[t] == NULL) {
            fprintf(stderr, "test_aba_replay: CreateThread failed for t=%d\n", t);
            for (int j = 0; j < t; ++j) CloseHandle(threads[j]);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 2;
        }
#else
        if (pthread_create(&threads[t], NULL, worker_thread, &args[t]) != 0) {
            fprintf(stderr, "test_aba_replay: pthread_create failed for t=%d\n", t);
            /* join previously created and exit */
            for (int j = 0; j < t; ++j) pthread_join(threads[j], NULL);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 2;
        }
#endif
    }
    
#ifdef _WIN32
    WaitForMultipleObjects(NUM_THREADS, threads, TRUE, INFINITE);
    for (int t = 0; t < NUM_THREADS; ++t) CloseHandle(threads[t]);
#else
    for (int t = 0; t < NUM_THREADS; ++t) {
        pthread_join(threads[t], NULL);
    }
#endif

    /* After heavy allocate/deallocate, grab cache stats to inspect ABA counter */
    struct spm_ip_shm_cache_stats stats;
    memset(&stats, 0, sizeof(stats));
    if (spm_ip_shm_cache_get_stats(mgr, &stats) == SPM_IP_SUCCESS) {
        printf("=== ABA REPLAY STATS ===\n");
        printf("aba_detected: %llu\n", (unsigned long long)stats.aba_detected);
        printf("cas_success: %llu\n", (unsigned long long)stats.cas_success);
        printf("cas_fail: %llu\n", (unsigned long long)stats.cas_fail);
        printf("l3_hits: %llu l3_misses: %llu\n",
               (unsigned long long)stats.l3_hits, (unsigned long long)stats.l3_misses);
        printf("pool_push_count: %llu pool_pop_count: %llu\n",
               (unsigned long long)stats.pool_push_count, (unsigned long long)stats.pool_pop_count);
        printf("aba_detected (reported): %llu\n", (unsigned long long)stats.aba_detected);
    } else {
        fprintf(stderr, "test_aba_replay: spm_ip_shm_cache_get_stats failed\n");
    }

    /* Tear down */
    if (spm_ip_destroy_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "test_aba_replay: spm_ip_destroy_shm failed\n");
        return 3;
    }

    return 0;
}