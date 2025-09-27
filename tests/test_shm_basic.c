/*
 * tests/test_shm_basic.c
 *
 * Simple cross-platform example/tests for spm_ip_shm API.
 *
 * This program exercises basic features:
 *  - create / destroy shared memory
 *  - allocate / deallocate
 *  - named allocate / find / named deallocate
 *  - create simple sync objects and basic ops (mutex/semaphore/condition)
 *
 * Note: This is a single-process smoke test. Multi-process concurrency and
 * recovery scenarios should be covered by additional tests.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "spm_ip_shm.h"

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    const char* name = "spm_ip_test_shm";
    size_t shm_size = 4 * 1024 * 1024; // 4MB

    printf("Creating shared memory '%s' size=%zu\n", name, shm_size);
    if (spm_ip_create_shm(&mgr, name, shm_size) != SPM_IP_SUCCESS) {
        fprintf(stderr, "spm_ip_create_shm failed\n");
        return 1;
    }

    printf("shm created. metadata_size=%zu\n", spm_ip_get_metadata_size());

    void* a1 = NULL;
    if (spm_ip_shm_allocate(mgr, 128, &a1) != SPM_IP_SUCCESS || a1 == NULL) {
        fprintf(stderr, "shm_allocate failed\n");
        spm_ip_destroy_shm(&mgr, name);
        return 2;
    }
    printf("allocated 128 bytes at %p\n", a1);

    void* na = NULL;
    if (spm_ip_shm_named_allocate(mgr, "named_obj", 256, &na) != SPM_IP_SUCCESS) {
        fprintf(stderr, "named_allocate failed\n");
        spm_ip_shm_deallocate(mgr, a1);
        spm_ip_destroy_shm(&mgr, name);
        return 3;
    }
    printf("named allocated 'named_obj' at %p\n", na);

    void* found = NULL;
    if (spm_ip_find_address_by_name(mgr, "named_obj", &found) != SPM_IP_SUCCESS || found == NULL) {
        fprintf(stderr, "find_address_by_name failed\n");
    } else {
        printf("found 'named_obj' -> %p\n", found);
    }

    // Mutex test: create, lock, unlock
    spm_ip_mutex_t* mutex = NULL;
    if (spm_ip_named_mutex_create(mgr, "test_mutex", &mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "named_mutex_create failed\n");
    } else {
        if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "mutex_lock failed\n");
        } else {
            printf("mutex locked\n");
            if (spm_ip_mutex_unlock(mutex) != SPM_IP_SUCCESS) {
                fprintf(stderr, "mutex_unlock failed\n");
            } else {
                printf("mutex unlocked\n");
            }
        }
    }

    // Semaphore test: create, post, try_wait (single-process smoke)
    spm_ip_semaphore_t* sem = NULL;
    if (spm_ip_named_semaphore_create(mgr, "test_sem", &sem, 1) != SPM_IP_SUCCESS) {
        fprintf(stderr, "named_semaphore_create failed\n");
    } else {
        bool success = false;
        if (spm_ip_semaphore_try_wait(sem, &success) != SPM_IP_SUCCESS) {
            fprintf(stderr, "semaphore_try_wait call failed\n");
        } else {
            printf("semaphore_try_wait returned success=%d\n", success ? 1 : 0);
        }

        printf("posting semaphore\n");
        if (spm_ip_semaphore_post(sem) != SPM_IP_SUCCESS) {
            fprintf(stderr, "semaphore_post failed\n");
        } else {
            printf("semaphore posted\n");
        }
    }

    // Condition variable: create and notify_all (don't block here)
    spm_ip_condition_t* cond = NULL;
    if (spm_ip_named_condition_create(mgr, "test_cond", &cond) != SPM_IP_SUCCESS) {
        fprintf(stderr, "named_condition_create failed\n");
    } else {
        if (spm_ip_condition_notify_all(cond) != SPM_IP_SUCCESS) {
            fprintf(stderr, "condition_notify_all failed\n");
        } else {
            printf("condition notify_all called\n");
        }
    }

    // Free allocations
    if (spm_ip_shm_named_deallocate(mgr, "named_obj") != SPM_IP_SUCCESS) {
        fprintf(stderr, "named_deallocate failed\n");
    } else {
        printf("named_obj deallocated\n");
    }

    if (spm_ip_shm_deallocate(mgr, a1) != SPM_IP_SUCCESS) {
        fprintf(stderr, "deallocate failed\n");
    } else {
        printf("a1 deallocated\n");
    }

    printf("free size: %zu\n", spm_ip_get_shm_free_size(mgr));

    // Cleanup
    if (spm_ip_destroy_shm(&mgr, name) != SPM_IP_SUCCESS) {
        fprintf(stderr, "destroy_shm failed\n");
        return 10;
    }

    printf("shared memory destroyed\n");
    return 0;
}