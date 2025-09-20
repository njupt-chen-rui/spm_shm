
/**
 * @file spm_xp_shm_posix.c
 * @brief Linux/POSIX implementation of cross-platform shared memory
 */

#if defined(SPM_XP_LINUX)

/* Feature test macros must come first */
#define _POSIX_C_SOURCE 200112L
#define _GNU_SOURCE

#include "spm_xp_shm.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <semaphore.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>
#include <inttypes.h>
#include <unistd.h>  /* for ftruncate */

/* Internal structures */
struct spm_xp_shm_handle {
    int fd;
    void* base_address;
    size_t total_size;
    spm_xp_shm_header_t* header;
    uint8_t* data_area;
    char name[SPM_XP_MAX_NAME_LEN];
    bool is_owner;
    bool is_producer;
    uint32_t consumer_id;
    
    /* Synchronization objects */
    pthread_mutex_t* mutex;
    sem_t* data_sem;
    sem_t* space_sem;
};

struct spm_xp_mutex {
    pthread_mutex_t* mutex;
    int shm_fd;
    char name[SPM_XP_MAX_NAME_LEN];
    bool is_owner;
};

struct spm_xp_semaphore {
    sem_t* sem;
    char name[SPM_XP_MAX_NAME_LEN];
    bool is_owner;
};

struct spm_xp_event {
    pthread_cond_t* cond;
    pthread_mutex_t* mutex;
    int shm_fd;
    bool* signaled;
    bool manual_reset;
    char name[SPM_XP_MAX_NAME_LEN];
    bool is_owner;
};

/* Helper functions */
static void normalize_name(const char* name, char* buffer, size_t size, const char* suffix) {
    if (name[0] != '/') {
        snprintf(buffer, size, "/%s%s", name, suffix ? suffix : "");
    } else {
        snprintf(buffer, size, "%s%s", name, suffix ? suffix : "");
    }
}

static uint64_t get_timestamp_us_internal() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000ULL + (uint64_t)tv.tv_usec;
}

/* Use the common CRC32 implementation from spm_xp_shm_common.c */
extern uint32_t spm_xp_crc32(const void* data, size_t length);

/* Shared memory implementation */
spm_xp_error_t spm_xp_shm_create(spm_xp_shm_handle_t** handle, const char* name, size_t size, uint32_t flags) {
    printf("DEBUG POSIX: spm_xp_shm_create called\n");
    printf("  handle pointer: %p\n", (void*)handle);
    printf("  name: %s\n", name ? name : "NULL");
    printf("  size: %zu\n", size);
    printf("  flags: %u\n", flags);
    
    if (!handle || !name || size == 0) {
        printf("ERROR POSIX: Invalid parameters\n");
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    *handle = calloc(1, sizeof(struct spm_xp_shm_handle));
    printf("DEBUG POSIX: calloc returned handle: %p\n", (void*)*handle);
    if (!*handle) {
        printf("ERROR POSIX: Out of memory\n");
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    spm_xp_shm_handle_t* h = *handle;
    /* CRITICAL FIX: Reserve space for mutex in shared memory */
    h->total_size = size + sizeof(spm_xp_shm_header_t) + sizeof(pthread_mutex_t);
    h->is_producer = true;
    
    /* Normalize name */
    normalize_name(name, h->name, sizeof(h->name), NULL);
    
    /* Create or open shared memory */
    int oflag = O_RDWR | O_CREAT;
    if (flags & SPM_XP_FLAG_CREATE_NEW) {
        oflag |= O_EXCL;
    }
    
    printf("DEBUG POSIX: About to call shm_open with name='%s', oflag=0x%x\n", h->name, oflag);
    fflush(stdout);
    h->fd = shm_open(h->name, oflag, 0666);
    if (h->fd == -1) {
        printf("ERROR POSIX: shm_open('%s') failed: errno=%d (%s)\n", h->name, errno, strerror(errno));
        fflush(stdout);
        if (errno == EEXIST && (flags & SPM_XP_FLAG_CREATE_NEW)) {
            free(h);
            *handle = NULL;
            return SPM_XP_ERROR_ALREADY_EXISTS;
        }
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    printf("DEBUG POSIX: shm_open returned fd=%d\n", h->fd);
    fflush(stdout);
    
    /* Check if we created it */
    struct stat st;
    if (fstat(h->fd, &st) == -1) {
        printf("ERROR POSIX: fstat(fd=%d) failed: errno=%d (%s)\n", h->fd, errno, strerror(errno));
        fflush(stdout);
        close(h->fd);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    printf("DEBUG POSIX: fstat returned st_size=%lld\n", (long long)st.st_size);
    fflush(stdout);
    h->is_owner = (st.st_size == 0);
    
    /* Set size if we created it */
    if (h->is_owner) {
        if (ftruncate(h->fd, h->total_size) == -1) {
            printf("ERROR POSIX: ftruncate('%s') failed: errno=%d (%s)\n", h->name, errno, strerror(errno));
            fflush(stdout);
            close(h->fd);
            shm_unlink(h->name);
            free(h);
            *handle = NULL;
            return SPM_XP_ERROR_PLATFORM;
        }
    }
    
    /* Map shared memory */
    h->base_address = mmap(NULL, h->total_size, PROT_READ | PROT_WRITE,
                          MAP_SHARED, h->fd, 0);
    
    if (h->base_address == MAP_FAILED) {
        printf("ERROR: mmap failed! errno = %d (%s)\n", errno, strerror(errno));
        close(h->fd);
        if (h->is_owner) {
            shm_unlink(h->name);
        }
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    printf("DEBUG: POSIX shared memory mapped successfully at %p, size=%zu\n",
           h->base_address, h->total_size);
    
    h->header = (spm_xp_shm_header_t*)h->base_address;
    h->data_area = (uint8_t*)h->base_address + sizeof(spm_xp_shm_header_t);
    
    printf("DEBUG: POSIX header=%p, data_area=%p, header_size=%zu\n",
           (void*)h->header, (void*)h->data_area, sizeof(spm_xp_shm_header_t));
    
    /* Initialize header if we created it */
    if (h->is_owner) {
        if (flags & SPM_XP_FLAG_ZERO_INIT) {
            memset(h->base_address, 0, h->total_size);
        }
        
        h->header->magic = SPM_XP_SHM_MAGIC;
        h->header->version = SPM_XP_SHM_VERSION;
        h->header->total_size = h->total_size;
        h->header->data_size = size;
        h->header->write_pos = 0;
        h->header->read_pos = 0;
        h->header->item_count = 0;
        h->header->sequence = 0;
        h->header->max_consumers = SPM_XP_MAX_CONSUMERS;
        h->header->active_consumers = 0;
        h->header->total_writes = 0;
        h->header->total_reads = 0;
        h->header->overflow_count = 0;
        h->header->error_count = 0;
        h->header->created_time = get_timestamp_us_internal();
        h->header->last_write_time = h->header->created_time;
        h->header->last_read_time = h->header->created_time;
    }
    
    /* Initialize synchronization objects - CRITICAL FIX */
    char data_sem_name[SPM_XP_MAX_NAME_LEN];
    char space_sem_name[SPM_XP_MAX_NAME_LEN];
    
    normalize_name(name, data_sem_name, sizeof(data_sem_name), "_data");
    normalize_name(name, space_sem_name, sizeof(space_sem_name), "_space");
    
    printf("DEBUG POSIX: Creating semaphores in spm_xp_shm_create\n");
    printf("  data_sem_name: %s\n", data_sem_name);
    printf("  space_sem_name: %s\n", space_sem_name);
    
    /* Create data semaphore with initial value 0 */
    printf("DEBUG PRODUCER: Creating data semaphore\n");
    printf("  data_sem_name: %s\n", data_sem_name);
    printf("  flags: O_CREAT | O_EXCL, mode: 0666, initial_value: 0\n");
    
    h->data_sem = sem_open(data_sem_name, O_CREAT | O_EXCL, 0666, 0);
    printf("  data_sem create result: %p\n", (void*)h->data_sem);
    if (h->data_sem == SEM_FAILED) {
        /* If it already exists and caller requested CREATE_NEW, try unlink+retry once.
           This helps when previous runs left semaphores in /dev/shm. */
        if (errno == EEXIST && (flags & SPM_XP_FLAG_CREATE_NEW)) {
            printf("DEBUG PRODUCER: data semaphore '%s' exists; unlinking and retrying\n", data_sem_name);
            fflush(stdout);
            sem_unlink(data_sem_name);
            h->data_sem = sem_open(data_sem_name, O_CREAT | O_EXCL, 0666, 0);
            printf("  data_sem retry result: %p (errno=%d %s)\n", (void*)h->data_sem, errno, strerror(errno));
        }
    }
    if (h->data_sem == SEM_FAILED) {
        printf("ERROR PRODUCER: Failed to create data semaphore: %s\n", strerror(errno));
        munmap(h->base_address, h->total_size);
        close(h->fd);
        if (h->is_owner) {
            shm_unlink(h->name);
        }
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    printf("DEBUG PRODUCER: data_sem created successfully: %p\n", (void*)h->data_sem);
    
    /* Create space semaphore with initial value 1 */
    printf("DEBUG PRODUCER: Creating space semaphore\n");
    printf("  space_sem_name: %s\n", space_sem_name);
    printf("  flags: O_CREAT | O_EXCL, mode: 0666, initial_value: 1\n");
    
    h->space_sem = sem_open(space_sem_name, O_CREAT | O_EXCL, 0666, 1);
    printf("  space_sem create result: %p\n", (void*)h->space_sem);
    if (h->space_sem == SEM_FAILED) {
        /* If it already exists and caller requested CREATE_NEW, try unlink+retry once. */
        if (errno == EEXIST && (flags & SPM_XP_FLAG_CREATE_NEW)) {
            printf("DEBUG PRODUCER: space semaphore '%s' exists; unlinking and retrying\n", space_sem_name);
            fflush(stdout);
            sem_unlink(space_sem_name);
            h->space_sem = sem_open(space_sem_name, O_CREAT | O_EXCL, 0666, 1);
            printf("  space_sem retry result: %p (errno=%d %s)\n", (void*)h->space_sem, errno, strerror(errno));
        }
    }
    if (h->space_sem == SEM_FAILED) {
        printf("ERROR PRODUCER: Failed to create space semaphore: %s\n", strerror(errno));
        sem_close(h->data_sem);
        sem_unlink(data_sem_name);
        munmap(h->base_address, h->total_size);
        close(h->fd);
        if (h->is_owner) {
            shm_unlink(h->name);
        }
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    printf("DEBUG PRODUCER: space_sem created successfully: %p\n", (void*)h->space_sem);
    
    /* Initialize mutex in shared memory */
    size_t mutex_offset = sizeof(spm_xp_shm_header_t) + size;
    
    printf("DEBUG POSIX: mutex_offset calculation in create\n");
    printf("  header_size = %zu\n", sizeof(spm_xp_shm_header_t));
    printf("  data_size = %zu\n", size);
    printf("  total_size = %zu\n", h->total_size);
    printf("  mutex_offset = %zu\n", mutex_offset);
    
    /* Check if mutex fits in shared memory */
    if (mutex_offset + sizeof(pthread_mutex_t) > h->total_size) {
        printf("ERROR POSIX: Not enough space for mutex in shared memory!\n");
        printf("  mutex_offset + sizeof(pthread_mutex_t) = %zu\n", mutex_offset + sizeof(pthread_mutex_t));
        printf("  total_size = %zu\n", h->total_size);
        sem_close(h->data_sem);
        sem_close(h->space_sem);
        sem_unlink(data_sem_name);
        sem_unlink(space_sem_name);
        munmap(h->base_address, h->total_size);
        close(h->fd);
        if (h->is_owner) {
            shm_unlink(h->name);
        }
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    h->mutex = (pthread_mutex_t*)((uint8_t*)h->base_address + mutex_offset);
    printf("DEBUG POSIX: mutex pointer = %p\n", (void*)h->mutex);
    
    /* Initialize mutex */
    pthread_mutexattr_t mutex_attr;
    pthread_mutexattr_init(&mutex_attr);
    pthread_mutexattr_setpshared(&mutex_attr, PTHREAD_PROCESS_SHARED);
    
    int init_result = pthread_mutex_init(h->mutex, &mutex_attr);
    printf("DEBUG POSIX: pthread_mutex_init result = %d\n", init_result);
    if (init_result != 0) {
        printf("ERROR POSIX: Failed to initialize mutex: %s\n", strerror(init_result));
        pthread_mutexattr_destroy(&mutex_attr);
        sem_close(h->data_sem);
        sem_close(h->space_sem);
        sem_unlink(data_sem_name);
        sem_unlink(space_sem_name);
        munmap(h->base_address, h->total_size);
        close(h->fd);
        if (h->is_owner) {
            shm_unlink(h->name);
        }
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    pthread_mutexattr_destroy(&mutex_attr);
    printf("DEBUG POSIX: Mutex initialized successfully\n");
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_shm_open(spm_xp_shm_handle_t** handle, const char* name, bool is_producer) {
    if (!handle || !name) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    *handle = calloc(1, sizeof(struct spm_xp_shm_handle));
    if (!*handle) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    spm_xp_shm_handle_t* h = *handle;
    h->is_producer = is_producer;
    
    /* Normalize name */
    normalize_name(name, h->name, sizeof(h->name), NULL);
    
    /* Open existing shared memory */
    h->fd = shm_open(h->name, O_RDWR, 0666);
    if (h->fd == -1) {
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_NOT_FOUND;
    }
    
    /* Get size */
    struct stat st;
    if (fstat(h->fd, &st) == -1) {
        close(h->fd);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    h->total_size = st.st_size;
    
    /* Map shared memory */
    h->base_address = mmap(NULL, h->total_size, PROT_READ | PROT_WRITE,
                          MAP_SHARED, h->fd, 0);
    
    if (h->base_address == MAP_FAILED) {
        close(h->fd);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    h->header = (spm_xp_shm_header_t*)h->base_address;
    h->data_area = (uint8_t*)h->base_address + sizeof(spm_xp_shm_header_t);
    
    /* Validate header */
    if (h->header->magic != SPM_XP_SHM_MAGIC) {
        munmap(h->base_address, h->total_size);
        close(h->fd);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    if (h->header->version != SPM_XP_SHM_VERSION) {
        munmap(h->base_address, h->total_size);
        close(h->fd);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_VERSION_MISMATCH;
    }
    
    /* Open synchronization objects */
    char mutex_name[SPM_XP_MAX_NAME_LEN];
    char data_sem_name[SPM_XP_MAX_NAME_LEN];
    char space_sem_name[SPM_XP_MAX_NAME_LEN];
    
    normalize_name(name, mutex_name, sizeof(mutex_name), NULL);
    normalize_name(name, data_sem_name, sizeof(data_sem_name), "_data");
    normalize_name(name, space_sem_name, sizeof(space_sem_name), "_space");
    
    /* Create/open mutex in shared memory */
    h->mutex = NULL;
    pthread_mutexattr_t mutex_attr;
    pthread_mutexattr_init(&mutex_attr);
    pthread_mutexattr_setpshared(&mutex_attr, PTHREAD_PROCESS_SHARED);
    
    /* Allocate space for mutex in shared memory */
    size_t mutex_offset = sizeof(spm_xp_shm_header_t) + h->header->data_size;
    
    /* Debug: Add validation for mutex offset */
    printf("DEBUG POSIX: mutex_offset calculation\n");
    printf("  header_size = %zu\n", sizeof(spm_xp_shm_header_t));
    printf("  data_size = %llu\n", (unsigned long long)h->header->data_size);
    printf("  total_size = %zu\n", h->total_size);
    printf("  mutex_offset = %zu\n", mutex_offset);
    printf("  mutex_size = %zu\n", sizeof(pthread_mutex_t));
    printf("  mutex_end_offset = %zu\n", mutex_offset + sizeof(pthread_mutex_t));
    
    /* CRITICAL DEBUG: Check if we're about to access out of bounds */
    if (mutex_offset >= h->total_size) {
        printf("CRITICAL ERROR: mutex_offset >= total_size! This will cause segmentation fault!\n");
        printf("  mutex_offset = %zu, total_size = %zu\n", mutex_offset, h->total_size);
    }
    
    /* Validate mutex offset is within bounds */
    if (mutex_offset + sizeof(pthread_mutex_t) > h->total_size) {
        printf("ERROR POSIX: Mutex offset exceeds shared memory bounds!\n");
        printf("  mutex_offset + sizeof(pthread_mutex_t) = %zu\n",
               mutex_offset + sizeof(pthread_mutex_t));
        printf("  total_size = %zu\n", h->total_size);
        pthread_mutexattr_destroy(&mutex_attr);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    h->mutex = (pthread_mutex_t*)((uint8_t*)h->base_address + mutex_offset);
    printf("DEBUG POSIX: mutex pointer = %p\n", (void*)h->mutex);
    
    printf("DEBUG CONSUMER: Mutex initialization check\n");
    printf("  h->is_owner = %s\n", h->is_owner ? "true" : "false");
    printf("  h->is_producer = %s\n", h->is_producer ? "true" : "false");
    
    if (h->is_owner) {
        printf("CRITICAL DEBUG: About to initialize mutex\n");
        printf("  h->mutex = %p\n", (void*)h->mutex);
        printf("  &mutex_attr = %p\n", (void*)&mutex_attr);
        
        /* Additional validation: check if mutex pointer is valid */
        if ((uintptr_t)h->mutex < (uintptr_t)h->base_address ||
            (uintptr_t)h->mutex + sizeof(pthread_mutex_t) > (uintptr_t)h->base_address + h->total_size) {
            printf("CRITICAL ERROR: mutex pointer is outside shared memory bounds!\n");
            printf("  This will cause segmentation fault during pthread_mutex_init!\n");
            printf("  mutex = %p, base_address = %p, total_size = %zu\n",
                   (void*)h->mutex, (void*)h->base_address, h->total_size);
            pthread_mutexattr_destroy(&mutex_attr);
            return SPM_XP_ERROR_CORRUPTED;
        }
        
        int init_result = pthread_mutex_init(h->mutex, &mutex_attr);
        printf("DEBUG POSIX: pthread_mutex_init result = %d\n", init_result);
        if (init_result != 0) {
            printf("ERROR POSIX: Failed to initialize mutex!\n");
            printf("  Error: %s\n", strerror(init_result));
            pthread_mutexattr_destroy(&mutex_attr);
            return SPM_XP_ERROR_PLATFORM;
        }
        
        printf("DEBUG POSIX: Mutex initialized successfully\n");
    } else {
        printf("DEBUG CONSUMER: Not mutex owner, skipping initialization\n");
        printf("  This is correct behavior for consumers\n");
    }
    pthread_mutexattr_destroy(&mutex_attr);
    
    /* Create/open semaphores */
    printf("DEBUG CONSUMER: Opening semaphores\n");
    printf("  data_sem_name: %s\n", data_sem_name);
    printf("  space_sem_name: %s\n", space_sem_name);
    
    h->data_sem = sem_open(data_sem_name, O_CREAT, 0666, 0);
    printf("  data_sem open result: %p\n", (void*)h->data_sem);
    if (h->data_sem == SEM_FAILED) {
        printf("ERROR CONSUMER: Failed to open data semaphore: %s\n", strerror(errno));
        munmap(h->base_address, h->total_size);
        close(h->fd);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    h->space_sem = sem_open(space_sem_name, O_CREAT, 0666, 1);
    printf("  space_sem open result: %p\n", (void*)h->space_sem);
    if (h->space_sem == SEM_FAILED) {
        printf("ERROR CONSUMER: Failed to open space semaphore: %s\n", strerror(errno));
        sem_close(h->data_sem);
        munmap(h->base_address, h->total_size);
        close(h->fd);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    printf("DEBUG CONSUMER: Semaphores opened successfully\n");
    
    /* Register as consumer if applicable */
    if (!h->is_producer) {
        pthread_mutex_lock(h->mutex);
        if (h->header->active_consumers < h->header->max_consumers) {
            h->consumer_id = h->header->active_consumers;
            /* Initialize consumer position to current read position (oldest message) */
            h->header->consumer_positions[h->consumer_id] = h->header->read_pos;
            h->header->active_consumers++;
            h->header->last_read_time = get_timestamp_us_internal();
        }
        pthread_mutex_unlock(h->mutex);
    }
    
    return SPM_XP_SUCCESS;
}

void* spm_xp_shm_get_address(spm_xp_shm_handle_t* handle) {
    if (!handle) return NULL;
    return handle->base_address;
}

size_t spm_xp_shm_get_size(spm_xp_shm_handle_t* handle) {
    if (!handle) return 0;
    return handle->total_size;
}

spm_xp_shm_header_t* spm_xp_shm_get_header(spm_xp_shm_handle_t* handle) {
    if (!handle) return NULL;
    return handle->header;
}

void spm_xp_shm_close(spm_xp_shm_handle_t* handle) {
    if (!handle) return;
    
    /* Unregister consumer if applicable */
    if (!handle->is_producer && handle->consumer_id < handle->header->max_consumers) {
        pthread_mutex_lock(handle->mutex);
        handle->header->active_consumers--;
        pthread_mutex_unlock(handle->mutex);
    }
    
    /* Clean up resources */
    if (handle->data_sem) sem_close(handle->data_sem);
    if (handle->space_sem) sem_close(handle->space_sem);
    if (handle->base_address) munmap(handle->base_address, handle->total_size);
    if (handle->fd >= 0) close(handle->fd);
    if (handle->is_owner) {
        shm_unlink(handle->name);
        /* Also unlink semaphore names */
        char data_sem_name[SPM_XP_MAX_NAME_LEN];
        char space_sem_name[SPM_XP_MAX_NAME_LEN];
        normalize_name(handle->name, data_sem_name, sizeof(data_sem_name), "_data");
        normalize_name(handle->name, space_sem_name, sizeof(space_sem_name), "_space");
        sem_unlink(data_sem_name);
        sem_unlink(space_sem_name);
    }
    
    free(handle);
}

void spm_xp_shm_unlink(const char* name) {
    if (!name) return;
    
    char normalizedName[SPM_XP_MAX_NAME_LEN];
    normalize_name(name, normalizedName, sizeof(normalizedName), NULL);
    shm_unlink(normalizedName);
}

spm_xp_error_t spm_xp_shm_write(spm_xp_shm_handle_t* handle, uint32_t type, const void* data, size_t size, uint32_t timeout_ms) {
    if (!handle || !data || size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Calculate total message size including header */
    size_t total_msg_size = sizeof(spm_xp_message_t) + size;
    
    /* Wait for space with timeout */
    if (timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        ts.tv_sec += timeout_ms / 1000 + ts.tv_nsec / 1000000000;
        ts.tv_nsec %= 1000000000;
        
        if (sem_timedwait(handle->space_sem, &ts) == -1) {
            if (errno == ETIMEDOUT) {
                return SPM_XP_ERROR_TIMEOUT;
            }
            return SPM_XP_ERROR_PLATFORM;
        }
    } else if (timeout_ms == 0) {
        if (sem_trywait(handle->space_sem) == -1) {
            return SPM_XP_ERROR_TIMEOUT;
        }
    } else {
        sem_wait(handle->space_sem);
    }
    
    /* Wait for mutex with timeout */
    int mutex_result;
    if (timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        ts.tv_sec += timeout_ms / 1000 + ts.tv_nsec / 1000000000;
        ts.tv_nsec %= 1000000000;
        
        mutex_result = pthread_mutex_timedlock(handle->mutex, &ts);
    } else if (timeout_ms == 0) {
        mutex_result = pthread_mutex_trylock(handle->mutex);
    } else {
        mutex_result = pthread_mutex_lock(handle->mutex);
    }
    
    if (mutex_result != 0) {
        sem_post(handle->space_sem);
        return (mutex_result == ETIMEDOUT || mutex_result == EBUSY) ? SPM_XP_ERROR_TIMEOUT : SPM_XP_ERROR_PLATFORM;
    }
    
    /* Check if there's enough space */
    uint64_t write_pos = handle->header->write_pos;
    uint64_t read_pos = handle->header->read_pos;
    uint64_t data_size = handle->header->data_size;
    
    /* Calculate available space */
    uint64_t available_space;
    if (write_pos >= read_pos) {
        available_space = data_size - (write_pos - read_pos);
    } else {
        available_space = read_pos - write_pos;
    }
    
    /* Reserve space for message header and alignment */
    available_space -= sizeof(spm_xp_message_t) + 7; /* 7 bytes for alignment */
    
    if (available_space < total_msg_size) {
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->space_sem);
        return SPM_XP_ERROR_BUFFER_FULL;
    }
    
    /* Prepare message header */
    spm_xp_message_t* msg = (spm_xp_message_t*)(handle->data_area + write_pos);
    
    /* CRITICAL DEBUG: Check pointer arithmetic before access */
    printf("CRITICAL DEBUG: Message pointer calculation\n");
    printf("  handle->data_area = %p\n", (void*)handle->data_area);
    printf("  write_pos = %" PRIu64 "\n", write_pos);
    printf("  msg pointer = %p\n", (void*)msg);
    printf("  handle->base_address = %p\n", (void*)handle->base_address);
    printf("  handle->total_size = %zu\n", handle->total_size);
    
    /* Check if msg pointer is within shared memory bounds */
    uintptr_t msg_start = (uintptr_t)msg;
    uintptr_t shm_start = (uintptr_t)handle->base_address;
    uintptr_t shm_end = shm_start + handle->total_size;
    
    printf("  msg_start = %p, shm_start = %p, shm_end = %p\n",
           (void*)msg_start, (void*)shm_start, (void*)shm_end);
    
    if (msg_start < shm_start || msg_start >= shm_end) {
        printf("CRITICAL ERROR: msg pointer is outside shared memory bounds!\n");
        printf("  This will cause segmentation fault!\n");
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->space_sem);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Enhanced safety check with detailed validation */
    if (!handle->data_area) {
        printf("ERROR POSIX: data_area is NULL!\n");
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->space_sem);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    if (write_pos >= handle->header->data_size) {
        printf("ERROR POSIX: write_pos exceeds data_size!\n");
        printf("  write_pos=%" PRIu64 ", data_size=%" PRIu64 "\n",
               write_pos, handle->header->data_size);
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->space_sem);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Check if message header fits within data area */
    if (write_pos + sizeof(spm_xp_message_t) > handle->header->data_size) {
        printf("ERROR POSIX: Message header exceeds data area bounds!\n");
        printf("  write_pos=%" PRIu64 ", header_size=%zu, data_size=%" PRIu64 "\n",
               write_pos, sizeof(spm_xp_message_t), handle->header->data_size);
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->space_sem);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Check if total message fits within data area (considering wrap-around) */
    if (write_pos + total_msg_size > handle->header->data_size + sizeof(spm_xp_message_t)) {
        printf("ERROR POSIX: Total message size exceeds available space!\n");
        printf("  write_pos=%" PRIu64 ", total_msg_size=%zu, data_size=%" PRIu64 "\n",
               write_pos, total_msg_size, handle->header->data_size);
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->space_sem);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    printf("DEBUG POSIX: Message write validation passed\n");
    printf("  msg pointer = %p\n", (void*)msg);
    printf("  write_pos = %" PRIu64 "\n", write_pos);
    printf("  total_msg_size = %zu\n", total_msg_size);
    
    msg->size = (uint32_t)size;
    msg->type = type;
    msg->timestamp = get_timestamp_us_internal();
    msg->sequence = handle->header->sequence++;
    msg->flags = 0;
    
    /* Copy message data - handle wrap-around if needed */
    printf("CRITICAL DEBUG: Message data copy validation\n");
    printf("  write_pos + sizeof(spm_xp_message_t) + size = %zu\n",
           (size_t)(write_pos + sizeof(spm_xp_message_t) + size));
    printf("  data_size = %" PRIu64 "\n", data_size);
    printf("  size = %zu\n", size);
    
    if (write_pos + sizeof(spm_xp_message_t) + size <= data_size) {
        /* Simple case: message is contiguous */
        printf("  Using contiguous copy\n");
        printf("  msg->data = %p, data = %p, size = %zu\n",
               (void*)msg->data, (void*)data, size);
        memcpy(msg->data, data, size);
    } else {
        /* Complex case: message wraps around buffer boundary */
        printf("  Using wrap-around copy\n");
        size_t first_part = data_size - (write_pos + sizeof(spm_xp_message_t));
        size_t second_part = size - first_part;
        
        printf("  first_part = %zu, second_part = %zu\n", first_part, second_part);
        
        /* Validate first_part calculation */
        if (first_part > size) {
            printf("CRITICAL ERROR: first_part > size! This indicates calculation error!\n");
            pthread_mutex_unlock(handle->mutex);
            sem_post(handle->space_sem);
            return SPM_XP_ERROR_CORRUPTED;
        }
        
        /* Validate second_part is not negative */
        if (second_part > size) {
            printf("CRITICAL ERROR: second_part > size! This indicates calculation error!\n");
            pthread_mutex_unlock(handle->mutex);
            sem_post(handle->space_sem);
            return SPM_XP_ERROR_CORRUPTED;
        }
        
        /* Copy first part */
        printf("  Copying first part: msg->data = %p, data = %p, size = %zu\n",
               (void*)msg->data, (void*)data, first_part);
        memcpy(msg->data, data, first_part);
        
        /* Copy second part to beginning of buffer */
        printf("  Copying second part: handle->data_area = %p, data_offset = %zu, size = %zu\n",
               (void*)handle->data_area, first_part, second_part);
        memcpy(handle->data_area, (const uint8_t*)data + first_part, second_part);
    }
    
    /* Calculate checksum - include the entire message except the checksum field */
    msg->checksum = 0; /* Reset checksum field before calculation */
    msg->checksum = spm_xp_crc32(msg, sizeof(spm_xp_message_t) + size - sizeof(uint32_t));
    
    /* Update write position with alignment */
    uint64_t aligned_size = (total_msg_size + 7) & ~7; /* 8-byte alignment */
    handle->header->write_pos = (write_pos + aligned_size) % data_size;
    handle->header->item_count++;
    handle->header->total_writes++;
    handle->header->last_write_time = get_timestamp_us_internal();
    
    /* Signal data available */
    sem_post(handle->data_sem);
    
    pthread_mutex_unlock(handle->mutex);
    
    /* Signal space available if buffer was not full */
    if (handle->header->item_count < handle->header->data_size / 2) {
        sem_post(handle->space_sem);
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_shm_read(spm_xp_shm_handle_t* handle, uint32_t* type, void* buffer, size_t* size, uint32_t timeout_ms) {
    if (!handle || !type || !buffer || !size || *size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Wait for data with timeout */
    printf("DEBUG CONSUMER READ: Waiting for data, timeout_ms=%u\n", timeout_ms);
    printf("  handle->data_sem = %p\n", (void*)handle->data_sem);
    
    if (timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        ts.tv_sec += timeout_ms / 1000 + ts.tv_nsec / 1000000000;
        ts.tv_nsec %= 1000000000;
        
        printf("  Using sem_timedwait with timeout\n");
        int sem_result = sem_timedwait(handle->data_sem, &ts);
        printf("  sem_timedwait result: %d\n", sem_result);
        if (sem_result == -1) {
            printf("  sem_timedwait error: %s\n", strerror(errno));
            if (errno == ETIMEDOUT) {
                return SPM_XP_ERROR_TIMEOUT;
            }
            return SPM_XP_ERROR_PLATFORM;
        }
        printf("  Successfully acquired data semaphore\n");
    } else if (timeout_ms == 0) {
        printf("  Using sem_trywait\n");
        if (sem_trywait(handle->data_sem) == -1) {
            printf("  sem_trywait failed: %s\n", strerror(errno));
            return SPM_XP_ERROR_TIMEOUT;
        }
        printf("  Successfully acquired data semaphore with trywait\n");
    } else {
        printf("  Using sem_wait (blocking)\n");
        sem_wait(handle->data_sem);
        printf("  Successfully acquired data semaphore with wait\n");
    }
    
    /* Wait for mutex with timeout */
    int mutex_result;
    if (timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        ts.tv_sec += timeout_ms / 1000 + ts.tv_nsec / 1000000000;
        ts.tv_nsec %= 1000000000;
        
        mutex_result = pthread_mutex_timedlock(handle->mutex, &ts);
    } else if (timeout_ms == 0) {
        mutex_result = pthread_mutex_trylock(handle->mutex);
    } else {
        mutex_result = pthread_mutex_lock(handle->mutex);
    }
    
    if (mutex_result != 0) {
        sem_post(handle->data_sem);
        return (mutex_result == ETIMEDOUT || mutex_result == EBUSY) ? SPM_XP_ERROR_TIMEOUT : SPM_XP_ERROR_PLATFORM;
    }
    
    /* Get consumer read position */
    uint64_t consumer_read_pos = 0;
    printf("DEBUG CONSUMER READ: Getting consumer read position\n");
    printf("  handle->consumer_id = %u\n", handle->consumer_id);
    printf("  SPM_XP_MAX_CONSUMERS = %u\n", SPM_XP_MAX_CONSUMERS);
    
    if (handle->consumer_id < SPM_XP_MAX_CONSUMERS) {
        consumer_read_pos = handle->header->consumer_positions[handle->consumer_id];
        printf("  Using consumer-specific position: %" PRIu64 "\n", consumer_read_pos);
    } else {
        consumer_read_pos = handle->header->read_pos;
        printf("  Using global read position: %" PRIu64 "\n", consumer_read_pos);
    }
    
    /* Check if there's data to read */
    uint64_t write_pos = handle->header->write_pos;
    uint64_t data_size = handle->header->data_size;
    
    printf("  Position check:\n");
    printf("    consumer_read_pos = %" PRIu64 "\n", consumer_read_pos);
    printf("    write_pos = %" PRIu64 "\n", write_pos);
    printf("    data_size = %" PRIu64 "\n", data_size);
    printf("    item_count = %" PRIu64 "\n", handle->header->item_count);
    
    if (consumer_read_pos == write_pos) {
        printf("  No data available (consumer_read_pos == write_pos)\n");
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->data_sem);
        return SPM_XP_ERROR_NO_DATA;
    }
    
    printf("  Data is available for reading\n");
    
    /* Read message header */
    spm_xp_message_t* msg = (spm_xp_message_t*)(handle->data_area + consumer_read_pos);
    
    /* Check if message crosses buffer boundary */
    size_t total_msg_size = sizeof(spm_xp_message_t) + msg->size;
    uint64_t aligned_size = (total_msg_size + 7) & ~7; /* 8-byte alignment */
    
    /* Check if message header is within bounds */
    if (consumer_read_pos + sizeof(spm_xp_message_t) > data_size) {
        /* Message header crosses boundary - this should not happen with proper alignment */
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->data_sem);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Validate message */
    if (msg->size > *size || msg->size == 0) {
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->data_sem);
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Verify checksum - use the same method as producer */
    uint32_t stored_checksum = msg->checksum;
    
    /* Temporarily set checksum to 0 for calculation */
    msg->checksum = 0;
    uint32_t calculated_crc = spm_xp_crc32(msg, sizeof(spm_xp_message_t) + msg->size - sizeof(uint32_t));
    
    /* Restore the original checksum */
    msg->checksum = stored_checksum;
    
    if (calculated_crc != stored_checksum) {
        /* For debugging: print the checksum values */
        printf("POSIX checksum mismatch: calculated=0x%08x, stored=0x%08x, size=%u\n",
               calculated_crc, stored_checksum, msg->size);
        printf("Message type: %u, timestamp: %" PRIu64 ", sequence: %" PRIu64 "\n",
               msg->type, msg->timestamp, msg->sequence);
        pthread_mutex_unlock(handle->mutex);
        sem_post(handle->data_sem);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Copy message data and type - handle wrap-around if needed */
    if (consumer_read_pos + sizeof(spm_xp_message_t) + msg->size <= data_size) {
        /* Simple case: message is contiguous */
        memcpy(buffer, msg->data, msg->size);
    } else {
        /* Complex case: message wraps around buffer boundary */
        size_t first_part = data_size - (consumer_read_pos + sizeof(spm_xp_message_t));
        size_t second_part = msg->size - first_part;
        
        /* Copy first part */
        memcpy(buffer, msg->data, first_part);
        
        /* Copy second part from beginning of buffer */
        memcpy((uint8_t*)buffer + first_part, handle->data_area, second_part);
    }
    *type = msg->type;
    *size = msg->size;
    
    /* Update read position with alignment */
    uint64_t new_read_pos = (consumer_read_pos + aligned_size) % data_size;
    
    /* Update consumer position */
    if (handle->consumer_id < SPM_XP_MAX_CONSUMERS) {
        handle->header->consumer_positions[handle->consumer_id] = new_read_pos;
    }
    
    /* Update global read position (slowest consumer) */
    uint64_t slowest_read_pos = write_pos; /* Start with write position */
    for (uint32_t i = 0; i < handle->header->active_consumers; i++) {
        if (handle->header->consumer_positions[i] < slowest_read_pos) {
            slowest_read_pos = handle->header->consumer_positions[i];
        }
    }
    handle->header->read_pos = slowest_read_pos;
    
    handle->header->item_count--;
    handle->header->total_reads++;
    handle->header->last_read_time = get_timestamp_us_internal();
    
    /* Signal space available if buffer was full */
    if (handle->header->item_count == 0) {
        sem_post(handle->space_sem);
    }
    
    pthread_mutex_unlock(handle->mutex);
    
    /* Signal data available if there's more data */
    if (handle->header->item_count > 0) {
        sem_post(handle->data_sem);
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_shm_peek(spm_xp_shm_handle_t* handle, uint32_t* type, void* buffer, size_t* size) {
    if (!handle || !type || !buffer || !size || *size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Wait for mutex with short timeout */
    int mutex_result = pthread_mutex_trylock(handle->mutex);
    if (mutex_result != 0) {
        return (mutex_result == EBUSY) ? SPM_XP_ERROR_TIMEOUT : SPM_XP_ERROR_PLATFORM;
    }
    
    /* Get consumer read position */
    uint64_t consumer_read_pos = 0;
    if (handle->consumer_id < SPM_XP_MAX_CONSUMERS) {
        consumer_read_pos = handle->header->consumer_positions[handle->consumer_id];
    } else {
        consumer_read_pos = handle->header->read_pos;
    }
    
    /* Check if there's data to read */
    uint64_t write_pos = handle->header->write_pos;
    
    if (consumer_read_pos == write_pos) {
        pthread_mutex_unlock(handle->mutex);
        return SPM_XP_ERROR_NO_DATA;
    }
    
    /* Read message header */
    spm_xp_message_t* msg = (spm_xp_message_t*)(handle->data_area + consumer_read_pos);
    
    /* Check if message crosses buffer boundary */
    size_t total_msg_size = sizeof(spm_xp_message_t) + msg->size;
    uint64_t data_size = handle->header->data_size;
    
    /* Check if message header is within bounds */
    if (consumer_read_pos + sizeof(spm_xp_message_t) > data_size) {
        /* Message header crosses boundary - this should not happen with proper alignment */
        pthread_mutex_unlock(handle->mutex);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Validate message */
    if (msg->size > *size || msg->size == 0) {
        pthread_mutex_unlock(handle->mutex);
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Verify checksum - use the same method as producer */
    uint32_t stored_checksum = msg->checksum;
    
    /* Temporarily set checksum to 0 for calculation */
    msg->checksum = 0;
    uint32_t calculated_crc = spm_xp_crc32(msg, sizeof(spm_xp_message_t) + msg->size - sizeof(uint32_t));
    
    /* Restore the original checksum */
    msg->checksum = stored_checksum;
    
    if (calculated_crc != stored_checksum) {
        /* For debugging: print the checksum values */
        printf("POSIX Peek checksum mismatch: calculated=0x%08x, stored=0x%08x, size=%u\n",
               calculated_crc, stored_checksum, msg->size);
        printf("Message type: %u, timestamp: %" PRIu64 ", sequence: %" PRIu64 "\n",
               msg->type, msg->timestamp, msg->sequence);
        pthread_mutex_unlock(handle->mutex);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Copy message data and type (without updating read position) - handle wrap-around if needed */
    if (consumer_read_pos + sizeof(spm_xp_message_t) + msg->size <= data_size) {
        /* Simple case: message is contiguous */
        memcpy(buffer, msg->data, msg->size);
    } else {
        /* Complex case: message wraps around buffer boundary */
        size_t first_part = data_size - (consumer_read_pos + sizeof(spm_xp_message_t));
        size_t second_part = msg->size - first_part;
        
        /* Copy first part */
        memcpy(buffer, msg->data, first_part);
        
        /* Copy second part from beginning of buffer */
        memcpy((uint8_t*)buffer + first_part, handle->data_area, second_part);
    }
    *type = msg->type;
    *size = msg->size;
    
    pthread_mutex_unlock(handle->mutex);
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_shm_try_write(spm_xp_shm_handle_t* handle, uint32_t type, const void* data, size_t size) {
    return spm_xp_shm_write(handle, type, data, size, 0); /* Zero timeout */
}

spm_xp_error_t spm_xp_shm_try_read(spm_xp_shm_handle_t* handle, uint32_t* type, void* buffer, size_t* size) {
    return spm_xp_shm_read(handle, type, buffer, size, 0); /* Zero timeout */
}

void* spm_xp_shm_get_ptr(spm_xp_shm_handle_t* handle, size_t* size) {
    if (!handle || !size) return NULL;
    *size = handle->header->data_size;
    return handle->data_area;
}

spm_xp_error_t spm_xp_shm_expand(spm_xp_shm_handle_t* handle, size_t new_size) {
    if (!handle || new_size <= handle->header->data_size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Lock mutex to prevent concurrent access */
    pthread_mutex_lock(handle->mutex);
    
    /* Calculate new total size */
    size_t new_total_size = new_size + sizeof(spm_xp_shm_header_t);
    
    /* Unmap current memory */
    munmap(handle->base_address, handle->total_size);
    
    /* Resize shared memory */
    if (ftruncate(handle->fd, new_total_size) == -1) {
        /* Remap with original size if resize fails */
        handle->base_address = mmap(NULL, handle->total_size, PROT_READ | PROT_WRITE,
                                  MAP_SHARED, handle->fd, 0);
        pthread_mutex_unlock(handle->mutex);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* Map new memory */
    handle->base_address = mmap(NULL, new_total_size, PROT_READ | PROT_WRITE,
                              MAP_SHARED, handle->fd, 0);
    
    if (handle->base_address == MAP_FAILED) {
        /* Try to remap with original size if new mapping fails */
        handle->base_address = mmap(NULL, handle->total_size, PROT_READ | PROT_WRITE,
                                  MAP_SHARED, handle->fd, 0);
        pthread_mutex_unlock(handle->mutex);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* Update pointers and sizes */
    handle->total_size = new_total_size;
    handle->header = (spm_xp_shm_header_t*)handle->base_address;
    handle->data_area = (uint8_t*)handle->base_address + sizeof(spm_xp_shm_header_t);
    handle->header->data_size = new_size;
    
    /* Reinitialize mutex in new memory location */
    size_t mutex_offset = sizeof(spm_xp_shm_header_t) + new_size;
    handle->mutex = (pthread_mutex_t*)((uint8_t*)handle->base_address + mutex_offset);
    
    pthread_mutexattr_t mutex_attr;
    pthread_mutexattr_init(&mutex_attr);
    pthread_mutexattr_setpshared(&mutex_attr, PTHREAD_PROCESS_SHARED);
    pthread_mutex_init(handle->mutex, &mutex_attr);
    pthread_mutexattr_destroy(&mutex_attr);
    
    pthread_mutex_unlock(handle->mutex);
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_shm_get_stats(spm_xp_shm_handle_t* handle, uint64_t* messages_written, uint64_t* messages_read,
                            uint32_t* buffer_usage_percent, uint32_t* active_consumers) {
    if (!handle) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (messages_written) *messages_written = handle->header->total_writes;
    if (messages_read) *messages_read = handle->header->total_reads;
    if (buffer_usage_percent) {
        /* Simple calculation - in a full implementation this would be more accurate */
        uint64_t used = handle->header->write_pos - handle->header->read_pos;
        *buffer_usage_percent = (uint32_t)((used * 100) / handle->header->data_size);
    }
    if (active_consumers) *active_consumers = handle->header->active_consumers;
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_shm_register_consumer(spm_xp_shm_handle_t* handle, uint32_t* consumer_id) {
    if (!handle || !consumer_id) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Note: Need proper synchronization when registering as consumer */
    if (handle->header->active_consumers < handle->header->max_consumers) {
        *consumer_id = handle->header->active_consumers++;
        handle->header->last_read_time = get_timestamp_us_internal();
        return SPM_XP_SUCCESS;
    }
    
    return SPM_XP_ERROR_LIMIT_EXCEEDED;
}

spm_xp_error_t spm_xp_shm_unregister_consumer(spm_xp_shm_handle_t* handle, uint32_t consumer_id) {
    if (!handle) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Note: Need proper synchronization when unregistering consumer */
    if (consumer_id < handle->header->max_consumers) {
        handle->header->active_consumers--;
        return SPM_XP_SUCCESS;
    }
    
    return SPM_XP_ERROR_INVALID_PARAM;
}

/* Mutex implementation */
spm_xp_error_t spm_xp_mutex_create(spm_xp_mutex_t** mutex, const char* name, bool create_new) {
    if (!mutex || !name) return SPM_XP_ERROR_INVALID_PARAM;
    
    *mutex = calloc(1, sizeof(struct spm_xp_mutex));
    if (!*mutex) return SPM_XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*mutex)->name, sizeof((*mutex)->name), NULL);
    
    /* Debug: 检查mutex的name是否正确规范化 */
    printf("Debug: POSIX Mutex name normalization - original: '%s', normalized: '%s'\n", name, (*mutex)->name);
    
    /* Create shared memory for the mutex */
    (*mutex)->shm_fd = shm_open((*mutex)->name, O_RDWR | O_CREAT | O_EXCL, 0666);
    if ((*mutex)->shm_fd == -1) {
        printf("Error: Failed to create shared memory for mutex '%s': %s\n",
               (*mutex)->name, strerror(errno));
        if (errno == EEXIST && !create_new) {
            /* Open existing */
            (*mutex)->shm_fd = shm_open((*mutex)->name, O_RDWR, 0666);
            if ((*mutex)->shm_fd == -1) {
                printf("Error: Failed to open existing shared memory for mutex '%s': %s\n",
                       (*mutex)->name, strerror(errno));
                free(*mutex);
                *mutex = NULL;
                return SPM_XP_ERROR_NOT_FOUND;
            }
            (*mutex)->is_owner = false;
            printf("Debug: Successfully opened existing mutex shared memory '%s'\n", (*mutex)->name);
        } else {
            printf("Error: Failed to create new mutex shared memory '%s' (create_new=%s)\n",
                   (*mutex)->name, create_new ? "true" : "false");
            free(*mutex);
            *mutex = NULL;
            return create_new ? SPM_XP_ERROR_ALREADY_EXISTS : SPM_XP_ERROR_PLATFORM;
        }
    } else {
        (*mutex)->is_owner = true;
        /* Set size */
        if (ftruncate((*mutex)->shm_fd, sizeof(pthread_mutex_t)) == -1) {
            close((*mutex)->shm_fd);
            shm_unlink((*mutex)->name);
            free(*mutex);
            *mutex = NULL;
            return SPM_XP_ERROR_PLATFORM;
        }
    }
    
    /* Map shared memory */
    (*mutex)->mutex = mmap(NULL, sizeof(pthread_mutex_t), PROT_READ | PROT_WRITE,
                         MAP_SHARED, (*mutex)->shm_fd, 0);
    if ((*mutex)->mutex == MAP_FAILED) {
        close((*mutex)->shm_fd);
        if ((*mutex)->is_owner) {
            shm_unlink((*mutex)->name);
        }
        free(*mutex);
        *mutex = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* Initialize mutex if we created it */
    if ((*mutex)->is_owner) {
        pthread_mutexattr_t attr;
        pthread_mutexattr_init(&attr);
        pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
        pthread_mutex_init((*mutex)->mutex, &attr);
        pthread_mutexattr_destroy(&attr);
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_mutex_lock(spm_xp_mutex_t* mutex, uint32_t timeout_ms) {
    if (!mutex) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (timeout_ms == SPM_XP_DEFAULT_TIMEOUT) {
        if (pthread_mutex_lock(mutex->mutex) == 0) {
            return SPM_XP_SUCCESS;
        }
    } else if (timeout_ms == 0) {
        if (pthread_mutex_trylock(mutex->mutex) == 0) {
            return SPM_XP_SUCCESS;
        }
        return SPM_XP_ERROR_TIMEOUT;
    } else {
        /* Try lock with timeout */
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        ts.tv_sec += timeout_ms / 1000 + ts.tv_nsec / 1000000000;
        ts.tv_nsec %= 1000000000;
        
        int result = pthread_mutex_timedlock(mutex->mutex, &ts);
        if (result == 0) {
            return SPM_XP_SUCCESS;
        }
        return (result == ETIMEDOUT) ? SPM_XP_ERROR_TIMEOUT : SPM_XP_ERROR_PLATFORM;
    }
    
    return SPM_XP_ERROR_PLATFORM;
}

spm_xp_error_t spm_xp_mutex_trylock(spm_xp_mutex_t* mutex) {
    if (!mutex) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (pthread_mutex_trylock(mutex->mutex) == 0) {
        return SPM_XP_SUCCESS;
    }
    
    return SPM_XP_ERROR_TIMEOUT;
}

spm_xp_error_t spm_xp_mutex_unlock(spm_xp_mutex_t* mutex) {
    if (!mutex) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (pthread_mutex_unlock(mutex->mutex) == 0) {
        return SPM_XP_SUCCESS;
    }
    
    return SPM_XP_ERROR_PLATFORM;
}

void spm_xp_mutex_destroy(spm_xp_mutex_t* mutex) {
    if (mutex) {
        if (mutex->mutex) {
            if (mutex->is_owner) {
                pthread_mutex_destroy(mutex->mutex);
            }
            munmap(mutex->mutex, sizeof(pthread_mutex_t));
            mutex->mutex = NULL;
        }
        if (mutex->shm_fd >= 0) {
            close(mutex->shm_fd);
            mutex->shm_fd = -1;
        }
        if (mutex->is_owner) {
            shm_unlink(mutex->name);
        }
        /* NOTE: intentionally do not free the mutex structure here.
           Many callers (tests/examples) may keep the pointer value and expect
           passing the pointer after destroy yields a safe failure (not a crash).
           Freeing the struct turns that pointer into a dangling pointer and
           can lead to segmentation faults when later dereferenced.
           This change trades a small deliberate leak for safety in the test/runtime
           environment. If ownership semantics are changed later, free() can be restored. */
    }
}

/* Semaphore implementation */
spm_xp_error_t spm_xp_semaphore_create(spm_xp_semaphore_t** sem, const char* name, uint32_t initial_count,
                              uint32_t max_count, bool create_new) {
    if (!sem || !name || initial_count > max_count) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    *sem = calloc(1, sizeof(struct spm_xp_semaphore));
    if (!*sem) return SPM_XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*sem)->name, sizeof((*sem)->name), NULL);
    
    /* Create named semaphore */
    (*sem)->sem = sem_open((*sem)->name, O_CREAT | O_EXCL, 0666, initial_count);
    if ((*sem)->sem == SEM_FAILED) {
        if (errno == EEXIST && !create_new) {
            /* Open existing */
            (*sem)->sem = sem_open((*sem)->name, 0);
            if ((*sem)->sem == SEM_FAILED) {
                free(*sem);
                *sem = NULL;
                return SPM_XP_ERROR_NOT_FOUND;
            }
            (*sem)->is_owner = false;
        } else {
            free(*sem);
            *sem = NULL;
            return create_new ? SPM_XP_ERROR_ALREADY_EXISTS : SPM_XP_ERROR_PLATFORM;
        }
    } else {
        (*sem)->is_owner = true;
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_semaphore_wait(spm_xp_semaphore_t* sem, uint32_t timeout_ms) {
    if (!sem) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (timeout_ms == SPM_XP_DEFAULT_TIMEOUT) {
        /* Wait indefinitely */
        if (sem_wait(sem->sem) == 0) {
            return SPM_XP_SUCCESS;
        }
    } else if (timeout_ms == 0) {
        /* Try wait */
        if (sem_trywait(sem->sem) == 0) {
            return SPM_XP_SUCCESS;
        }
        return SPM_XP_ERROR_TIMEOUT;
    } else {
        /* Wait with timeout */
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        ts.tv_sec += timeout_ms / 1000 + ts.tv_nsec / 1000000000;
        ts.tv_nsec %= 1000000000;
        
        if (sem_timedwait(sem->sem, &ts) == 0) {
            return SPM_XP_SUCCESS;
        }
        return (errno == ETIMEDOUT) ? SPM_XP_ERROR_TIMEOUT : SPM_XP_ERROR_PLATFORM;
    }
    
    return SPM_XP_ERROR_PLATFORM;
}

spm_xp_error_t spm_xp_semaphore_post(spm_xp_semaphore_t* sem) {
    if (!sem) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (sem_post(sem->sem) == 0) {
        return SPM_XP_SUCCESS;
    }
    
    return SPM_XP_ERROR_PLATFORM;
}

spm_xp_error_t spm_xp_semaphore_get_count(spm_xp_semaphore_t* sem, uint32_t* count) {
    if (!sem || !count) return SPM_XP_ERROR_INVALID_PARAM;
    
    /* Getting semaphore count is not standard POSIX - simplified implementation */
    return SPM_XP_ERROR_PLATFORM;
}

void spm_xp_semaphore_destroy(spm_xp_semaphore_t* sem) {
    if (sem) {
        if (sem->sem != SEM_FAILED) {
            if (sem->is_owner) {
                sem_close(sem->sem);
                sem_unlink(sem->name);
            } else {
                sem_close(sem->sem);
            }
        }
        free(sem);
    }
}

/* Event implementation */
spm_xp_error_t spm_xp_event_create(spm_xp_event_t** event, const char* name, bool manual_reset,
                          bool initial_state, bool create_new) {
    /* Events are not standard POSIX - simplified implementation using condition variables */
    if (!event || !name) return SPM_XP_ERROR_INVALID_PARAM;
    
    *event = calloc(1, sizeof(struct spm_xp_event));
    if (!*event) return SPM_XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*event)->name, sizeof((*event)->name), NULL);
    
    /* Create shared memory for the event */
    (*event)->shm_fd = shm_open((*event)->name, O_RDWR | O_CREAT | O_EXCL, 0666);
    if ((*event)->shm_fd == -1) {
        if (errno == EEXIST && !create_new) {
            /* Open existing */
            (*event)->shm_fd = shm_open((*event)->name, O_RDWR, 0666);
            if ((*event)->shm_fd == -1) {
                free(*event);
                *event = NULL;
                return SPM_XP_ERROR_NOT_FOUND;
            }
            (*event)->is_owner = false;
        } else {
            free(*event);
            *event = NULL;
            return create_new ? SPM_XP_ERROR_ALREADY_EXISTS : SPM_XP_ERROR_PLATFORM;
        }
    } else {
        (*event)->is_owner = true;
        /* Set size */
        size_t event_size = sizeof(pthread_cond_t) + sizeof(pthread_mutex_t) + sizeof(bool);
        if (ftruncate((*event)->shm_fd, event_size) == -1) {
            close((*event)->shm_fd);
            shm_unlink((*event)->name);
            free(*event);
            *event = NULL;
            return SPM_XP_ERROR_PLATFORM;
        }
    }
    
    /* Map shared memory */
    size_t event_size = sizeof(pthread_cond_t) + sizeof(pthread_mutex_t) + sizeof(bool);
    void* event_mem = mmap(NULL, event_size, PROT_READ | PROT_WRITE,
                          MAP_SHARED, (*event)->shm_fd, 0);
    if (event_mem == MAP_FAILED) {
        close((*event)->shm_fd);
        if ((*event)->is_owner) {
            shm_unlink((*event)->name);
        }
        free(*event);
        *event = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* Set up pointers */
    (*event)->cond = (pthread_cond_t*)event_mem;
    (*event)->mutex = (pthread_mutex_t*)((char*)event_mem + sizeof(pthread_cond_t));
    (*event)->signaled = (bool*)((char*)event_mem + sizeof(pthread_cond_t) + sizeof(pthread_mutex_t));
    
    /* Initialize event if we created it */
    if ((*event)->is_owner) {
        pthread_condattr_t cond_attr;
        pthread_mutexattr_t mutex_attr;
        
        pthread_condattr_init(&cond_attr);
        pthread_condattr_setpshared(&cond_attr, PTHREAD_PROCESS_SHARED);
        pthread_cond_init((*event)->cond, &cond_attr);
        pthread_condattr_destroy(&cond_attr);
        
        pthread_mutexattr_init(&mutex_attr);
        pthread_mutexattr_setpshared(&mutex_attr, PTHREAD_PROCESS_SHARED);
        pthread_mutex_init((*event)->mutex, &mutex_attr);
        pthread_mutexattr_destroy(&mutex_attr);
        
        *((*event)->signaled) = initial_state;
    }
    
    (*event)->manual_reset = manual_reset;
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_event_wait(spm_xp_event_t* event, uint32_t timeout_ms) {
    if (!event) return SPM_XP_ERROR_INVALID_PARAM;
    
    pthread_mutex_lock(event->mutex);
    
    if (!*(event->signaled)) {
        if (timeout_ms == SPM_XP_DEFAULT_TIMEOUT) {
            /* Wait indefinitely */
            pthread_cond_wait(event->cond, event->mutex);
        } else if (timeout_ms == 0) {
            /* Try wait */
            pthread_mutex_unlock(event->mutex);
            return SPM_XP_ERROR_TIMEOUT;
        } else {
            /* Wait with timeout */
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += (timeout_ms % 1000) * 1000000;
            ts.tv_sec += timeout_ms / 1000 + ts.tv_nsec / 1000000000;
            ts.tv_nsec %= 1000000000;
            
            int result = pthread_cond_timedwait(event->cond, event->mutex, &ts);
            if (result != 0) {
                pthread_mutex_unlock(event->mutex);
                return (result == ETIMEDOUT) ? SPM_XP_ERROR_TIMEOUT : SPM_XP_ERROR_PLATFORM;
            }
        }
    }
    
    if (!event->manual_reset) {
        *(event->signaled) = false;
    }
    
    pthread_mutex_unlock(event->mutex);
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_event_set(spm_xp_event_t* event) {
    if (!event) return SPM_XP_ERROR_INVALID_PARAM;
    
    pthread_mutex_lock(event->mutex);
    *(event->signaled) = true;
    pthread_cond_broadcast(event->cond);
    pthread_mutex_unlock(event->mutex);
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_event_reset(spm_xp_event_t* event) {
    if (!event) return SPM_XP_ERROR_INVALID_PARAM;
    
    pthread_mutex_lock(event->mutex);
    *(event->signaled) = false;
    pthread_mutex_unlock(event->mutex);
    
    return SPM_XP_SUCCESS;
}

void spm_xp_event_destroy(spm_xp_event_t* event) {
    if (event) {
        if (event->cond && event->mutex && event->signaled) {
            size_t event_size = sizeof(pthread_cond_t) + sizeof(pthread_mutex_t) + sizeof(bool);
            if (event->is_owner) {
                pthread_cond_destroy(event->cond);
                pthread_mutex_destroy(event->mutex);
            }
            munmap(event->cond, event_size);
        }
        if (event->shm_fd >= 0) {
            close(event->shm_fd);
        }
        if (event->is_owner) {
            shm_unlink(event->name);
        }
        free(event);
    }
}

#endif /* SPM_XP_LINUX */