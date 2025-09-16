/**
 * @file spm_xp_shm.h
 * @brief Cross-platform shared memory library
 * @author Kilo Code
 * @version 1.0.0
 * 
 * This library provides a unified API for shared memory operations
 * across Windows (MinGW/Cygwin/MSVC) and Linux platforms.
 */

#ifndef XPLATFORM_SHM_H
#define XPLATFORM_SHM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Platform detection */
#if defined(_WIN32) || defined(__WIN32__)
    #define SPM_XP_WINDOWS 1
    #if defined(__CYGWIN__)
        #define SPM_XP_CYGWIN 1
    #elif defined(__MINGW32__)
        #define SPM_XP_MINGW 1
    #endif
#elif defined(__CYGWIN__)
    #define SPM_XP_LINUX 1
    #define SPM_XP_CYGWIN 1
#elif defined(__MINGW32__)
    #define SPM_XP_LINUX 1
    #define SPM_XP_MINGW 1
#elif defined(__linux__)
    #define SPM_XP_LINUX 1
#elif defined(__APPLE__)
    #define SPM_XP_MACOS 1
#else
    #error "Unsupported platform"
#endif

/* Export/Import macros */
#if defined(SPM_XP_WINDOWS)
    #if defined(SPM_XP_CYGWIN) || defined(SPM_XP_MINGW)
        #define SPM_XP_API __attribute__((visibility("default")))
    #elif defined(SPM_XP_SHM_EXPORTS)
        #define SPM_XP_API __declspec(dllexport)
    #else
        #define SPM_XP_API __declspec(dllimport)
    #endif
#else
    #define SPM_XP_API __attribute__((visibility("default")))
#endif

/* Constants */
#define SPM_XP_SHM_MAGIC        0x58504D43  /* 'XPMC' */
#define SPM_XP_SHM_VERSION      0x00010000  /* 1.0.0 */
#define SPM_XP_SHM_VERSION_MAJOR 1
#define SPM_XP_SHM_VERSION_MINOR 0
#define SPM_XP_SHM_VERSION_PATCH 0
#define SPM_XP_SHM_PROTOCOL_VERSION 1
#define SPM_XP_MAX_NAME_LEN     256
#define SPM_XP_MAX_CONSUMERS    32
#define SPM_XP_DEFAULT_TIMEOUT  1000        /* milliseconds */

/* Error codes */
typedef enum {
    SPM_XP_SUCCESS = 0,
    SPM_XP_ERROR_INVALID_PARAM = -1,
    SPM_XP_ERROR_NOT_FOUND = -2,
    SPM_XP_ERROR_ACCESS_DENIED = -3,
    SPM_XP_ERROR_OUT_OF_MEMORY = -4,
    SPM_XP_ERROR_TIMEOUT = -5,
    SPM_XP_ERROR_ALREADY_EXISTS = -6,
    SPM_XP_ERROR_PLATFORM = -7,
    SPM_XP_ERROR_VERSION_MISMATCH = -8,
    SPM_XP_ERROR_CORRUPTED = -9,
    SPM_XP_ERROR_BUFFER_FULL = -10,
    SPM_XP_ERROR_NO_DATA = -11,
    SPM_XP_ERROR_NOT_INITIALIZED = -12,
    SPM_XP_ERROR_LIMIT_EXCEEDED = -13
} spm_xp_error_t;

/* Flags for shared memory creation */
typedef enum {
    SPM_XP_FLAG_NONE = 0,
    SPM_XP_FLAG_CREATE_NEW = 1 << 0,     /* Fail if already exists */
    SPM_XP_FLAG_PERSISTENT = 1 << 1,     /* Keep alive after creator exits */
    SPM_XP_FLAG_LARGE_PAGES = 1 << 2,    /* Use large/huge pages if available */
    SPM_XP_FLAG_ZERO_INIT = 1 << 3,      /* Zero-initialize memory */
    SPM_XP_FLAG_EXCLUSIVE = 1 << 4       /* Exclusive access */
} spm_xp_flags_t;

/* Shared memory header structure */
typedef struct {
    uint32_t magic;                   /* Magic number for validation */
    uint32_t version;                 /* Version number */
    uint64_t total_size;              /* Total size of shared memory */
    uint64_t data_size;               /* Size of data area */
    
    /* Ring buffer management */
    volatile uint64_t write_pos;      /* Write position */
    volatile uint64_t read_pos;       /* Read position (slowest consumer) */
    volatile uint64_t item_count;     /* Number of items in buffer */
    volatile uint32_t sequence;       /* Sequence number */
    
    /* Consumer tracking for SPMC */
    uint32_t max_consumers;           /* Maximum number of consumers */
    volatile uint32_t active_consumers;  /* Active consumer count */
    volatile uint64_t consumer_positions[SPM_XP_MAX_CONSUMERS];  /* Per-consumer read positions */
    volatile uint32_t consumer_ids[SPM_XP_MAX_CONSUMERS];        /* Consumer IDs */
    
    /* Statistics */
    volatile uint64_t total_writes;   /* Total messages written */
    volatile uint64_t total_reads;    /* Total messages read */
    volatile uint32_t overflow_count; /* Buffer overflow count */
    volatile uint32_t error_count;    /* Error count */
    
    /* Timestamps */
    uint64_t created_time;            /* Creation timestamp */
    volatile uint64_t last_write_time;   /* Last write timestamp */
    volatile uint64_t last_read_time;    /* Last read timestamp */
    
    /* Reserved for future use */
    uint8_t reserved[128];
} spm_xp_shm_header_t;

/* Message structure for ring buffer */
typedef struct {
    uint32_t size;                    /* Message size */
    uint32_t type;                    /* Message type */
    uint64_t timestamp;               /* Timestamp */
    uint64_t sequence;                /* Sequence number */
    uint32_t checksum;                /* CRC32 checksum */
    uint32_t flags;                   /* Message flags */
    uint8_t data[];                   /* Actual data */
} spm_xp_message_t;

/* Opaque handle types */
typedef struct spm_xp_shm_handle spm_xp_shm_handle_t;
typedef struct spm_xp_mutex spm_xp_mutex_t;
typedef struct spm_xp_semaphore spm_xp_semaphore_t;
typedef struct spm_xp_event spm_xp_event_t;

/* Shared memory operations */
SPM_XP_API spm_xp_error_t spm_xp_shm_create(
    spm_xp_shm_handle_t** handle,
    const char* name,
    size_t size,
    uint32_t flags
);

SPM_XP_API spm_xp_error_t spm_xp_shm_open(
    spm_xp_shm_handle_t** handle,
    const char* name,
    bool is_producer
);

SPM_XP_API void* spm_xp_shm_get_address(spm_xp_shm_handle_t* handle);
SPM_XP_API size_t spm_xp_shm_get_size(spm_xp_shm_handle_t* handle);
SPM_XP_API spm_xp_shm_header_t* spm_xp_shm_get_header(spm_xp_shm_handle_t* handle);
SPM_XP_API void* spm_xp_shm_get_ptr(spm_xp_shm_handle_t* handle, size_t* size);

SPM_XP_API void spm_xp_shm_close(spm_xp_shm_handle_t* handle);
SPM_XP_API void spm_xp_shm_unlink(const char* name);
SPM_XP_API spm_xp_error_t spm_xp_shm_expand(spm_xp_shm_handle_t* handle, size_t new_size);

/* Ring buffer operations */
SPM_XP_API spm_xp_error_t spm_xp_shm_write(
    spm_xp_shm_handle_t* handle,
    uint32_t type,
    const void* data,
    size_t size,
    uint32_t timeout_ms
);

SPM_XP_API spm_xp_error_t spm_xp_shm_read(
    spm_xp_shm_handle_t* handle,
    uint32_t* type,
    void* buffer,
    size_t* size,
    uint32_t timeout_ms
);

SPM_XP_API spm_xp_error_t spm_xp_shm_peek(
    spm_xp_shm_handle_t* handle,
    uint32_t* type,
    void* buffer,
    size_t* size
);

/* Consumer management */
SPM_XP_API spm_xp_error_t spm_xp_shm_register_consumer(
    spm_xp_shm_handle_t* handle,
    uint32_t* consumer_id
);

SPM_XP_API spm_xp_error_t spm_xp_shm_unregister_consumer(
    spm_xp_shm_handle_t* handle,
    uint32_t consumer_id
);

/* Synchronization primitives */
SPM_XP_API spm_xp_error_t spm_xp_mutex_create(
    spm_xp_mutex_t** mutex,
    const char* name,
    bool create_new
);

SPM_XP_API spm_xp_error_t spm_xp_mutex_lock(spm_xp_mutex_t* mutex, uint32_t timeout_ms);
SPM_XP_API spm_xp_error_t spm_xp_mutex_trylock(spm_xp_mutex_t* mutex);
SPM_XP_API spm_xp_error_t spm_xp_mutex_unlock(spm_xp_mutex_t* mutex);
SPM_XP_API void spm_xp_mutex_destroy(spm_xp_mutex_t* mutex);

SPM_XP_API spm_xp_error_t spm_xp_semaphore_create(
    spm_xp_semaphore_t** sem,
    const char* name,
    uint32_t initial_count,
    uint32_t max_count,
    bool create_new
);

SPM_XP_API spm_xp_error_t spm_xp_semaphore_wait(spm_xp_semaphore_t* sem, uint32_t timeout_ms);
SPM_XP_API spm_xp_error_t spm_xp_semaphore_post(spm_xp_semaphore_t* sem);
SPM_XP_API spm_xp_error_t spm_xp_semaphore_get_count(spm_xp_semaphore_t* sem, uint32_t* count);
SPM_XP_API void spm_xp_semaphore_destroy(spm_xp_semaphore_t* sem);

SPM_XP_API spm_xp_error_t spm_xp_event_create(
    spm_xp_event_t** event,
    const char* name,
    bool manual_reset,
    bool initial_state,
    bool create_new
);

SPM_XP_API spm_xp_error_t spm_xp_event_wait(spm_xp_event_t* event, uint32_t timeout_ms);
SPM_XP_API spm_xp_error_t spm_xp_event_set(spm_xp_event_t* event);
SPM_XP_API spm_xp_error_t spm_xp_event_reset(spm_xp_event_t* event);
SPM_XP_API void spm_xp_event_destroy(spm_xp_event_t* event);

/* Statistics and monitoring */
SPM_XP_API spm_xp_error_t spm_xp_shm_get_stats(
    spm_xp_shm_handle_t* handle,
    uint64_t* messages_written,
    uint64_t* messages_read,
    uint32_t* buffer_usage_percent,
    uint32_t* active_consumers
);

/* Utility functions */
SPM_XP_API const char* spm_xp_error_string(spm_xp_error_t error);
SPM_XP_API uint64_t spm_xp_get_timestamp_us(void);
SPM_XP_API uint32_t spm_xp_crc32(const void* data, size_t size);
SPM_XP_API void spm_xp_sleep_ms(uint32_t milliseconds);

/* Advanced features */
SPM_XP_API spm_xp_error_t spm_xp_shm_set_affinity(spm_xp_shm_handle_t* handle, int cpu_core);
SPM_XP_API spm_xp_error_t spm_xp_shm_flush(spm_xp_shm_handle_t* handle);
SPM_XP_API spm_xp_error_t spm_xp_shm_reset(spm_xp_shm_handle_t* handle);

#ifdef __cplusplus
}
#endif

#endif /* XPLATFORM_SHM_H */