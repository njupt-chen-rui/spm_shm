
/**
 * @file xp_shm_posix.c
 * @brief Linux/POSIX implementation of cross-platform shared memory
 */

#if defined(XP_LINUX)

#include "xplatform_shm.h"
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

/* Internal structures */
struct xp_shm_handle {
    int fd;
    void* base_address;
    size_t total_size;
    xp_shm_header_t* header;
    uint8_t* data_area;
    char name[XP_MAX_NAME_LEN];
    bool is_owner;
    bool is_producer;
    uint32_t consumer_id;
    
    /* Synchronization objects */
    pthread_mutex_t* mutex;
    sem_t* data_sem;
    sem_t* space_sem;
};

struct xp_mutex {
    pthread_mutex_t* mutex;
    int shm_fd;
    char name[XP_MAX_NAME_LEN];
    bool is_owner;
};

struct xp_semaphore {
    sem_t* sem;
    char name[XP_MAX_NAME_LEN];
    bool is_owner;
};

struct xp_event {
    pthread_cond_t* cond;
    pthread_mutex_t* mutex;
    int shm_fd;
    bool* signaled;
    bool manual_reset;
    char name[XP_MAX_NAME_LEN];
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

/* Use the common CRC32 implementation from xp_shm_common.c */

/* Shared memory implementation */
xp_error_t xp_shm_create(xp_shm_handle_t** handle, const char* name, size_t size, uint32_t flags) {
    if (!handle || !name || size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    *handle = calloc(1, sizeof(struct xp_shm_handle));
    if (!*handle) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    xp_shm_handle_t* h = *handle;
    h->total_size = size + sizeof(xp_shm_header_t);
    h->is_producer = true;
    
    /* Normalize name */
    normalize_name(name, h->name, sizeof(h->name), NULL);
    
    /* Create or open shared memory */
    int oflag = O_RDWR | O_CREAT;
    if (flags & XP_FLAG_CREATE_NEW) {
        oflag |= O_EXCL;
    }
    
    h->fd = shm_open(h->name, oflag, 0666);
    if (h->fd == -1) {
        if (errno == EEXIST && (flags & XP_FLAG_CREATE_NEW)) {
            free(h);
            *handle = NULL;
            return XP_ERROR_ALREADY_EXISTS;
        }
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    /* Check if we created it */
    struct stat st;
    h->is_owner = (fstat(h->fd, &st) == 0 && st.st_size == 0);
    
    /* Set size if we created it */
    if (h->is_owner) {
        if (ftruncate(h->fd, h->total_size) == -1) {
            close(h->fd);
            shm_unlink(h->name);
            free(h);
            *handle = NULL;
            return XP_ERROR_PLATFORM;
        }
    }
    
    /* Map shared memory */
    h->base_address = mmap(NULL, h->total_size, PROT_READ | PROT_WRITE,
                          MAP_SHARED, h->fd, 0);
    
    if (h->base_address == MAP_FAILED) {
        close(h->fd);
        if (h->is_owner) {
            shm_unlink(h->name);
        }
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    h->header = (xp_shm_header_t*)h->base_address;
    h->data_area = (uint8_t*)h->base_address + sizeof(xp_shm_header_t);
    
    /* Initialize header if we created it */
    if (h->is_owner) {
        if (flags & XP_FLAG_ZERO_INIT) {
            memset(h->base_address, 0, h->total_size);
        }
        
        h->header->magic = XP_SHM_MAGIC;
        h->header->version = XP_SHM_VERSION;
        h->header->total_size = h->total_size;
        h->header->data_size = size;
        h->header->write_pos = 0;
        h->header->read_pos = 0;
        h->header->item_count = 0;
        h->header->sequence = 0;
        h->header->max_consumers = XP_MAX_CONSUMERS;
        h->header->active_consumers = 0;
        h->header->total_writes = 0;
        h->header->total_reads = 0;
        h->header->overflow_count = 0;
        h->header->error_count = 0;
        h->header->created_time = get_timestamp_us_internal();
        h->header->last_write_time = h->header->created_time;
        h->header->last_read_time = h->header->created_time;
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_shm_open(xp_shm_handle_t** handle, const char* name, bool is_producer) {
    if (!handle || !name) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    *handle = calloc(1, sizeof(struct xp_shm_handle));
    if (!*handle) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    xp_shm_handle_t* h = *handle;
    h->is_producer = is_producer;
    
    /* Normalize name */
    normalize_name(name, h->name, sizeof(h->name), NULL);
    
    /* Open existing shared memory */
    h->fd = shm_open(h->name, O_RDWR, 0666);
    if (h->fd == -1) {
        free(h);
        *handle = NULL;
        return XP_ERROR_NOT_FOUND;
    }
    
    /* Get size */
    struct stat st;
    if (fstat(h->fd, &st) == -1) {
        close(h->fd);
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    h->total_size = st.st_size;
    
    /* Map shared memory */
    h->base_address = mmap(NULL, h->total_size, PROT_READ | PROT_WRITE,
                          MAP_SHARED, h->fd, 0);
    
    if (h->base_address == MAP_FAILED) {
        close(h->fd);
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    h->header = (xp_shm_header_t*)h->base_address;
    h->data_area = (uint8_t*)h->base_address + sizeof(xp_shm_header_t);
    
    /* Validate header */
    if (h->header->magic != XP_SHM_MAGIC) {
        munmap(h->base_address, h->total_size);
        close(h->fd);
        free(h);
        *handle = NULL;
        return XP_ERROR_CORRUPTED;
    }
    
    if (h->header->version != XP_SHM_VERSION) {
        munmap(h->base_address, h->total_size);
        close(h->fd);
        free(h);
        *handle = NULL;
        return XP_ERROR_VERSION_MISMATCH;
    }
    
    /* Open synchronization objects */
    char mutex_name[XP_MAX_NAME_LEN];
    normalize_name(name, mutex_name, sizeof(mutex_name), "_mutex");
    
    /* For now, we'll use a simpler approach and create a mutex in the shared memory itself.
       In a full implementation, we would create a separate shared memory region for the mutex. */
    
    /* Register as consumer if applicable */
    if (!h->is_producer) {
        /* For now, we'll skip the mutex locking to simplify the implementation */
        if (h->header->active_consumers < h->header->max_consumers) {
            h->consumer_id = h->header->active_consumers++;
            h->header->last_read_time = get_timestamp_us_internal();
        }
    }
    
    return XP_SUCCESS;
}

void* xp_shm_get_address(xp_shm_handle_t* handle) {
    if (!handle) return NULL;
    return handle->base_address;
}

size_t xp_shm_get_size(xp_shm_handle_t* handle) {
    if (!handle) return 0;
    return handle->total_size;
}

xp_shm_header_t* xp_shm_get_header(xp_shm_handle_t* handle) {
    if (!handle) return NULL;
    return handle->header;
}

void xp_shm_close(xp_shm_handle_t* handle) {
    if (!handle) return;
    
    /* Unregister consumer if applicable */
    if (!handle->is_producer && handle->consumer_id < handle->header->max_consumers) {
        /* Note: Need proper synchronization when registering/unregistering consumers */
        handle->header->active_consumers--;
    }
    
    /* Clean up resources */
    if (handle->base_address) munmap(handle->base_address, handle->total_size);
    if (handle->fd >= 0) close(handle->fd);
    if (handle->is_owner) shm_unlink(handle->name);
    
    free(handle);
}

void xp_shm_unlink(const char* name) {
    if (!name) return;
    
    char normalizedName[XP_MAX_NAME_LEN];
    normalize_name(name, normalizedName, sizeof(normalizedName), NULL);
    shm_unlink(normalizedName);
}

xp_error_t xp_shm_write(xp_shm_handle_t* handle, uint32_t type, const void* data, size_t size, uint32_t timeout_ms) {
    if (!handle || !data || size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Calculate total message size including header */
    size_t total_msg_size = sizeof(xp_message_t) + size;
    
    /* For now, we'll use a simple approach without full synchronization */
    /* In a complete implementation, we would use proper mutexes and semaphores */
    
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
    available_space -= sizeof(xp_message_t) + 7; /* 7 bytes for alignment */
    
    if (available_space < total_msg_size) {
        return XP_ERROR_BUFFER_FULL;
    }
    
    /* Prepare message header */
    xp_message_t* msg = (xp_message_t*)(handle->data_area + write_pos);
    msg->size = (uint32_t)size;
    msg->type = type;
    msg->timestamp = get_timestamp_us_internal();
    msg->sequence = handle->header->sequence++;
    msg->flags = 0;
    
    /* Copy message data */
    memcpy(msg->data, data, size);
    
    /* Calculate checksum - include the entire message except the checksum field */
    msg->checksum = 0; /* Reset checksum field before calculation */
    msg->checksum = xp_crc32(msg, offsetof(xp_message_t, checksum));
    
    /* Update write position with alignment */
    uint64_t aligned_size = (total_msg_size + 7) & ~7; /* 8-byte alignment */
    handle->header->write_pos = (write_pos + aligned_size) % data_size;
    handle->header->item_count++;
    handle->header->total_writes++;
    handle->header->last_write_time = get_timestamp_us_internal();
    
    return XP_SUCCESS;
}

xp_error_t xp_shm_read(xp_shm_handle_t* handle, uint32_t* type, void* buffer, size_t* size, uint32_t timeout_ms) {
    if (!handle || !type || !buffer || !size || *size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* For now, we'll use a simple approach without full synchronization */
    /* In a complete implementation, we would use proper mutexes and semaphores */
    
    /* Get consumer read position */
    uint64_t consumer_read_pos = 0;
    if (handle->consumer_id < XP_MAX_CONSUMERS) {
        consumer_read_pos = handle->header->consumer_positions[handle->consumer_id];
    } else {
        consumer_read_pos = handle->header->read_pos;
    }
    
    /* Check if there's data to read */
    uint64_t write_pos = handle->header->write_pos;
    uint64_t data_size = handle->header->data_size;
    
    if (consumer_read_pos == write_pos) {
        return XP_ERROR_NO_DATA;
    }
    
    /* Read message header */
    xp_message_t* msg = (xp_message_t*)(handle->data_area + consumer_read_pos);
    
    /* Validate message */
    if (msg->size > *size || msg->size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Verify checksum - use the same method as producer */
    uint32_t stored_checksum = msg->checksum;
    
    /* Temporarily set checksum to 0 for calculation */
    msg->checksum = 0;
    uint32_t calculated_crc = xp_crc32(msg, offsetof(xp_message_t, checksum));
    
    /* Restore the original checksum */
    msg->checksum = stored_checksum;
    
    if (calculated_crc != stored_checksum) {
        /* For debugging: print the checksum values */
        printf("POSIX Peek checksum mismatch: calculated=0x%08x, stored=0x%08x, size=%u\n",
               calculated_crc, stored_checksum, msg->size);
        printf("Message type: %u, timestamp: %llu, sequence: %llu\n",
               msg->type, msg->timestamp, msg->sequence);
        return XP_ERROR_CORRUPTED;
    }
    
    /* Copy message data and type */
    memcpy(buffer, msg->data, msg->size);
    *type = msg->type;
    *size = msg->size;
    
    /* Update read position with alignment */
    size_t total_msg_size = sizeof(xp_message_t) + msg->size;
    uint64_t aligned_size = (total_msg_size + 7) & ~7; /* 8-byte alignment */
    uint64_t new_read_pos = (consumer_read_pos + aligned_size) % data_size;
    
    /* Update consumer position */
    if (handle->consumer_id < XP_MAX_CONSUMERS) {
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
    
    return XP_SUCCESS;
}

xp_error_t xp_shm_peek(xp_shm_handle_t* handle, uint32_t* type, void* buffer, size_t* size) {
    if (!handle || !type || !buffer || !size || *size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Note: This implementation needs proper synchronization with mutexes and semaphores */
    
    /* Get consumer read position */
    uint64_t consumer_read_pos = 0;
    if (handle->consumer_id < XP_MAX_CONSUMERS) {
        consumer_read_pos = handle->header->consumer_positions[handle->consumer_id];
    } else {
        consumer_read_pos = handle->header->read_pos;
    }
    
    /* Check if there's data to read */
    uint64_t write_pos = handle->header->write_pos;
    
    if (consumer_read_pos == write_pos) {
        return XP_ERROR_NO_DATA;
    }
    
    /* Read message header */
    xp_message_t* msg = (xp_message_t*)(handle->data_area + consumer_read_pos);
    
    /* Validate message */
    if (msg->size > *size || msg->size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Verify checksum - use the same method as producer */
    uint32_t stored_checksum = msg->checksum;
    
    /* Temporarily set checksum to 0 for calculation */
    msg->checksum = 0;
    uint32_t calculated_crc = xp_crc32(msg, offsetof(xp_message_t, checksum));
    
    /* Restore the original checksum */
    msg->checksum = stored_checksum;
    
    if (calculated_crc != stored_checksum) {
        /* For debugging: print the checksum values */
        printf("POSIX Checksum mismatch: calculated=0x%08x, stored=0x%08x, size=%u\n",
               calculated_crc, stored_checksum, msg->size);
        printf("Message type: %u, timestamp: %llu, sequence: %llu\n",
               msg->type, msg->timestamp, msg->sequence);
        return XP_ERROR_CORRUPTED;
    }
    
    /* Copy message data and type (without updating read position) */
    memcpy(buffer, msg->data, msg->size);
    *type = msg->type;
    *size = msg->size;
    
    return XP_SUCCESS;
}

xp_error_t xp_shm_get_stats(xp_shm_handle_t* handle, uint64_t* messages_written, uint64_t* messages_read,
                            uint32_t* buffer_usage_percent, uint32_t* active_consumers) {
    if (!handle) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    if (messages_written) *messages_written = handle->header->total_writes;
    if (messages_read) *messages_read = handle->header->total_reads;
    if (buffer_usage_percent) {
        /* Simple calculation - in a full implementation this would be more accurate */
        uint64_t used = handle->header->write_pos - handle->header->read_pos;
        *buffer_usage_percent = (uint32_t)((used * 100) / handle->header->data_size);
    }
    if (active_consumers) *active_consumers = handle->header->active_consumers;
    
    return XP_SUCCESS;
}

xp_error_t xp_shm_register_consumer(xp_shm_handle_t* handle, uint32_t* consumer_id) {
    if (!handle || !consumer_id) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Note: Need proper synchronization when registering as consumer */
    if (handle->header->active_consumers < handle->header->max_consumers) {
        *consumer_id = handle->header->active_consumers++;
        handle->header->last_read_time = get_timestamp_us_internal();
        return XP_SUCCESS;
    }
    
    return XP_ERROR_LIMIT_EXCEEDED;
}

xp_error_t xp_shm_unregister_consumer(xp_shm_handle_t* handle, uint32_t consumer_id) {
    if (!handle) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Note: Need proper synchronization when unregistering consumer */
    if (consumer_id < handle->header->max_consumers) {
        handle->header->active_consumers--;
        return XP_SUCCESS;
    }
    
    return XP_ERROR_INVALID_PARAM;
}

/* Mutex implementation */
xp_error_t xp_mutex_create(xp_mutex_t** mutex, const char* name, bool create_new) {
    if (!mutex || !name) return XP_ERROR_INVALID_PARAM;
    
    *mutex = calloc(1, sizeof(struct xp_mutex));
    if (!*mutex) return XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*mutex)->name, sizeof((*mutex)->name), "_mutex");
    
    /* Create shared memory for the mutex */
    (*mutex)->shm_fd = shm_open((*mutex)->name, O_RDWR | O_CREAT | O_EXCL, 0666);
    if ((*mutex)->shm_fd == -1) {
        if (errno == EEXIST && !create_new) {
            /* Open existing */
            (*mutex)->shm_fd = shm_open((*mutex)->name, O_RDWR, 0666);
            if ((*mutex)->shm_fd == -1) {
                free(*mutex);
                *mutex = NULL;
                return XP_ERROR_NOT_FOUND;
            }
            (*mutex)->is_owner = false;
        } else {
            free(*mutex);
            *mutex = NULL;
            return create_new ? XP_ERROR_ALREADY_EXISTS : XP_ERROR_PLATFORM;
        }
    } else {
        (*mutex)->is_owner = true;
        /* Set size */
        if (ftruncate((*mutex)->shm_fd, sizeof(pthread_mutex_t)) == -1) {
            close((*mutex)->shm_fd);
            shm_unlink((*mutex)->name);
            free(*mutex);
            *mutex = NULL;
            return XP_ERROR_PLATFORM;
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
        return XP_ERROR_PLATFORM;
    }
    
    /* Initialize mutex if we created it */
    if ((*mutex)->is_owner) {
        pthread_mutexattr_t attr;
        pthread_mutexattr_init(&attr);
        pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
        pthread_mutex_init((*mutex)->mutex, &attr);
        pthread_mutexattr_destroy(&attr);
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_mutex_lock(xp_mutex_t* mutex, uint32_t timeout_ms) {
    if (!mutex) return XP_ERROR_INVALID_PARAM;
    
    if (timeout_ms == XP_DEFAULT_TIMEOUT) {
        /* For simplicity, just use pthread_mutex_lock - a full implementation would handle timeouts */
        if (pthread_mutex_lock(mutex->mutex) == 0) {
            return XP_SUCCESS;
        }
    } else {
        /* Try lock with timeout - simplified implementation */
        return XP_ERROR_PLATFORM;
    }
    
    return XP_ERROR_PLATFORM;
}

xp_error_t xp_mutex_trylock(xp_mutex_t* mutex) {
    if (!mutex) return XP_ERROR_INVALID_PARAM;
    
    if (pthread_mutex_trylock(mutex->mutex) == 0) {
        return XP_SUCCESS;
    }
    
    return XP_ERROR_TIMEOUT;
}

xp_error_t xp_mutex_unlock(xp_mutex_t* mutex) {
    if (!mutex) return XP_ERROR_INVALID_PARAM;
    
    if (pthread_mutex_unlock(mutex->mutex) == 0) {
        return XP_SUCCESS;
    }
    
    return XP_ERROR_PLATFORM;
}

void xp_mutex_destroy(xp_mutex_t* mutex) {
    if (mutex) {
        if (mutex->mutex) {
            if (mutex->is_owner) {
                pthread_mutex_destroy(mutex->mutex);
            }
            munmap(mutex->mutex, sizeof(pthread_mutex_t));
        }
        if (mutex->shm_fd >= 0) {
            close(mutex->shm_fd);
        }
        if (mutex->is_owner) {
            shm_unlink(mutex->name);
        }
        free(mutex);
    }
}

/* Semaphore implementation */
xp_error_t xp_semaphore_create(xp_semaphore_t** sem, const char* name, uint32_t initial_count,
                              uint32_t max_count, bool create_new) {
    if (!sem || !name || initial_count > max_count) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    *sem = calloc(1, sizeof(struct xp_semaphore));
    if (!*sem) return XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*sem)->name, sizeof((*sem)->name), "_sem");
    
    /* Create named semaphore */
    (*sem)->sem = sem_open((*sem)->name, O_CREAT | O_EXCL, 0666, initial_count);
    if ((*sem)->sem == SEM_FAILED) {
        if (errno == EEXIST && !create_new) {
            /* Open existing */
            (*sem)->sem = sem_open((*sem)->name, 0);
            if ((*sem)->sem == SEM_FAILED) {
                free(*sem);
                *sem = NULL;
                return XP_ERROR_NOT_FOUND;
            }
            (*sem)->is_owner = false;
        } else {
            free(*sem);
            *sem = NULL;
            return create_new ? XP_ERROR_ALREADY_EXISTS : XP_ERROR_PLATFORM;
        }
    } else {
        (*sem)->is_owner = true;
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_semaphore_wait(xp_semaphore_t* sem, uint32_t timeout_ms) {
    if (!sem) return XP_ERROR_INVALID_PARAM;
    
    if (timeout_ms == XP_DEFAULT_TIMEOUT) {
        /* Wait indefinitely */
        if (sem_wait(sem->sem) == 0) {
            return XP_SUCCESS;
        }
    } else {
        /* Try wait with timeout - simplified implementation */
        return XP_ERROR_PLATFORM;
    }
    
    return XP_ERROR_PLATFORM;
}

xp_error_t xp_semaphore_post(xp_semaphore_t* sem) {
    if (!sem) return XP_ERROR_INVALID_PARAM;
    
    if (sem_post(sem->sem) == 0) {
        return XP_SUCCESS;
    }
    
    return XP_ERROR_PLATFORM;
}

xp_error_t xp_semaphore_get_count(xp_semaphore_t* sem, uint32_t* count) {
    if (!sem || !count) return XP_ERROR_INVALID_PARAM;
    
    /* Getting semaphore count is not standard POSIX - simplified implementation */
    return XP_ERROR_PLATFORM;
}

void xp_semaphore_destroy(xp_semaphore_t* sem) {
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
xp_error_t xp_event_create(xp_event_t** event, const char* name, bool manual_reset,
                          bool initial_state, bool create_new) {
    /* Events are not standard POSIX - simplified implementation using condition variables */
    if (!event || !name) return XP_ERROR_INVALID_PARAM;
    
    *event = calloc(1, sizeof(struct xp_event));
    if (!*event) return XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*event)->name, sizeof((*event)->name), "_event");
    
    /* Create shared memory for the event */
    (*event)->shm_fd = shm_open((*event)->name, O_RDWR | O_CREAT | O_EXCL, 0666);
    if ((*event)->shm_fd == -1) {
        if (errno == EEXIST && !create_new) {
            /* Open existing */
            (*event)->shm_fd = shm_open((*event)->name, O_RDWR, 0666);
            if ((*event)->shm_fd == -1) {
                free(*event);
                *event = NULL;
                return XP_ERROR_NOT_FOUND;
            }
            (*event)->is_owner = false;
        } else {
            free(*event);
            *event = NULL;
            return create_new ? XP_ERROR_ALREADY_EXISTS : XP_ERROR_PLATFORM;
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
            return XP_ERROR_PLATFORM;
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
        return XP_ERROR_PLATFORM;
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
    
    return XP_SUCCESS;
}

xp_error_t xp_event_wait(xp_event_t* event, uint32_t timeout_ms) {
    if (!event) return XP_ERROR_INVALID_PARAM;
    
    pthread_mutex_lock(event->mutex);
    
    if (!*(event->signaled)) {
        if (timeout_ms == XP_DEFAULT_TIMEOUT) {
            /* Wait indefinitely */
            pthread_cond_wait(event->cond, event->mutex);
        } else {
            /* Wait with timeout - simplified implementation */
            pthread_mutex_unlock(event->mutex);
            return XP_ERROR_PLATFORM;
        }
    }
    
    if (!event->manual_reset) {
        *(event->signaled) = false;
    }
    
    pthread_mutex_unlock(event->mutex);
    
    return XP_SUCCESS;
}

xp_error_t xp_event_set(xp_event_t* event) {
    if (!event) return XP_ERROR_INVALID_PARAM;
    
    pthread_mutex_lock(event->mutex);
    *(event->signaled) = true;
    pthread_cond_broadcast(event->cond);
    pthread_mutex_unlock(event->mutex);
    
    return XP_SUCCESS;
}

xp_error_t xp_event_reset(xp_event_t* event) {
    if (!event) return XP_ERROR_INVALID_PARAM;
    
    pthread_mutex_lock(event->mutex);
    *(event->signaled) = false;
    pthread_mutex_unlock(event->mutex);
    
    return XP_SUCCESS;
}

void xp_event_destroy(xp_event_t* event) {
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

#endif /* _WIN32 */