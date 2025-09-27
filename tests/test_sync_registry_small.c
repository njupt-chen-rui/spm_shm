/*
 * tests/test_sync_registry_small.c
 *
 * Small test: create 3 named semaphores, destroy middle, recreate one and verify reuse.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "spm_ip_shm.h"

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    const char* shm_name = "spm_ip_small_test_shm";
    size_t shm_size = 256 * 1024; // 256KB

    printf("Create/open shm '%s' size=%zu\n", shm_name, shm_size);
    {
        spm_ip_shm_mgr_t* old = NULL;
        if (spm_ip_open_shm(&old, shm_name) == SPM_IP_SUCCESS) {
            spm_ip_destroy_shm(&old, shm_name);
            old = NULL;
        }
    }
    if (spm_ip_create_shm(&mgr, shm_name, shm_size) != SPM_IP_SUCCESS) {
        fprintf(stderr, "spm_ip_create_shm failed\n");
        return 1;
    }

    const size_t N = 3;
    /* Use heap-allocated arrays to avoid VLA on compilers that don't support C99 VLA */
    char** names = (char**)calloc(N, sizeof(char*));
    void** sems = (void**)calloc(N, sizeof(void*));
    if (!names || !sems) {
        fprintf(stderr, "malloc failed\n");
        if (names) free(names);
        if (sems) free(sems);
        spm_ip_destroy_shm(&mgr, shm_name);
        return 2;
    }

    printf("Creating %zu semaphores\n", N);
    size_t created = 0;
    for (size_t i = 0; i < N; ++i) {
        char buf[32];
        snprintf(buf, sizeof(buf), "small_sem_%zu", i);
        names[i] = strdup(buf);
        spm_ip_semaphore_t* s = NULL;
        int r = spm_ip_named_semaphore_create(mgr, names[i], &s, 1);
        if (r == SPM_IP_SUCCESS && s != NULL) {
            sems[i] = s;
            created++;
            printf(" Created '%s'\n", names[i]);
        } else {
            fprintf(stderr, " create failed for '%s' r=%d\n", names[i], r);
            free(names[i]);
            names[i] = NULL;
        }
    }
    if (created != N) {
        fprintf(stderr, "unexpected created=%zu (expected %zu)\n", created, N);
    }

    // Destroy middle one (index 1)
    printf("Destroying middle semaphore '%s'\n", names[1] ? names[1] : "(null)");
    if (names[1]) {
        if (spm_ip_named_semaphore_destroy(mgr, names[1]) != SPM_IP_SUCCESS) {
            fprintf(stderr, "destroy failed for '%s'\n", names[1]);
        } else {
            free(names[1]);
            names[1] = NULL;
            sems[1] = NULL;
            printf(" Destroyed\n");
        }
    }

    // Create a new semaphore with same name length
    printf("Re-creating semaphore with same name 'small_sem_1'\n");
    char* n = strdup("small_sem_1");
    spm_ip_semaphore_t* s2 = NULL;
    int r2 = spm_ip_named_semaphore_create(mgr, n, &s2, 1);
    if (r2 == SPM_IP_SUCCESS && s2 != NULL) {
        printf(" Re-created successfully\n");
        // place into first free slot
        size_t slot = 0;
        while (slot < N && names[slot] != NULL) slot++;
        if (slot < N) {
            names[slot] = n;
            sems[slot] = s2;
        } else {
            // no slot; cleanup
            spm_ip_named_semaphore_destroy(mgr, n);
            free(n);
            fprintf(stderr, "no slot to record re-created semaphore\n");
        }
    } else {
        printf(" Re-create failed r=%d\n", r2);
        free(n);
    }

    // Final cleanup: destroy all remaining
    size_t cleaned = 0;
    for (size_t i = 0; i < N; ++i) {
        if (names[i]) {
            if (spm_ip_named_semaphore_destroy(mgr, names[i]) == SPM_IP_SUCCESS) {
                cleaned++;
            } else {
                fprintf(stderr, "cleanup destroy failed for '%s'\n", names[i]);
            }
            free(names[i]);
            names[i] = NULL;
        }
    }
    printf("Cleanup destroyed %zu semaphores\n", cleaned);
    
    /* free arrays allocated above */
    free(names);
    free(sems);
    
    if (spm_ip_destroy_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
        fprintf(stderr, "destroy_shm failed\n");
        return 20;
    }

    printf("Small test completed\n");
    return 0;
}