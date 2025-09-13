/**
 * @file xplatform_shm.h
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
    #define XP_WINDOWS 1
    #if defined(__CYGWIN__)
        #define XP_CYGWIN 1
    #elif defined(__MINGW32__)
        #define XP_MINGW 1
    #endif
#elif defined(__CYGWIN__)
    #define XP_LINUX 1
    #define XP_CYGWIN 1
#elif defined(__MINGW32__)
    #define XP_LINUX 1
    #define XP_MINGW 1
#elif defined(__linux__)
    #define XP_LINUX 1
#elif defined(__APPLE__)
    #define XP_MACOS 1
#else
    #error "Unsupported platform"
#endif

/* Export/Import macros */
#if defined(XP_WINDOWS)
    #if defined(XP_CYGWIN) || defined(XP_MINGW)
        #define XP_API __attribute__((visibility("default")))
    #elif defined(XP_SHM_EXPORTS)
        #define XP_API __declspec(dllexport)
    #else
        #define XP_API __declspec(dllimport)
    #endif
#else
    #define XP_API __attribute__((visibility("default")))
#endif

/* Constants */
#define XP_SHM_MAGIC        0x58504D43  /* 'XPMC' */
#define XP_SHM_VERSION      0x00010000  /* 1.0.0 */
#define XP_SHM_VERSION_MAJOR 1
#define XP_SHM_VERSION_MINOR 0
#define XP_SHM_VERSION_PATCH 0
#define XP_SHM_PROTOCOL_VERSION 1
#define XP_MAX_NAME_LEN     256
#define XP_MAX_CONSUMERS    32
#define XP_DEFAULT_TIMEOUT  1000        /* milliseconds */

/* Error codes */
typedef enum {
    XP_SUCCESS = 0,
    XP_ERROR_INVALID_PARAM = -1,
    XP_ERROR_NOT_FOUND = -2,
    XP_ERROR_ACCESS_DENIED = -3,
    XP_ERROR_OUT_OF_MEMORY = -4,
    XP_ERROR_TIMEOUT = -5,
    XP_ERROR_ALREADY_EXISTS = -6,
    XP_ERROR_PLATFORM = -7,
    XP_ERROR_VERSION_MISMATCH = -8,
    XP_ERROR_CORRUPTED = -9,
    XP_ERROR_BUFFER_FULL = -10,
    XP_ERROR_NO_DATA = -11,
    XP_ERROR_NOT_INITIALIZED = -12,
    XP_ERROR_LIMIT_EXCEEDED = -13
} xp_error_t;

/* Flags for shared memory creation */
typedef enum {
    XP_FLAG_NONE = 0,
    XP_FLAG_CREATE_NEW = 1 << 0,     /* Fail if already exists */
    XP_FLAG_PERSISTENT = 1 << 1,     /* Keep alive after creator exits */
    XP_FLAG_LARGE_PAGES = 1 << 2,    /* Use large/huge pages if available */
    XP_FLAG_ZERO_INIT = 1 << 3,      /* Zero-initialize memory */
    XP_FLAG_EXCLUSIVE = 1 << 4       /* Exclusive access */
} xp_flags_t;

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
    volatile uint64_t consumer_positions[XP_MAX_CONSUMERS];  /* Per-consumer read positions */
    volatile uint32_t consumer_ids[XP_MAX_CONSUMERS];        /* Consumer IDs */
    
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
} xp_shm_header_t;

/* Message structure for ring buffer */
typedef struct {
    uint32_t size;                    /* Message size */
    uint32_t type;                    /* Message type */
    uint64_t timestamp;               /* Timestamp */
    uint64_t sequence;                /* Sequence number */
    uint32_t checksum;                /* CRC32 checksum */
    uint32_t flags;                   /* Message flags */
    uint8_t data[];                   /* Actual data */
} xp_message_t;

/* Opaque handle types */
typedef struct xp_shm_handle xp_shm_handle_t;
typedef struct xp_mutex xp_mutex_t;
typedef struct xp_semaphore xp_semaphore_t;
typedef struct xp_event xp_event_t;

/* Shared memory operations */
XP_API xp_error_t xp_shm_create(
    xp_shm_handle_t** handle,
    const char* name,
    size_t size,
    uint32_t flags
);

XP_API xp_error_t xp_shm_open(
    xp_shm_handle_t** handle,
    const char* name,
    bool is_producer
);

XP_API void* xp_shm_get_address(xp_shm_handle_t* handle);
XP_API size_t xp_shm_get_size(xp_shm_handle_t* handle);
XP_API xp_shm_header_t* xp_shm_get_header(xp_shm_handle_t* handle);
XP_API void* xp_shm_get_ptr(xp_shm_handle_t* handle, size_t* size);

XP_API void xp_shm_close(xp_shm_handle_t* handle);
XP_API void xp_shm_unlink(const char* name);
XP_API xp_error_t xp_shm_expand(xp_shm_handle_t* handle, size_t new_size);

/* Ring buffer operations */
XP_API xp_error_t xp_shm_write(
    xp_shm_handle_t* handle,
    uint32_t type,
    const void* data,
    size_t size,
    uint32_t timeout_ms
);

XP_API xp_error_t xp_shm_read(
    xp_shm_handle_t* handle,
    uint32_t* type,
    void* buffer,
    size_t* size,
    uint32_t timeout_ms
);

XP_API xp_error_t xp_shm_peek(
    xp_shm_handle_t* handle,
    uint32_t* type,
    void* buffer,
    size_t* size
);

/* Consumer management */
XP_API xp_error_t xp_shm_register_consumer(
    xp_shm_handle_t* handle,
    uint32_t* consumer_id
);

XP_API xp_error_t xp_shm_unregister_consumer(
    xp_shm_handle_t* handle,
    uint32_t consumer_id
);

/* Synchronization primitives */
XP_API xp_error_t xp_mutex_create(
    xp_mutex_t** mutex,
    const char* name,
    bool create_new
);

XP_API xp_error_t xp_mutex_lock(xp_mutex_t* mutex, uint32_t timeout_ms);
XP_API xp_error_t xp_mutex_trylock(xp_mutex_t* mutex);
XP_API xp_error_t xp_mutex_unlock(xp_mutex_t* mutex);
XP_API void xp_mutex_destroy(xp_mutex_t* mutex);

XP_API xp_error_t xp_semaphore_create(
    xp_semaphore_t** sem,
    const char* name,
    uint32_t initial_count,
    uint32_t max_count,
    bool create_new
);

XP_API xp_error_t xp_semaphore_wait(xp_semaphore_t* sem, uint32_t timeout_ms);
XP_API xp_error_t xp_semaphore_post(xp_semaphore_t* sem);
XP_API xp_error_t xp_semaphore_get_count(xp_semaphore_t* sem, uint32_t* count);
XP_API void xp_semaphore_destroy(xp_semaphore_t* sem);

XP_API xp_error_t xp_event_create(
    xp_event_t** event,
    const char* name,
    bool manual_reset,
    bool initial_state,
    bool create_new
);

XP_API xp_error_t xp_event_wait(xp_event_t* event, uint32_t timeout_ms);
XP_API xp_error_t xp_event_set(xp_event_t* event);
XP_API xp_error_t xp_event_reset(xp_event_t* event);
XP_API void xp_event_destroy(xp_event_t* event);

/* Statistics and monitoring */
XP_API xp_error_t xp_shm_get_stats(
    xp_shm_handle_t* handle,
    uint64_t* messages_written,
    uint64_t* messages_read,
    uint32_t* buffer_usage_percent,
    uint32_t* active_consumers
);

/* Utility functions */
XP_API const char* xp_error_string(xp_error_t error);
XP_API uint64_t xp_get_timestamp_us(void);
XP_API uint32_t xp_crc32(const void* data, size_t size);
XP_API void xp_sleep_ms(uint32_t milliseconds);

/* Advanced features */
XP_API xp_error_t xp_shm_set_affinity(xp_shm_handle_t* handle, int cpu_core);
XP_API xp_error_t xp_shm_flush(xp_shm_handle_t* handle);
XP_API xp_error_t xp_shm_reset(xp_shm_handle_t* handle);

#ifdef __cplusplus
}
#endif

#endif /* XPLATFORM_SHM_H */