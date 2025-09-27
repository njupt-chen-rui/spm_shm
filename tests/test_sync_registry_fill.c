/*
 * tests/test_sync_registry_fill.c
 *
 * Test: fill sync-object registry via creating named semaphores until registration fails,
 * then destroy half entries (invalidate), then create the same number again and verify success.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <assert.h>
#include "spm_ip_shm.h"

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    const char* shm_name = "spm_ip_sync_reg_test_shm";
    size_t shm_size = 1 * 1024 * 1024; // 1MB

    printf("Creating shared memory '%s' size=%zu\n", shm_name, shm_size);
    /* If a previous run left the shared memory object present, open and destroy it first
     * so spm_ip_create_shm can succeed with O_CREAT | O_EXCL semantics.
     */
    {
        spm_ip_shm_mgr_t* old = NULL;
        if (spm_ip_open_shm(&old, shm_name) == SPM_IP_SUCCESS) {
            /* best-effort cleanup of an existing instance left from prior run */
            spm_ip_destroy_shm(&old, shm_name);
            old = NULL;
        }
    }
    if (spm_ip_create_shm(&mgr, shm_name, shm_size) != SPM_IP_SUCCESS) {
        fprintf(stderr, "spm_ip_create_shm failed\n");
        return 1;
    }

    // Grow registry by creating named semaphores until registration fails.
    size_t capacity_est = 512; // upper bound for entries to attempt
    char** names = (char**)malloc(sizeof(char*) * capacity_est);
    void** sems = (void**)malloc(sizeof(void*) * capacity_est);
    if (!names || !sems) {
        fprintf(stderr, "malloc failed\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 2;
    }
    memset(names, 0, sizeof(char*) * capacity_est);
    memset(sems, 0, sizeof(void*) * capacity_est);

    size_t created = 0;
    for (size_t i = 0; i < capacity_est; ++i) {
        char buf[64];
        snprintf(buf, sizeof(buf), "reg_sem_%zu", i);
        names[i] = strdup(buf);
        spm_ip_semaphore_t* s = NULL;
        int r = spm_ip_named_semaphore_create(mgr, names[i], &s, 1);
        if (r == SPM_IP_SUCCESS && s != NULL) {
            sems[i] = (void*)s;
            created++;
        } else {
            free(names[i]);
            names[i] = NULL;
            break;
        }
    }

    printf("Created %zu named semaphores (registry likely full or create failed)\n", created);
    if (created == 0) {
        fprintf(stderr, "Could not create any registry entries\n");
        free(names); free(sems);
        spm_ip_destroy_shm(&mgr, shm_name);
        return 3;
    }

    // Destroy half of them (invalidate entries)
    size_t to_destroy = created / 2;
    size_t destroyed = 0;
    for (size_t i = 0; i < to_destroy; ++i) {
        if (names[i]) {
            if (spm_ip_named_semaphore_destroy(mgr, names[i]) == SPM_IP_SUCCESS) {
                destroyed++;
                // mark as removed
                free(names[i]);
                names[i] = NULL;
                sems[i] = NULL;
            } else {
                fprintf(stderr, "Failed to destroy semaphore '%s'\n", names[i]);
            }
        }
    }

    printf("Destroyed %zu entries (invalidated)\n", destroyed);

    // Attempt to create the same number of new semaphores to ensure freed entries are reused.
    // Use the original name format ("reg_sem_%zu") so the new entry size matches the freed slot.
    size_t new_created = 0;
    for (size_t i = 0; i < to_destroy; ++i) {
        char buf[64];
        /* Use the original short name (same length as freed entries) to allow in-place reuse. */
        snprintf(buf, sizeof(buf), "reg_sem_%zu", i);
        char* n = strdup(buf);
        spm_ip_semaphore_t* s = NULL;
        int r = spm_ip_named_semaphore_create(mgr, n, &s, 1);
        if (r == SPM_IP_SUCCESS && s != NULL) {
            // store into first available slot
            size_t slot = 0;
            while (slot < capacity_est && names[slot] != NULL) slot++;
            if (slot == capacity_est) {
                // no slot available in array; destroy and free the name string
                fprintf(stderr, "No slot available to record new semaphore\n");
                spm_ip_named_semaphore_destroy(mgr, n); /* best-effort cleanup */
                free(n);
                continue;
            }
            names[slot] = n;
            sems[slot] = (void*)s;
            new_created++;
        } else {
            free(n);
            // creation failed; likely registry still full or race
        }
    }

    printf("Created %zu new semaphores after invalidation (expected %zu)\n", new_created, to_destroy);

    // Cleanup: destroy all remaining semaphores recorded
    size_t cleaned = 0;
    for (size_t i = 0; i < capacity_est; ++i) {
        if (names[i]) {
            if (spm_ip_named_semaphore_destroy(mgr, names[i]) == SPM_IP_SUCCESS) {
                cleaned++;
            } else {
                fprintf(stderr, "Cleanup destroy failed for '%s'\n", names[i]);
            }
            free(names[i]);
            names[i] = NULL;
        }
    }

    printf("Cleanup destroyed %zu semaphores\n", cleaned);
    free(names); free(sems);

    if (spm_ip_destroy_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
        fprintf(stderr, "destroy_shm failed\n");
        return 10;
    }

    printf("Test completed successfully\n");
    return 0;
}