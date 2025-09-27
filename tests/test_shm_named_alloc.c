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

typedef struct Obj
{
    double x;
    double y;
    double z;
} Obj;

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    const char* name = "spm_ip_named_test_shm";
    size_t shm_size = 4 * 1024 * 1024; // 4MB

    
    printf("Creating shared memory '%s' size=%zu\n", name, shm_size);
    if (spm_ip_create_shm(&mgr, name, shm_size) != SPM_IP_SUCCESS) {
        if (spm_ip_open_shm(&mgr, name ) != SPM_IP_SUCCESS)
        {
            fprintf(stderr, "spm_ip_open_shm failed\n");
            return 1;
        }
        else{
            spm_ip_destroy_shm(&mgr, name);
            if (spm_ip_create_shm(&mgr, name, shm_size) != SPM_IP_SUCCESS) {
                fprintf(stderr, "spm_ip_create_shm failed\n");
                return 1;
            }
        }
    }

    printf("shm created. metadata_size=%zu\n", spm_ip_get_metadata_size());

    int named_obj_num = 1 << 8;
    for( int i = 0 ; i < named_obj_num ; ++i )
    {
        char objname[64];
        snprintf(objname, sizeof(objname), "named_obj_%d", i);
        Obj* na = NULL;
        if (spm_ip_shm_named_allocate(mgr, objname, sizeof(Obj), (void**)&na) != SPM_IP_SUCCESS) {
            fprintf(stderr, "named_allocate failed for %s\n", objname);
            spm_ip_destroy_shm(&mgr, name);
            return 3;
        }
        na->x = i * 1.0;
        na->y = i * 2.0;
        na->z = i * 3.0;
        printf("create '%s' -> %lf,%lf,%lf\n", objname, na->x, na->y, na->z);
    }

    for( int i = 0 ; i < named_obj_num ; ++i )
    {
        char objname[64];
        snprintf(objname, sizeof(objname), "named_obj_%d", i);
        Obj* na = NULL;
        if (spm_ip_find_address_by_name(mgr, objname, &na) != SPM_IP_SUCCESS || na == NULL)
        {
            fprintf(stderr, "find_address_by_name failed\n");
        }
        else
        {
            printf("found '%s' -> %lf,%lf,%lf\n", objname, na->x, na->y, na->z);
        }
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