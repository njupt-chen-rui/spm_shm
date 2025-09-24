/**
 * @file spm_ip_shm.c
 * @brief Implementation of shared memory interface with named allocations
 */

#define SPM_XP_SHM_EXPORTS
#include "spm_ip_shm.h"
#include "spm_xp_shm.h"
#include "spm_xp_memory_manager.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>

/* Maximum number of named allocations */
#define SPM_IP_MAX_NAMED_ALLOCATIONS 64

/* Maximum number of generic allocation records tracked to prevent double-free */
#define SPM_IP_MAX_ALLOC_RECORDS 256

/* Structure to track named allocations (process-local legacy - kept for compatibility) */
typedef struct {
    char name[256];
    void* address;
    size_t size;
    bool in_use;
} spm_ip_named_allocation_t;

/* Structure to track anonymous/generic allocations created via spm_ip_shm_allocate */
typedef struct {
    void* address;
    size_t size;
    bool in_use;
    uint8_t in_shared; /* 1 if allocation is inside shared memory data area, 0 if process-local malloc */
} spm_ip_alloc_record_t;

/* Shared metadata stored at start of the shared memory region so multiple processes
 * can discover named allocations by name.
 *
 * NOTE: entries store offsets (spm_ip_shm_offset_t) relative to the shared memory base,
 * not process-local pointers.
 */
typedef struct {
    char name[256];
    spm_ip_shm_offset_t offset; /* offset from base address where allocation resides */
    size_t size;
    uint8_t in_use;
    uint8_t padding[7];
} spm_ip_shared_named_entry_t;

typedef struct {
    uint32_t magic; /* magic to detect initialization */
    uint32_t version;
    size_t total_size; /* duplicate of configured total_size for convenience */
    size_t used_size;  /* total bytes allocated for named allocations inside shared region */
    spm_ip_shared_named_entry_t named[SPM_IP_MAX_NAMED_ALLOCATIONS];
} spm_ip_shared_metadata_t;

/* Shared memory manager structure */
struct spm_ip_shm_mgr {
    spm_xp_shm_handle_t* shm_handle;
    spm_xp_memory_manager_t* mem_mgr;
    char shm_name[SPM_XP_MAX_NAME_LEN];
    size_t total_size;
    size_t used_size;
    spm_ip_named_allocation_t named_allocations[SPM_IP_MAX_NAMED_ALLOCATIONS];
    uint32_t named_allocation_count;

    /* Track generic allocations to prevent double free */
    spm_ip_alloc_record_t alloc_records[SPM_IP_MAX_ALLOC_RECORDS];
    uint32_t alloc_record_count;
    
    /* Synchronization */
    spm_xp_mutex_t* mutex;
};

/* Forward declarations */
static spm_ip_error_t spm_ip_init_shm_mgr(spm_ip_shm_mgr_t* mgr);
static spm_ip_error_t spm_ip_find_named_allocation(spm_ip_shm_mgr_t* mgr, const char* name, int* index);
static spm_ip_error_t spm_ip_add_named_allocation(spm_ip_shm_mgr_t* mgr, const char* name, void* address, size_t size);
static spm_ip_error_t spm_ip_remove_named_allocation(spm_ip_shm_mgr_t* mgr, const char* name);

/* Helper to get pointer to shared metadata stored at the start of the shared memory.
 * Returns NULL if shared memory base or size cannot be retrieved.
 */
static spm_ip_shared_metadata_t* spm_ip_get_shared_metadata(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->shm_handle) return NULL;
    /* Use the shared memory data area (not the base which contains the low-level header) */
    size_t data_size = 0;
    void* data_area = spm_xp_shm_get_ptr(mgr->shm_handle, &data_size);
    if (!data_area) return NULL;
    return (spm_ip_shared_metadata_t*)data_area;
}

/* Implementation of shared memory management functions */

SPM_IP_API spm_ip_error_t spm_ip_create_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name, size_t size) {
    if (!shm_mgr || !name || size == 0) {
        return SPM_IP_FAILED;
    }
    
    /* Allocate manager structure */
    *shm_mgr = calloc(1, sizeof(struct spm_ip_shm_mgr));
    if (!*shm_mgr) {
        return SPM_IP_FAILED;
    }
    /* Error/result variable used across this function */
    spm_xp_error_t err;
    
    /* Ensure the data area is large enough to hold the shared metadata header.
     * The metadata lives at the start of the data area and has a fixed size
     * based on spm_ip_shared_metadata_t. If the requested 'size' is smaller
     * than that, increase it so we don't later overwrite mapped memory.
     */
    {
        size_t required_meta = sizeof(spm_ip_shared_metadata_t);
        size_t adjusted_size = (size < required_meta) ? required_meta : size;

        /* Create shared memory. If an object already exists from a previous run,
         * attempt to unlink it and retry once. This helps CI/dev environments
         * where leftover /dev/shm objects cause CREATE_NEW to fail.
         */
        spm_xp_error_t err;
        err = spm_xp_shm_create(&(*shm_mgr)->shm_handle, name, adjusted_size, SPM_XP_FLAG_CREATE_NEW);
        if (err == SPM_XP_ERROR_ALREADY_EXISTS) {
            printf("DEBUG IP: Shared memory '%s' already exists; attempting unlink and retry\n", name);
            fflush(stdout);
            spm_xp_shm_unlink(name);
            /* Retry create once */
            err = spm_xp_shm_create(&(*shm_mgr)->shm_handle, name, adjusted_size, SPM_XP_FLAG_CREATE_NEW);
        }
        if (err != SPM_XP_SUCCESS) {
            free(*shm_mgr);
            *shm_mgr = NULL;
            return SPM_IP_FAILED;
        }

        /* Initialize manager */
        (*shm_mgr)->total_size = adjusted_size;
        (*shm_mgr)->used_size = 0;
        /* store the shared memory name for building sync object names */
        strncpy((*shm_mgr)->shm_name, name, sizeof((*shm_mgr)->shm_name) - 1);
        (*shm_mgr)->shm_name[sizeof((*shm_mgr)->shm_name) - 1] = '\0';
    }
    
    spm_ip_init_shm_mgr(*shm_mgr);

    /* Initialize shared metadata inside the shared memory so other processes can see named allocations.
     * We place the metadata at the start of the shared memory region.
     *
     * IMPORTANT: validate that the data area is large enough to hold the metadata structure.
     * If it's not, fail safely to avoid writing past the mapped region (which would cause
     * a segmentation fault).
     */
    {
        size_t data_area_size = 0;
        uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr((*shm_mgr)->shm_handle, &data_area_size);
        if (!data_area) {
            /* Unable to get data area - clean up and fail */
            spm_xp_shm_close((*shm_mgr)->shm_handle);
            free(*shm_mgr);
            *shm_mgr = NULL;
            return SPM_IP_FAILED;
        }

        if (data_area_size < sizeof(spm_ip_shared_metadata_t)) {
            /* Data area too small to hold metadata - fail safely */
            printf("ERROR IP: Shared memory data area (%zu bytes) is too small for metadata (%zu bytes)\n",
                   data_area_size, sizeof(spm_ip_shared_metadata_t));
            spm_xp_shm_close((*shm_mgr)->shm_handle);
            free(*shm_mgr);
            *shm_mgr = NULL;
            return SPM_IP_FAILED;
        }

        spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;
        const uint32_t SHM_META_MAGIC = 0x53484D47;
        if (meta->magic != SHM_META_MAGIC) {
            /* fresh initialization */
            memset(meta, 0, sizeof(*meta));
            meta->magic = SHM_META_MAGIC;
            meta->version = 1;
            /* Mirror configured size (may have been adjusted to ensure metadata fits) */
            meta->total_size = (*shm_mgr)->total_size;
            meta->used_size = 0;
        }
        /* mirror used_size into manager */
        (*shm_mgr)->used_size = meta->used_size;
    }
    
    /* Create mutex for synchronization */
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "%s_mgr_mutex", name);
    err = spm_xp_mutex_create(&(*shm_mgr)->mutex, mutex_name, true);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_shm_close((*shm_mgr)->shm_handle);
        free(*shm_mgr);
        *shm_mgr = NULL;
        return SPM_IP_FAILED;
    }
    
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_open_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name) {
    if (!shm_mgr || !name) {
        return SPM_IP_FAILED;
    }
    
    /* Allocate manager structure */
    *shm_mgr = calloc(1, sizeof(struct spm_ip_shm_mgr));
    if (!*shm_mgr) {
        return SPM_IP_FAILED;
    }
    
    /* Open existing shared memory */
    spm_xp_error_t err = spm_xp_shm_open(&(*shm_mgr)->shm_handle, name, false);
    if (err != SPM_XP_SUCCESS) {
        free(*shm_mgr);
        *shm_mgr = NULL;
        return SPM_IP_FAILED;
    }
    
    /* Get shared memory size */
    (*shm_mgr)->total_size = spm_xp_shm_get_size((*shm_mgr)->shm_handle);
    /* store the shared memory name for building sync object names */
    strncpy((*shm_mgr)->shm_name, name, sizeof((*shm_mgr)->shm_name) - 1);
    (*shm_mgr)->shm_name[sizeof((*shm_mgr)->shm_name) - 1] = '\0';
    
    spm_ip_init_shm_mgr(*shm_mgr);

    /* Map and validate shared metadata stored in the shared memory */
    {
        size_t data_area_size = 0;
        uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr((*shm_mgr)->shm_handle, &data_area_size);
        if (!data_area) {
            spm_xp_shm_close((*shm_mgr)->shm_handle);
            free(*shm_mgr);
            *shm_mgr = NULL;
            return SPM_IP_FAILED;
        }

        if (data_area_size < sizeof(spm_ip_shared_metadata_t)) {
            printf("ERROR IP: Shared memory data area (%zu bytes) is too small for metadata (%zu bytes)\n",
                   data_area_size, sizeof(spm_ip_shared_metadata_t));
            spm_xp_shm_close((*shm_mgr)->shm_handle);
            free(*shm_mgr);
            *shm_mgr = NULL;
            return SPM_IP_FAILED;
        }

        spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;
        const uint32_t SHM_META_MAGIC = 0x53484D47;
        if (meta->magic != SHM_META_MAGIC) {
            /* If metadata is missing or corrupt, initialize it conservatively */
            memset(meta, 0, sizeof(*meta));
            meta->magic = SHM_META_MAGIC;
            meta->version = 1;
            meta->total_size = (*shm_mgr)->total_size;
            meta->used_size = 0;
        }
        /* mirror used_size into manager */
        (*shm_mgr)->used_size = meta->used_size;
    }
    
    /* Open mutex for synchronization */
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "%s_mgr_mutex", name);
    err = spm_xp_mutex_create(&(*shm_mgr)->mutex, mutex_name, false);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_shm_close((*shm_mgr)->shm_handle);
        free(*shm_mgr);
        *shm_mgr = NULL;
        return SPM_IP_FAILED;
    }
    
    return SPM_IP_SUCCESS;
}

/* 不删除共享内存，只释放管理器资源 */
SPM_IP_API spm_ip_error_t spm_ip_delete_shm_mgr(spm_ip_shm_mgr_t** shm_mgr) {
    if (!shm_mgr || !*shm_mgr) {
        return SPM_IP_FAILED;
    }
    
    /* Destroy mutex */
    if ((*shm_mgr)->mutex) {
        spm_xp_mutex_destroy((*shm_mgr)->mutex);
    }
    
    /* Close shared memory handle (but don't unlink the shared memory) */
    if ((*shm_mgr)->shm_handle) {
        spm_xp_shm_close((*shm_mgr)->shm_handle);
    }
    
    /* Free manager structure */
    free(*shm_mgr);
    *shm_mgr = NULL;
    
    return SPM_IP_SUCCESS;
}

/* 删除共享内存并释放管理器资源 */
SPM_IP_API spm_ip_error_t spm_ip_destroy_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name) {
    if (!shm_mgr || !*shm_mgr || !name) {
        return SPM_IP_FAILED;
    }
    
    /* Destroy mutex */
    if ((*shm_mgr)->mutex) {
        spm_xp_mutex_destroy((*shm_mgr)->mutex);
    }
    
    /* Close shared memory handle */
    if ((*shm_mgr)->shm_handle) {
        spm_xp_shm_close((*shm_mgr)->shm_handle);
    }
    
    /* Unlink shared memory */
    spm_xp_shm_unlink(name);
    
    /* Free manager structure */
    free(*shm_mgr);
    *shm_mgr = NULL;
    
    return SPM_IP_SUCCESS;
}

/* Implementation of shared memory information query functions */

SPM_IP_API size_t spm_ip_get_shm_size(spm_ip_shm_mgr_t* shm_mgr) {
    if (!shm_mgr) {
        return 0;
    }
    
    return shm_mgr->total_size;
}

SPM_IP_API size_t spm_ip_get_shm_free_size(spm_ip_shm_mgr_t* shm_mgr) {
    if (!shm_mgr) {
        return 0;
    }
    
    return shm_mgr->total_size - shm_mgr->used_size;
}

/* Implementation of named memory allocation functions */

SPM_IP_API spm_ip_error_t spm_ip_shm_named_allocate(spm_ip_shm_mgr_t* shm_mgr, const char* name, const size_t size, void** address) {
    if (!shm_mgr || !name || size == 0 || !address) {
        return SPM_IP_FAILED;
    }

    /* Lock mutex */
    spm_xp_error_t err = spm_xp_mutex_lock(shm_mgr->mutex, SPM_XP_DEFAULT_TIMEOUT);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }

    /* First, check manager-local named allocations to ensure name doesn't already exist */
    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        if (shm_mgr->named_allocations[i].in_use && strcmp(shm_mgr->named_allocations[i].name, name) == 0) {
            spm_xp_mutex_unlock(shm_mgr->mutex);
            return SPM_IP_FAILED; /* Name already exists in manager */
        }
    }

    /* Find free slot in manager */
    int free_index = -1;
    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        if (!shm_mgr->named_allocations[i].in_use) {
            free_index = i;
            break;
        }
    }
    if (free_index < 0) {
        spm_xp_mutex_unlock(shm_mgr->mutex);
        return SPM_IP_FAILED; /* No space to track named allocation */
    }

    /* Allocate process-local memory for named allocation */
    void* ptr = malloc(size);
    if (!ptr) {
        spm_xp_mutex_unlock(shm_mgr->mutex);
        return SPM_IP_FAILED;
    }
    memset(ptr, 0, size);

    /* Store record in manager */
    strncpy(shm_mgr->named_allocations[free_index].name, name, sizeof(shm_mgr->named_allocations[free_index].name) - 1);
    shm_mgr->named_allocations[free_index].name[sizeof(shm_mgr->named_allocations[free_index].name) - 1] = '\0';
    shm_mgr->named_allocations[free_index].address = ptr;
    shm_mgr->named_allocations[free_index].size = size;
    shm_mgr->named_allocations[free_index].in_use = true;
    shm_mgr->named_allocation_count++;

    /* Reflect usage in manager used_size so queries like get_shm_free_size behave sensibly */
    shm_mgr->used_size += size;

    *address = ptr;
    spm_xp_mutex_unlock(shm_mgr->mutex);
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_find_address_by_name(spm_ip_shm_mgr_t* shm_mgr, const char* name, void** address) {
    if (!shm_mgr || !name || !address) {
        return SPM_IP_FAILED;
    }

    spm_xp_error_t err = spm_xp_mutex_lock(shm_mgr->mutex, SPM_XP_DEFAULT_TIMEOUT);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }

    /* First, search manager-local named allocations */
    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        if (shm_mgr->named_allocations[i].in_use && strcmp(shm_mgr->named_allocations[i].name, name) == 0) {
            *address = shm_mgr->named_allocations[i].address;
            spm_xp_mutex_unlock(shm_mgr->mutex);
            return SPM_IP_SUCCESS;
        }
    }

    /* Fallback: check shared metadata in shared memory for backwards compatibility */
    size_t data_area_size = 0;
    uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(shm_mgr->shm_handle, &data_area_size);
    if (data_area) {
        spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;
        for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
            if (meta->named[i].in_use && strcmp(meta->named[i].name, name) == 0) {
                *address = (void*)(data_area + meta->named[i].offset);
                spm_xp_mutex_unlock(shm_mgr->mutex);
                return SPM_IP_SUCCESS;
            }
        }
    }

    spm_xp_mutex_unlock(shm_mgr->mutex);
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_named_deallocate(spm_ip_shm_mgr_t* shm_mgr, const char* name) {
    if (!shm_mgr || !name) {
        return SPM_IP_FAILED;
    }

    spm_xp_error_t err = spm_xp_mutex_lock(shm_mgr->mutex, SPM_XP_DEFAULT_TIMEOUT);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }

    /* First, try manager-local named allocations */
    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        if (shm_mgr->named_allocations[i].in_use && strcmp(shm_mgr->named_allocations[i].name, name) == 0) {
            void* ptr = shm_mgr->named_allocations[i].address;
            size_t freed = shm_mgr->named_allocations[i].size;
            /* free process-local memory */
            if (ptr) {
                memset(ptr, 0, freed);
                free(ptr);
            }
            /* clear manager record */
            shm_mgr->named_allocations[i].in_use = false;
            shm_mgr->named_allocations[i].address = NULL;
            shm_mgr->named_allocations[i].size = 0;
            shm_mgr->named_allocations[i].name[0] = '\0';
            if (shm_mgr->named_allocation_count > 0) shm_mgr->named_allocation_count--;
            if (shm_mgr->used_size >= freed) shm_mgr->used_size -= freed;
            else shm_mgr->used_size = 0;

            spm_xp_mutex_unlock(shm_mgr->mutex);
            return SPM_IP_SUCCESS;
        }
    }

    /* Fallback: remove from shared metadata if present (backwards compatibility) */
    size_t data_area_size = 0;
    uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(shm_mgr->shm_handle, &data_area_size);
    if (data_area) {
        spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;
        for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
            if (meta->named[i].in_use && strcmp(meta->named[i].name, name) == 0) {
                /* Optionally zero memory region to avoid leaving data */
                if (meta->named[i].size > 0) {
                    void* ptr = (void*)(data_area + meta->named[i].offset);
                    memset(ptr, 0, meta->named[i].size);
                }
                /* mark entry unused and update used_size */
                size_t freed = meta->named[i].size;
                meta->named[i].in_use = 0;
                meta->named[i].offset = 0;
                meta->named[i].size = 0;
                meta->named[i].name[0] = '\0';
                if (meta->used_size >= freed) meta->used_size -= freed;
                else meta->used_size = 0;

                /* mirror back to manager */
                shm_mgr->used_size = meta->used_size;
                spm_xp_mutex_unlock(shm_mgr->mutex);
                return SPM_IP_SUCCESS;
            }
        }
    }

    spm_xp_mutex_unlock(shm_mgr->mutex);
    return SPM_IP_FAILED;
}

/* Implementation of generic memory allocation functions */

SPM_IP_API spm_ip_error_t spm_ip_shm_allocate(spm_ip_shm_mgr_t* shm_mgr, const size_t size, void** address) {
    if (!shm_mgr || size == 0 || !address) {
        return SPM_IP_FAILED;
    }

    spm_xp_error_t err = spm_xp_mutex_lock(shm_mgr->mutex, SPM_XP_DEFAULT_TIMEOUT);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }

    /* Try to allocate inside the shared memory data area first (dynamic shared allocation)
     *
     * If there isn't space, attempt to expand the underlying shared memory region
     * via spm_xp_shm_expand() and retry the allocation.
     */
    size_t data_area_size = 0;
    uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(shm_mgr->shm_handle, &data_area_size);
    if (data_area) {
        spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;
        size_t meta_size = sizeof(spm_ip_shared_metadata_t);
        size_t required = meta_size + meta->used_size + size;

        /* Fast path: there's already enough space */
        if (data_area_size >= meta_size && required <= data_area_size) {
            /* allocate inside shared data area */
            spm_ip_shm_offset_t alloc_offset = (spm_ip_shm_offset_t)(meta_size + meta->used_size);
            void* ptr = (void*)(data_area + alloc_offset);
            memset(ptr, 0, size);

            /* update shared metadata used_size */
            meta->used_size += size;

            /* mirror used_size back to manager for compatibility */
            shm_mgr->used_size = meta->used_size;

            /* record alloc record (marked as in_shared) */
            bool rec_added = false;
            for (int i = 0; i < SPM_IP_MAX_ALLOC_RECORDS; i++) {
                if (!shm_mgr->alloc_records[i].in_use) {
                    shm_mgr->alloc_records[i].address = ptr;
                    shm_mgr->alloc_records[i].size = size;
                    shm_mgr->alloc_records[i].in_use = true;
                    shm_mgr->alloc_records[i].in_shared = 1;
                    shm_mgr->alloc_record_count++;
                    rec_added = true;
                    break;
                }
            }
            if (!rec_added) {
                /* No space to track allocation - rollback shared metadata change */
                if (meta->used_size >= size) meta->used_size -= size;
                shm_mgr->used_size = meta->used_size;
                spm_xp_mutex_unlock(shm_mgr->mutex);
                return SPM_IP_FAILED;
            }

            *address = ptr;
            spm_xp_mutex_unlock(shm_mgr->mutex);
            return SPM_IP_SUCCESS;
        }

        /* Not enough space - attempt to expand the shared memory region */
        {
            /* Compute a new target data size (grow exponentially until it fits) */
            size_t new_data_size = (data_area_size > 0) ? data_area_size : required;
            while (new_data_size < required) {
                /* avoid overflow */
                if (new_data_size > (SIZE_MAX / 2)) {
                    new_data_size = required;
                    break;
                }
                new_data_size = new_data_size * 2;
            }

            spm_xp_error_t xp_err = spm_xp_shm_expand(shm_mgr->shm_handle, new_data_size);
            if (xp_err == SPM_XP_SUCCESS) {
                /* refresh pointers/sizes after expansion */
                data_area = (uint8_t*)spm_xp_shm_get_ptr(shm_mgr->shm_handle, &data_area_size);
                if (data_area) {
                    meta = (spm_ip_shared_metadata_t*)data_area;
                    /* update manager visible total size */
                    shm_mgr->total_size = spm_xp_shm_get_size(shm_mgr->shm_handle);
                    required = meta_size + meta->used_size + size;
                    if (data_area_size >= meta_size && required <= data_area_size) {
                        /* allocate inside expanded shared data area */
                        spm_ip_shm_offset_t alloc_offset = (spm_ip_shm_offset_t)(meta_size + meta->used_size);
                        void* ptr = (void*)(data_area + alloc_offset);
                        memset(ptr, 0, size);

                        /* update shared metadata used_size */
                        meta->used_size += size;

                        /* mirror used_size back to manager for compatibility */
                        shm_mgr->used_size = meta->used_size;

                        /* record alloc record (marked as in_shared) */
                        bool rec_added = false;
                        for (int i = 0; i < SPM_IP_MAX_ALLOC_RECORDS; i++) {
                            if (!shm_mgr->alloc_records[i].in_use) {
                                shm_mgr->alloc_records[i].address = ptr;
                                shm_mgr->alloc_records[i].size = size;
                                shm_mgr->alloc_records[i].in_use = true;
                                shm_mgr->alloc_records[i].in_shared = 1;
                                shm_mgr->alloc_record_count++;
                                rec_added = true;
                                break;
                            }
                        }
                        if (!rec_added) {
                            /* No space to track allocation - rollback shared metadata change */
                            if (meta->used_size >= size) meta->used_size -= size;
                            shm_mgr->used_size = meta->used_size;
                            spm_xp_mutex_unlock(shm_mgr->mutex);
                            return SPM_IP_FAILED;
                        }

                        *address = ptr;
                        spm_xp_mutex_unlock(shm_mgr->mutex);
                        return SPM_IP_SUCCESS;
                    }
                }
            }
            /* If expand failed or still not enough space, fall through to fallback alloc */
        }
    }

    /* Fallback to process-local allocation (behaviour preserved) */
    if (shm_mgr->used_size + size > shm_mgr->total_size) {
        spm_xp_mutex_unlock(shm_mgr->mutex);
        return SPM_IP_FAILED;
    }

    void* ptr = malloc(size);
    if (!ptr) {
        spm_xp_mutex_unlock(shm_mgr->mutex);
        return SPM_IP_FAILED;
    }

    memset(ptr, 0, size);

    /* Record this allocation so we can validate deallocation and prevent double-free */
    bool rec_added = false;
    for (int i = 0; i < SPM_IP_MAX_ALLOC_RECORDS; i++) {
        if (!shm_mgr->alloc_records[i].in_use) {
            shm_mgr->alloc_records[i].address = ptr;
            shm_mgr->alloc_records[i].size = size;
            shm_mgr->alloc_records[i].in_use = true;
            shm_mgr->alloc_records[i].in_shared = 0;
            shm_mgr->alloc_record_count++;
            rec_added = true;
            break;
        }
    }
    if (!rec_added) {
        /* No space to track allocation - fail safely */
        free(ptr);
        spm_xp_mutex_unlock(shm_mgr->mutex);
        return SPM_IP_FAILED;
    }

    shm_mgr->used_size += size;
    *address = ptr;

    spm_xp_mutex_unlock(shm_mgr->mutex);
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_deallocate(spm_ip_shm_mgr_t* shm_mgr, void* address) {
    if (!shm_mgr || !address) {
        return SPM_IP_FAILED;
    }

    spm_xp_error_t err = spm_xp_mutex_lock(shm_mgr->mutex, SPM_XP_DEFAULT_TIMEOUT);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }

    /* Try to find as named allocation first (named allocations live in shared metadata) */
    {
        /* Check shared metadata entries */
        size_t data_area_size = 0;
        uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(shm_mgr->shm_handle, &data_area_size);
        if (data_area) {
            spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;
            for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
                if (meta->named[i].in_use) {
                    void* ptr = (void*)(data_area + meta->named[i].offset);
                    if (ptr == address) {
                        size_t freed = meta->named[i].size;
                        /* zero memory optionally */
                        if (freed > 0) {
                            memset(ptr, 0, freed);
                        }
                        /* mark entry unused and update used_size */
                        meta->named[i].in_use = 0;
                        meta->named[i].offset = 0;
                        meta->named[i].size = 0;
                        meta->named[i].name[0] = '\0';
                        if (meta->used_size >= freed) meta->used_size -= freed;
                        else meta->used_size = 0;
                        shm_mgr->used_size = meta->used_size;
                        spm_xp_mutex_unlock(shm_mgr->mutex);
                        return SPM_IP_SUCCESS;
                    }
                }
            }
        }
    }

    /* Try to find in generic allocation records */
    for (int i = 0; i < SPM_IP_MAX_ALLOC_RECORDS; i++) {
        if (shm_mgr->alloc_records[i].in_use && shm_mgr->alloc_records[i].address == address) {
            size_t alloc_size = shm_mgr->alloc_records[i].size;
            uint8_t in_shared = shm_mgr->alloc_records[i].in_shared;

            /* Remove tracking record */
            shm_mgr->alloc_records[i].in_use = false;
            shm_mgr->alloc_records[i].address = NULL;
            shm_mgr->alloc_records[i].size = 0;
            shm_mgr->alloc_records[i].in_shared = 0;
            if (shm_mgr->alloc_record_count > 0) shm_mgr->alloc_record_count--;

            if (in_shared) {
                /* Update shared metadata used_size (simple linear allocator bookkeeping) */
                size_t data_area_size = 0;
                uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(shm_mgr->shm_handle, &data_area_size);
                if (data_area) {
                    spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;
                    /* Optionally zero the memory region */
                    void* ptr = address;
                    if (alloc_size > 0) {
                        memset(ptr, 0, alloc_size);
                    }
                    if (meta->used_size >= alloc_size) meta->used_size -= alloc_size;
                    else meta->used_size = 0;
                    shm_mgr->used_size = meta->used_size;
                }
                /* Do not call free() for shared allocations */
            } else {
                /* process-local allocation */
                free(address);
                if (shm_mgr->used_size >= alloc_size) {
                    shm_mgr->used_size -= alloc_size;
                } else {
                    shm_mgr->used_size = 0;
                }
            }

            spm_xp_mutex_unlock(shm_mgr->mutex);
            return SPM_IP_SUCCESS;
        }
    }

    /* Address not found in any allocation records — do not free (prevent double-free) */
    spm_xp_mutex_unlock(shm_mgr->mutex);
    return SPM_IP_FAILED;
}

/* Implementation of address and offset conversion functions */

SPM_IP_API spm_ip_error_t spm_ip_get_address_from_offset(spm_ip_shm_mgr_t* shm_mgr, const spm_ip_shm_offset_t offset, void** address) {
    if (!shm_mgr || !address) {
        return SPM_IP_FAILED;
    }
    
    /* Use data area base for offsets (metadata and allocations live in data area) */
    size_t data_area_size = 0;
    uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(shm_mgr->shm_handle, &data_area_size);
    if (!data_area) {
        return SPM_IP_FAILED;
    }

    /* Offset must be within the data area */
    if ((size_t)offset >= data_area_size) {
        return SPM_IP_FAILED;
    }
    
    *address = (void*)(data_area + offset);
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_get_offset_from_address(spm_ip_shm_mgr_t* shm_mgr, const void* address, spm_ip_shm_offset_t* offset) {
    if (!shm_mgr || !address || !offset) {
        return SPM_IP_FAILED;
    }
    
    /* Use data area base for offsets (metadata and allocations live in data area) */
    size_t data_area_size = 0;
    uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(shm_mgr->shm_handle, &data_area_size);
    if (!data_area) {
        return SPM_IP_FAILED;
    }
    
    const uint8_t* base = (const uint8_t*)data_area;
    const uint8_t* addr = (const uint8_t*)address;
    if (addr < base) {
        return SPM_IP_FAILED;
    }
    size_t delta = (size_t)(addr - base);
    if (delta >= data_area_size) {
        return SPM_IP_FAILED;
    }

    *offset = (spm_ip_shm_offset_t)delta;
    return SPM_IP_SUCCESS;
}

/* Return the size (in bytes) of the shared metadata header placed at the
 * start of the shared memory data area. Callers may use this to compute
 * available data-region sizes and to form correct fallback offsets.
 */
SPM_IP_API size_t spm_ip_get_metadata_size(void) {
    return sizeof(spm_ip_shared_metadata_t);
}

/* Implementation of mutex functions */

SPM_IP_API spm_ip_error_t spm_ip_named_mutex_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex) {
    if (!shm_mgr || !name || !mutex) {
        return SPM_IP_FAILED;
    }
    
    char mutex_name[256];
    /* Build a namespace under the shm name if available */
    if (shm_mgr->shm_name[0]) {
        snprintf(mutex_name, sizeof(mutex_name), "%s_%s", shm_mgr->shm_name, name);
    } else {
        snprintf(mutex_name, sizeof(mutex_name), "%s", name);
    }
    
    spm_xp_mutex_t* xp_mutex = NULL;
    spm_xp_error_t err = spm_xp_mutex_create(&xp_mutex, mutex_name, true);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }
    
    *mutex = (spm_ip_mutex_t*)xp_mutex;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_named_mutex_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex) {
    if (!shm_mgr || !name || !mutex) {
        return SPM_IP_FAILED;
    }
    
    char mutex_name[256];
    if (shm_mgr->shm_name[0]) {
        snprintf(mutex_name, sizeof(mutex_name), "%s_%s", shm_mgr->shm_name, name);
    } else {
        snprintf(mutex_name, sizeof(mutex_name), "%s", name);
    }
    
    spm_xp_mutex_t* xp_mutex = NULL;
    spm_xp_error_t err = spm_xp_mutex_create(&xp_mutex, mutex_name, false);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }
    
    *mutex = (spm_ip_mutex_t*)xp_mutex;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_mutex_lock(spm_ip_mutex_t* mutex) {
    if (!mutex) return SPM_IP_FAILED;
    spm_xp_error_t err = spm_xp_mutex_lock((spm_xp_mutex_t*)mutex, SPM_XP_DEFAULT_TIMEOUT);
    return (err == SPM_XP_SUCCESS) ? SPM_IP_SUCCESS : SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_mutex_unlock(spm_ip_mutex_t* mutex) {
    if (!mutex) return SPM_IP_FAILED;
    spm_xp_error_t err = spm_xp_mutex_unlock((spm_xp_mutex_t*)mutex);
    return (err == SPM_XP_SUCCESS) ? SPM_IP_SUCCESS : SPM_IP_FAILED;
}

/* Implementation of semaphore functions */

SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore, int init_val) {
    if (!shm_mgr || !name || !semaphore) {
        return SPM_IP_FAILED;
    }
    
    char sem_name[256];
    if (shm_mgr->shm_name[0]) {
        snprintf(sem_name, sizeof(sem_name), "%s_%s", shm_mgr->shm_name, name);
    } else {
        snprintf(sem_name, sizeof(sem_name), "%s", name);
    }
    
    spm_xp_semaphore_t* xp_sem = NULL;
    /* Choose a reasonable max count */
    uint32_t max_count = (init_val > 0) ? (uint32_t)(init_val + 1024) : 1024;
    spm_xp_error_t err = spm_xp_semaphore_create(&xp_sem, sem_name, (uint32_t)init_val, max_count, true);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }
    
    *semaphore = (spm_ip_semaphore_t*)xp_sem;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore) {
    if (!shm_mgr || !name || !semaphore) {
        return SPM_IP_FAILED;
    }
    
    char sem_name[256];
    if (shm_mgr->shm_name[0]) {
        snprintf(sem_name, sizeof(sem_name), "%s_%s", shm_mgr->shm_name, name);
    } else {
        snprintf(sem_name, sizeof(sem_name), "%s", name);
    }
    
    spm_xp_semaphore_t* xp_sem = NULL;
    spm_xp_error_t err = spm_xp_semaphore_create(&xp_sem, sem_name, 0, 1024, false);
    if (err != SPM_XP_SUCCESS) {
        return SPM_IP_FAILED;
    }
    
    *semaphore = (spm_ip_semaphore_t*)xp_sem;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_post(spm_ip_semaphore_t* semaphore) {
    if (!semaphore) return SPM_IP_FAILED;
    spm_xp_error_t err = spm_xp_semaphore_post((spm_xp_semaphore_t*)semaphore);
    return (err == SPM_XP_SUCCESS) ? SPM_IP_SUCCESS : SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_wait(spm_ip_semaphore_t* semaphore) {
    if (!semaphore) return SPM_IP_FAILED;
    spm_xp_error_t err = spm_xp_semaphore_wait((spm_xp_semaphore_t*)semaphore, SPM_XP_DEFAULT_TIMEOUT);
    return (err == SPM_XP_SUCCESS) ? SPM_IP_SUCCESS : SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_try_wait(spm_ip_semaphore_t* semaphore, bool* success) {
    if (!semaphore || !success) return SPM_IP_FAILED;
    spm_xp_error_t err = spm_xp_semaphore_wait((spm_xp_semaphore_t*)semaphore, 0);
    if (err == SPM_XP_SUCCESS) {
        *success = true;
    } else {
        *success = false;
    }
    /* Return SPM_IP_SUCCESS to indicate the call succeeded; use *success to tell caller if wait succeeded */
    return SPM_IP_SUCCESS;
}

/* Implementation of condition variable functions */

SPM_IP_API spm_ip_error_t spm_ip_named_condition_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition) {
    if (!shm_mgr || !name || !condition) return SPM_IP_FAILED;
    char cond_name[256];
    if (shm_mgr->shm_name[0]) {
        snprintf(cond_name, sizeof(cond_name), "%s_%s", shm_mgr->shm_name, name);
    } else {
        snprintf(cond_name, sizeof(cond_name), "%s", name);
    }
    spm_xp_event_t* xp_cond = NULL;
    spm_xp_error_t err = spm_xp_event_create(&xp_cond, cond_name, false, false, true);
    if (err != SPM_XP_SUCCESS) return SPM_IP_FAILED;
    *condition = (spm_ip_condition_t*)xp_cond;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_named_condition_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition) {
    if (!shm_mgr || !name || !condition) return SPM_IP_FAILED;
    char cond_name[256];
    if (shm_mgr->shm_name[0]) {
        snprintf(cond_name, sizeof(cond_name), "%s_%s", shm_mgr->shm_name, name);
    } else {
        snprintf(cond_name, sizeof(cond_name), "%s", name);
    }
    spm_xp_event_t* xp_cond = NULL;
    spm_xp_error_t err = spm_xp_event_create(&xp_cond, cond_name, false, false, false);
    if (err != SPM_XP_SUCCESS) return SPM_IP_FAILED;
    *condition = (spm_ip_condition_t*)xp_cond;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_condition_notify_all(spm_ip_condition_t* condition) {
    if (!condition) return SPM_IP_FAILED;
    spm_xp_error_t err = spm_xp_event_set((spm_xp_event_t*)condition);
    return (err == SPM_XP_SUCCESS) ? SPM_IP_SUCCESS : SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_condition_wait(spm_ip_condition_t* condition, spm_ip_mutex_t* mutex) {
    if (!condition || !mutex) return SPM_IP_FAILED;
    spm_xp_error_t err = spm_xp_event_wait((spm_xp_event_t*)condition, SPM_XP_DEFAULT_TIMEOUT);
    return (err == SPM_XP_SUCCESS) ? SPM_IP_SUCCESS : SPM_IP_FAILED;
}

/* Helper functions */

static spm_ip_error_t spm_ip_init_shm_mgr(spm_ip_shm_mgr_t* mgr) {
    if (!mgr) return SPM_IP_FAILED;
    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        mgr->named_allocations[i].in_use = false;
        mgr->named_allocations[i].address = NULL;
        mgr->named_allocations[i].size = 0;
    }
    mgr->named_allocation_count = 0;

    for (int i = 0; i < SPM_IP_MAX_ALLOC_RECORDS; i++) {
        mgr->alloc_records[i].in_use = false;
        mgr->alloc_records[i].address = NULL;
        mgr->alloc_records[i].size = 0;
    }
    mgr->alloc_record_count = 0;

    return SPM_IP_SUCCESS;
}

static spm_ip_error_t spm_ip_find_named_allocation(spm_ip_shm_mgr_t* mgr, const char* name, int* index) {
    if (!mgr || !name || !index) return SPM_IP_FAILED;
    spm_ip_shared_metadata_t* meta = spm_ip_get_shared_metadata(mgr);
    if (!meta) return SPM_IP_FAILED;
    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        if (meta->named[i].in_use && strcmp(meta->named[i].name, name) == 0) {
            *index = i;
            return SPM_IP_SUCCESS;
        }
    }
    return SPM_IP_FAILED;
}

static spm_ip_error_t spm_ip_add_named_allocation(spm_ip_shm_mgr_t* mgr, const char* name, void* address, size_t size) {
    if (!mgr || !name || !address) return SPM_IP_FAILED;
    /* This helper is kept for backward compatibility but the preferred path is to
     * use the shared metadata region. We implement it by writing into shared metadata.
     */
    size_t data_area_size = 0;
    uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(mgr->shm_handle, &data_area_size);
    if (!data_area) return SPM_IP_FAILED;
    spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;

    /* ensure name doesn't already exist */
    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        if (meta->named[i].in_use && strcmp(meta->named[i].name, name) == 0) {
            return SPM_IP_FAILED;
        }
    }

    /* find free slot */
    size_t meta_size = sizeof(spm_ip_shared_metadata_t);
    spm_ip_shm_offset_t alloc_offset = (spm_ip_shm_offset_t)(meta_size + meta->used_size);
    /* Validate space */
    if (meta_size + meta->used_size + size > data_area_size) {
        return SPM_IP_FAILED;
    }

    bool added = false;
    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        if (!meta->named[i].in_use) {
            strncpy(meta->named[i].name, name, sizeof(meta->named[i].name) - 1);
            meta->named[i].name[sizeof(meta->named[i].name) - 1] = '\0';
            meta->named[i].offset = alloc_offset;
            meta->named[i].size = size;
            meta->named[i].in_use = 1;
            meta->used_size += size;
            added = true;
            break;
        }
    }

    if (!added) return SPM_IP_FAILED;
    /* mirror used_size is the caller's responsibility if needed */
    return SPM_IP_SUCCESS;
}

static spm_ip_error_t spm_ip_remove_named_allocation(spm_ip_shm_mgr_t* mgr, const char* name) {
    if (!mgr || !name) return SPM_IP_FAILED;
    size_t data_area_size = 0;
    uint8_t* data_area = (uint8_t*)spm_xp_shm_get_ptr(mgr->shm_handle, &data_area_size);
    if (!data_area) return SPM_IP_FAILED;
    spm_ip_shared_metadata_t* meta = (spm_ip_shared_metadata_t*)data_area;

    for (int i = 0; i < SPM_IP_MAX_NAMED_ALLOCATIONS; i++) {
        if (meta->named[i].in_use && strcmp(meta->named[i].name, name) == 0) {
            size_t freed = meta->named[i].size;
            meta->named[i].in_use = 0;
            meta->named[i].offset = 0;
            meta->named[i].size = 0;
            meta->named[i].name[0] = '\0';
            if (meta->used_size >= freed) meta->used_size -= freed;
            else meta->used_size = 0;
            return SPM_IP_SUCCESS;
        }
    }
    return SPM_IP_FAILED;
}

/* Allocation record helpers for generic allocations created via spm_ip_shm_allocate */
static spm_ip_error_t spm_ip_add_alloc_record(spm_ip_shm_mgr_t* mgr, void* address, size_t size, uint8_t in_shared) {
    if (!mgr || !address || size == 0) return SPM_IP_FAILED;
    for (int i = 0; i < SPM_IP_MAX_ALLOC_RECORDS; i++) {
        if (!mgr->alloc_records[i].in_use) {
            mgr->alloc_records[i].address = address;
            mgr->alloc_records[i].size = size;
            mgr->alloc_records[i].in_use = true;
            mgr->alloc_records[i].in_shared = in_shared ? 1 : 0;
            mgr->alloc_record_count++;
            return SPM_IP_SUCCESS;
        }
    }
    return SPM_IP_FAILED;
}

static spm_ip_error_t spm_ip_find_alloc_record(spm_ip_shm_mgr_t* mgr, void* address, int* index) {
    if (!mgr || !address || !index) return SPM_IP_FAILED;
    for (int i = 0; i < SPM_IP_MAX_ALLOC_RECORDS; i++) {
        if (mgr->alloc_records[i].in_use && mgr->alloc_records[i].address == address) {
            *index = i;
            return SPM_IP_SUCCESS;
        }
    }
    return SPM_IP_FAILED;
}

static spm_ip_error_t spm_ip_remove_alloc_record(spm_ip_shm_mgr_t* mgr, void* address) {
    if (!mgr || !address) return SPM_IP_FAILED;
    for (int i = 0; i < SPM_IP_MAX_ALLOC_RECORDS; i++) {
        if (mgr->alloc_records[i].in_use && mgr->alloc_records[i].address == address) {
            mgr->alloc_records[i].in_use = false;
            mgr->alloc_records[i].address = NULL;
            mgr->alloc_records[i].size = 0;
            if (mgr->alloc_record_count > 0) mgr->alloc_record_count--;
            return SPM_IP_SUCCESS;
        }
    }
    return SPM_IP_FAILED;
}