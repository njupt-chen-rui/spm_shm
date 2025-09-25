/* src/spm_ip_shm.c
 *
 * Implementation of shared memory manager per include/spm_ip_shm.h and design doc.
 */

/* Ensure SPM_XP_SHM_EXPORTS is defined when building the library on Windows so
 * functions are exported (dllexport) rather than imported (dllimport). If the
 * build system already defines this macro, this has no effect.
 */
#ifdef _WIN32
#  ifndef SPM_XP_SHM_EXPORTS
#    define SPM_XP_SHM_EXPORTS
#  endif
#endif

#include "spm_ip_shm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>
#ifndef _WIN32
#include <stdatomic.h>
#else
/* Minimal Windows compatibility layer for atomic operations used by this file.
 * We avoid requiring a C11 stdatomic.h on MSVC by mapping the small subset
 * of atomic operations used to Interlocked* APIs.
 */
#include <windows.h>
#include <intrin.h>
#include <stdint.h>

typedef volatile LONG atomic_uint;
 
/* Note: signatures mirror the subset usage in this file */
static inline int atomic_compare_exchange_weak(atomic_uint* obj, uint32_t* expected, uint32_t desired) {
    LONG orig = InterlockedCompareExchange((volatile LONG*)obj, (LONG)desired, (LONG)(*expected));
    if (orig == (LONG)(*expected)) return 1;
    *expected = (uint32_t)orig;
    return 0;
}
/* Provide a strong variant that maps to the weak implementation for MSVC */
static inline int atomic_compare_exchange_strong(atomic_uint* obj, uint32_t* expected, uint32_t desired) {
    return atomic_compare_exchange_weak(obj, expected, desired);
}
static inline void atomic_store(atomic_uint* obj, uint32_t val) {
    InterlockedExchange((volatile LONG*)obj, (LONG)val);
}
static inline uint32_t atomic_load(atomic_uint* obj) {
    return (uint32_t)InterlockedCompareExchange((volatile LONG*)obj, 0, 0);
}
static inline uint32_t atomic_fetch_add(atomic_uint* obj, uint32_t v) {
    return (uint32_t)InterlockedExchangeAdd((volatile LONG*)obj, (LONG)v);
}
static inline uint32_t atomic_fetch_sub(atomic_uint* obj, uint32_t v) {
    return (uint32_t)InterlockedExchangeAdd((volatile LONG*)obj, -((LONG)v));
}
static inline uint32_t atomic_exchange(atomic_uint* obj, uint32_t v) {
    return (uint32_t)InterlockedExchange((volatile LONG*)obj, (LONG)v);
}
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/syscall.h>
#include <linux/futex.h>
#include <semaphore.h>
#include <pthread.h>
#endif

#define SPM_IP_MAGIC_NUMBER 0x534D5049u
#define SPM_IP_VERSION_MAJOR 1
#define SPM_IP_VERSION_MINOR 0
#define SPM_IP_MIN_ALLOC_GRANULARITY 64
#define SPM_IP_MIN_ALIGNMENT 8
#define SPM_IP_MIN_BLOCK_SIZE 128

/* metadata header (matches design) */
struct spm_ip_metadata_header {
    uint32_t magic;
    uint16_t version_major;
    uint16_t version_minor;
    uint32_t checksum;
    uint64_t create_time;
    uint64_t total_size;
    uint64_t metadata_size;
    uint64_t data_offset;
    uint64_t free_size;
    uint64_t allocated_size;
    uint64_t alloc_count;
    uint64_t free_list_head;
    uint32_t name_index_size;
    uint32_t name_index_count;
    uint32_t name_index_capacity;
    uint32_t name_bucket_count;
    uint64_t name_index_offset;
    uint32_t sync_obj_count;
    uint32_t sync_obj_capacity;
    uint64_t sync_obj_offset;
    uint32_t platform_id;
    uint32_t page_size;
    uint64_t reserved;
};

/* block header/footer */
struct spm_ip_block_header {
    uint64_t size;
    uint32_t flags;
    uint32_t checksum;
    uint64_t prev_offset;
    uint64_t next_offset;
};

struct spm_ip_block_footer {
    uint64_t size;
    uint32_t flags;
    uint32_t checksum;
};

/* hash bucket & node */
struct spm_ip_hash_bucket {
    uint64_t head_offset;
    uint32_t count;
    uint32_t lock;
};

struct spm_ip_hash_node {
    uint64_t next_offset;
    uint32_t name_length;
    uint32_t checksum;
    uint64_t data_offset;
    /* flexible array for name follows */
};

/* sync object dir entry */
struct spm_ip_sync_object_entry {
    uint32_t type;
    uint32_t name_length;
    uint64_t object_offset;
    /* name follows */
};

/* manager structure (opaque to callers) */
struct spm_ip_shm_mgr {
    void* base_address;
    size_t size;
#ifdef _WIN32
    HANDLE platform_handle;
#else
    int fd;
#endif
    struct spm_ip_metadata_header* metadata;
    /* simple global lock stored in metadata area at fixed offset after header */
    uint32_t* global_lock;
    struct spm_ip_hash_bucket* name_buckets;
    void* name_nodes_area;
    void* sync_obj_area;
};

/* helpers */
static inline size_t align_up(size_t v, size_t a) { return (v + (a-1)) & ~(a-1); }

static spm_ip_shm_offset_t ptr_to_offset(spm_ip_shm_mgr_t* mgr, const void* p) {
    if (p == NULL) return 0;
    return (spm_ip_shm_offset_t)((uintptr_t)p - (uintptr_t)mgr->base_address);
}

static void* offset_to_ptr(spm_ip_shm_mgr_t* mgr, const spm_ip_shm_offset_t off) {
    if (off == 0) return NULL;
    if (off >= mgr->size) return NULL;
    return (void*)((uintptr_t)mgr->base_address + off);
}

static uint32_t calculate_checksum_bytes(const void* ptr, size_t len) {
    const uint8_t* p = (const uint8_t*)ptr;
    uint32_t s = 0;
    for (size_t i=0;i<len;i++) s = s*31 + p[i];
    return s;
}

static uint32_t spm_ip_hash_name(const char* name, size_t length) {
    uint32_t hash = 2166136261u;
    for (size_t i=0;i<length;i++) {
        hash ^= (uint8_t)name[i];
        hash *= 16777619u;
    }
    return hash;
}

/* Name normalization support
 *
 * Provide a small helper to convert a user-supplied canonical name into a
 * platform-acceptable name for OS-level named objects (shared memory,
 * semaphores, events, etc.).  The normalization aims to make a single
 * logical name usable on both POSIX and Windows:
 *
 * - POSIX: ensure name starts with '/' and does not contain additional '/'
 *          characters (replace with '_').
 * - Windows: avoid '/' characters (replace with '_').
 *
 * The function is conservative and maps path-like characters to '_' so that
 * names like "my/app:channel" can be used cross-platform.
 */
#define SPM_IP_MAX_NAME_LEN 255

static bool spm_ip_normalize_name(const char* name, char* out, size_t outlen) {
    if (!name || !out || outlen == 0) return false;
    size_t in_len = strlen(name);
    if (in_len == 0) return false;
    /* Enforce maximum length (leave room for null terminator) */
    if (in_len + 2 > outlen) {
        /* allow for possible leading '/' on POSIX */
        return false;
    }

#ifdef _WIN32
    /* Windows: replace '/' and '\\' with '_' and copy as-is otherwise.
     * Do not add any prefix so caller can opt-in to "Global\" if desired.
     */
    size_t j = 0;
    for (size_t i = 0; i < in_len && j + 1 < outlen; ++i) {
        char c = name[i];
        if (c == '/' || c == '\\') {
            out[j++] = '_';
        } else {
            out[j++] = c;
        }
    }
    out[j] = '\0';
    return true;
#else
    /* POSIX: name must start with '/' and must not contain additional '/' */
    size_t j = 0;
    if (name[0] != '/') {
        /* prepend '/' */
        if (j + 1 >= outlen) return false;
        out[j++] = '/';
    }
    for (size_t i = 0; i < in_len && j + 1 < outlen; ++i) {
        char c = name[i];
        if (c == '/' || c == '\\') {
            /* replace path separators with '_' to make a single-segment name */
            out[j++] = '_';
        } else {
            out[j++] = c;
        }
    }
    out[j] = '\0';
    return true;
#endif
}

/* simple platform specific wait/wake */
#ifndef _WIN32
static void platform_specific_wait(volatile uint32_t* addr, uint32_t val) {
    syscall(SYS_futex, addr, FUTEX_WAIT, val, NULL, NULL, 0);
}
static void platform_specific_wake(volatile uint32_t* addr, int count) {
    syscall(SYS_futex, addr, FUTEX_WAKE, count, NULL, NULL, 0);
}
#else
static void platform_specific_wait(volatile uint32_t* addr, uint32_t val) {
    /* Fallback wait for Windows when WaitOnAddress is unavailable at link time.
     * This is a conservative implementation using sleep polling to avoid
     * depending on newer synchronization import libraries.
     */
    while (atomic_load((atomic_uint*)addr) == val) {
        Sleep(1);
    }
}
static void platform_specific_wake(volatile uint32_t* addr, int count) {
    /* No-op fallback: polling waiters will observe the changed value.
     * A more efficient implementation could use event objects per-bucket.
     */
    (void)addr; (void)count;
}
#endif

/* global lock helpers (global_lock is stored in shared memory) */
static void acquire_global_lock(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->global_lock) return;
    uint32_t expected = 0;
    while (!atomic_compare_exchange_weak((atomic_uint*)mgr->global_lock, &expected, 1)) {
        expected = 0;
        //fprintf(stderr, "Wait global lock %lu %d offset %lu\n", mgr->global_lock , atomic_load((atomic_uint*)mgr->global_lock), ptr_to_offset(mgr, mgr->global_lock));
        platform_specific_wait(mgr->global_lock, 1);
    }
    //fprintf(stderr, "Acuqire global lock %lu %d offset %lu\n", mgr->global_lock , atomic_load((atomic_uint*)mgr->global_lock), ptr_to_offset(mgr, mgr->global_lock));
}
static void release_global_lock(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->global_lock) return;
    atomic_store((atomic_uint*)mgr->global_lock, 0);
    platform_specific_wake(mgr->global_lock, 1);
    //fprintf(stderr, "Releasing global lock %lu %d offset %lu\n", mgr->global_lock , atomic_load((atomic_uint*)mgr->global_lock), ptr_to_offset(mgr, mgr->global_lock));
}

/* bucket lock helpers: each bucket has a small uint32_t lock field */
static void bucket_lock(spm_ip_shm_mgr_t* mgr, struct spm_ip_hash_bucket* b) {
    if (!b) return;
    uint32_t expected = 0;
    while (!atomic_compare_exchange_weak((atomic_uint*)&b->lock, &expected, 1)) {
        expected = 0;
        platform_specific_wait(&b->lock, 1);
    }
    /* If rehashing is in progress, back off and retry */
    if (mgr && (mgr->metadata->reserved & 1ULL)) {
        /* release and wait briefly */
        atomic_store((atomic_uint*)&b->lock, 0);
        platform_specific_wake(&b->lock, 1);
#ifdef _WIN32
        Sleep(1);
#else
        struct timespec ts = {0, 1000000};
        nanosleep(&ts, NULL);
#endif
        /* retry recursively */
        bucket_lock(mgr, b);
    }
}
static void bucket_unlock(struct spm_ip_hash_bucket* b) {
    if (!b) return;
    atomic_store((atomic_uint*)&b->lock, 0);
    platform_specific_wake(&b->lock, 1);
}

static uint64_t current_time_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = (((uint64_t)ft.dwHighDateTime)<<32) | ft.dwLowDateTime;
    return t/10000;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec*1000 + ts.tv_nsec/1000000;
#endif
}

/* metadata utilities */
static uint32_t calculate_metadata_checksum(struct spm_ip_metadata_header* m) {
    uint32_t orig = m->checksum;
    m->checksum = 0;
    uint32_t c = calculate_checksum_bytes(m, sizeof(*m));
    m->checksum = orig;
    return c;
}

static bool validate_metadata(struct spm_ip_metadata_header* m) {
    if (m->magic != SPM_IP_MAGIC_NUMBER) return false;
    if (m->version_major > SPM_IP_VERSION_MAJOR) return false;
    if (m->checksum != calculate_metadata_checksum(m)) return false;
    if (m->total_size < m->metadata_size) return false;
    if (m->data_offset < sizeof(struct spm_ip_metadata_header)) return false;
    if (m->data_offset >= m->total_size) return false;
    if (m->free_size + m->allocated_size > m->total_size - m->data_offset) return false;
    return true;
}

/* Sync object registry helpers
 * We store a variable-sized list of entries starting at metadata->sync_obj_offset.
 * Each entry layout:
 *   uint32_t type;
 *   uint32_t name_length;
 *   uint64_t object_offset;
 *   char name[name_length]; // not null-terminated necessarily (we store exact bytes and add '\0')
 *
 * metadata->sync_obj_count holds the number of bytes used in the registry region.
 * metadata->sync_obj_capacity holds the total bytes available for registry.
 */
#define SPM_IP_SYNC_TYPE_MUTEX     1
#define SPM_IP_SYNC_TYPE_SEMAPHORE 2
#define SPM_IP_SYNC_TYPE_COND      3

static spm_ip_error_t find_sync_object_by_name(spm_ip_shm_mgr_t* mgr, const char* name, struct spm_ip_sync_object_entry** entry_out, spm_ip_shm_offset_t* entry_off_out);
static spm_ip_error_t register_sync_object(spm_ip_shm_mgr_t* mgr, uint32_t type, const char* name, spm_ip_shm_offset_t object_offset) {
    if (!mgr || !mgr->metadata || !name) return SPM_IP_FAILED;
    struct spm_ip_metadata_header* m = mgr->metadata;
    uint32_t nl = (uint32_t)strlen(name);
    uint32_t entry_size = (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + nl + 1);

    /* If an entry already exists for this name, update it if the object_offset is zero.
     * This handles the case where a previous run or creator inserted a placeholder
     * entry with object_offset == 0; in that case update the entry so finders in
     * other processes can see the actual object offset.
     */
    struct spm_ip_sync_object_entry* existing = NULL;
    spm_ip_shm_offset_t existing_off = 0;
    if (find_sync_object_by_name(mgr, name, &existing, &existing_off) == SPM_IP_SUCCESS) {
        if (existing->type == type) {
            if (existing->object_offset == 0 && object_offset != 0) {
                existing->object_offset = object_offset;
                m->checksum = calculate_metadata_checksum(m);
                fprintf(stderr, "register_sync_object: updated existing entry for name='%s' object_offset=%llu at off=%llu\n",
                        name, (unsigned long long)object_offset, (unsigned long long)existing_off);
                return SPM_IP_SUCCESS;
            } else {
                /* Entry already present with non-zero object_offset; nothing to do. */
                fprintf(stderr, "register_sync_object: entry already exists for name='%s' object_offset=%llu (no-op)\n",
                        name, (unsigned long long)existing->object_offset);
                return SPM_IP_FAILED;
            }
        } else {
            /* Name exists but different type: treat as failure to avoid collision */
            fprintf(stderr, "register_sync_object: name collision for '%s' existing_type=%u requested_type=%u\n",
                    name, (unsigned)existing->type, (unsigned)type);
            return SPM_IP_FAILED;
        }
    }

    if (entry_size > m->sync_obj_capacity) return SPM_IP_FAILED;
    if (m->sync_obj_count + entry_size > m->sync_obj_capacity) return SPM_IP_FAILED;
    uint8_t* base = (uint8_t*)mgr->base_address;
    uint8_t* dest = base + m->sync_obj_offset + m->sync_obj_count;
    struct spm_ip_sync_object_entry* e = (struct spm_ip_sync_object_entry*)dest;
    e->type = type;
    e->name_length = nl;
    e->object_offset = object_offset;
    char* nbuf = (char*)(e + 1);
    memcpy(nbuf, name, nl);
    nbuf[nl] = '\0';
    m->sync_obj_count += entry_size;
    m->checksum = calculate_metadata_checksum(m);
    /* Debug: log registry insert for easier diagnosis in multi-process tests */
    fprintf(stderr, "register_sync_object: type=%u name='%s' object_offset=%llu sync_obj_count=%u\n",
            (unsigned)type, name, (unsigned long long)e->object_offset, (unsigned)m->sync_obj_count);
    return SPM_IP_SUCCESS;
}

static spm_ip_error_t find_sync_object_by_name(spm_ip_shm_mgr_t* mgr, const char* name, struct spm_ip_sync_object_entry** entry_out, spm_ip_shm_offset_t* entry_off_out) {
    if (!mgr || !mgr->metadata || !name || !entry_out) return SPM_IP_FAILED;
    struct spm_ip_metadata_header* m = mgr->metadata;
    uint8_t* base = (uint8_t*)mgr->base_address;
    uint32_t used = m->sync_obj_count;
    uint32_t pos = 0;

    /* Debug: print registry summary for diagnosis */
    fprintf(stderr, "find_sync_object_by_name: name='%s' sync_obj_offset=%llu sync_obj_count=%u sync_obj_capacity=%u\n",
            name, (unsigned long long)m->sync_obj_offset, (unsigned)m->sync_obj_count, (unsigned)m->sync_obj_capacity);

    while (pos + sizeof(struct spm_ip_sync_object_entry) <= used) {
        struct spm_ip_sync_object_entry* e = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + pos);
        uint32_t nl = e->name_length;
        if (pos + sizeof(struct spm_ip_sync_object_entry) + nl + 1 > used) {
            fprintf(stderr, "find_sync_object_by_name: truncated entry at pos=%u (nl=%u) used=%u\n", pos, nl, used);
            break;
        }
        char* nbuf = (char*)(e + 1);
        fprintf(stderr, "find_sync_object_by_name: entry pos=%u name='%s' type=%u object_offset=%llu\n",
                pos, nbuf, (unsigned)e->type, (unsigned long long)e->object_offset);

        if (nl == strlen(name) && memcmp(nbuf, name, nl) == 0) {
            if (entry_off_out) *entry_off_out = (spm_ip_shm_offset_t)(m->sync_obj_offset + pos);
            *entry_out = e;
            fprintf(stderr, "find_sync_object_by_name: matched name='%s' at pos=%u (object_offset=%llu)\n",
                    name, pos, (unsigned long long)e->object_offset);
            return SPM_IP_SUCCESS;
        }
        pos += (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + nl + 1);
    }
    fprintf(stderr, "find_sync_object_by_name: not found name='%s'\n", name);
    return SPM_IP_FAILED;
}

/* Forward declarations for functions used before their definitions */
static void spm_ip_recover_crashed_locks(spm_ip_shm_mgr_t* mgr);

/* allocate and initialize metadata */
static void initialize_metadata(struct spm_ip_metadata_header* m, size_t total_size) {
    memset(m,0,sizeof(*m));
    m->magic = SPM_IP_MAGIC_NUMBER;
    m->version_major = SPM_IP_VERSION_MAJOR;
    m->version_minor = SPM_IP_VERSION_MINOR;
    m->create_time = current_time_ms();
    m->total_size = total_size;
    m->metadata_size = spm_ip_get_metadata_size();
    m->data_offset = align_up(sizeof(*m) + 0, 4096);
    m->free_size = total_size - m->data_offset;
    m->allocated_size = 0;
    m->alloc_count = 0;
    m->free_list_head = m->data_offset;

    /* Reserve region between header and data area for name-index buckets and sync directory.
     * This avoids using allocator for bucket arrays and makes rehashing simpler.
     *
     * Place a small global_lock immediately after the metadata header (created by
     * the manager). To avoid overlapping the global_lock with the name-index bucket
     * array we start the name_index region after the global_lock (4 bytes).
     */
    m->name_index_offset = sizeof(*m) + (uint32_t)sizeof(uint32_t);

    /* Reserve the region between the header and data area for two purposes:
     *  - name index bucket array (used for named allocations lookup)
     *  - sync object registry (used for named mutex/semaphore/condition registration)
     *
     * Previously the code consumed the entire reserved region for name index which
     * left zero capacity for the sync registry. Allocate a small portion for the
     * sync registry (preferred 512 bytes) when possible, otherwise split the region.
     */
    uint32_t reserved_region = 0;
    if (m->data_offset > m->name_index_offset) reserved_region = (uint32_t)(m->data_offset - m->name_index_offset);
    else reserved_region = 0;

    const uint32_t preferred_sync_capacity = 512; /* bytes reserved for sync registry if available */

    if (reserved_region > preferred_sync_capacity + (uint32_t)sizeof(struct spm_ip_hash_bucket)) {
        /* leave preferred_sync_capacity for sync registry, use rest for name index */
        m->sync_obj_capacity = preferred_sync_capacity;
        m->name_index_size = reserved_region - m->sync_obj_capacity;
    } else if (reserved_region >= 16) {
        /* not enough for preferred, reserve 1/8 of region for sync registry */
        m->sync_obj_capacity = reserved_region / 8;
        m->name_index_size = reserved_region - m->sync_obj_capacity;
    } else {
        /* very small reserved region: use all for name index and leave sync capacity = 0 */
        m->sync_obj_capacity = 0;
        m->name_index_size = reserved_region;
    }

    /* choose bucket count based on the name_index_size */
    {
        uint32_t max_buckets = (uint32_t)(m->name_index_size / sizeof(struct spm_ip_hash_bucket));
        if (max_buckets < 1) max_buckets = 1;
        m->name_bucket_count = max_buckets;
    }

    m->name_index_count = 0;
    /* zero the reserved bucket area (only the name_index portion) */
    uint8_t* base = (uint8_t*)m;
    if (m->name_index_size > 0) {
        memset(base + m->name_index_offset, 0, m->name_index_size);
    }

    m->name_index_capacity = m->name_index_size;

    /* sync object registry starts immediately after the name-index reserved area */
    m->sync_obj_offset = m->name_index_offset + m->name_index_size;
    /* sync_obj_count will record bytes used within the sync registry region */
    m->sync_obj_count = 0;

    /* ensure sync_obj_capacity does not exceed the available bytes before data_offset */
    if (m->sync_obj_capacity > 0) {
        size_t avail = 0;
        if (m->data_offset > m->sync_obj_offset) avail = m->data_offset - m->sync_obj_offset;
        if (m->sync_obj_capacity > (uint32_t)avail) m->sync_obj_capacity = (uint32_t)avail;
    } else {
        if (m->data_offset > m->sync_obj_offset) m->sync_obj_capacity = (uint32_t)(m->data_offset - m->sync_obj_offset);
        else m->sync_obj_capacity = 0;
    }
    m->platform_id = 0;
    m->page_size = 4096;
    m->reserved = 0;
    m->checksum = calculate_metadata_checksum(m);
}

/* simple allocator: one-pass first-fit using boundary tags */
static struct spm_ip_block_header* find_free_block(spm_ip_shm_mgr_t* mgr, size_t actual_size) {
    uintptr_t p = (uintptr_t)mgr->base_address + mgr->metadata->data_offset;
    uintptr_t end = (uintptr_t)mgr->base_address + mgr->size;
    while (p + sizeof(struct spm_ip_block_header) + sizeof(struct spm_ip_block_footer) <= end) {
        struct spm_ip_block_header* hdr = (void*)p;
        if (hdr->size == 0) {
            /* uninitialized region: create a single free block spanning rest */
            size_t remaining = end - p;
            if (remaining < SPM_IP_MIN_BLOCK_SIZE) return NULL;
            hdr->size = remaining;
            hdr->flags = 0;
            hdr->prev_offset = 0;
            hdr->next_offset = 0;
            hdr->checksum = calculate_checksum_bytes(hdr, sizeof(*hdr));
            struct spm_ip_block_footer* f = (void*)(p + hdr->size - sizeof(*f));
            f->size = hdr->size;
            f->flags = hdr->flags;
            f->checksum = calculate_checksum_bytes(f, sizeof(*f));
        }
        if (hdr->flags == 0 && hdr->size >= actual_size) {
            return hdr;
        }
        p += hdr->size;
    }
    return NULL;
}

static void split_block_if_needed(spm_ip_shm_mgr_t* mgr, struct spm_ip_block_header* hdr, size_t want) {
    if (hdr->size >= want + SPM_IP_MIN_BLOCK_SIZE) {
        uintptr_t base = (uintptr_t)hdr;
        size_t remaining = hdr->size - want;
        hdr->size = want;
        hdr->checksum = calculate_checksum_bytes(hdr, sizeof(*hdr));
        struct spm_ip_block_footer* f = (void*)(base + hdr->size - sizeof(*f));
        f->size = hdr->size; f->flags = hdr->flags; f->checksum = calculate_checksum_bytes(f, sizeof(*f));
        /* new free block */
        struct spm_ip_block_header* newb = (void*)(base + hdr->size);
        newb->size = remaining;
        newb->flags = 0;
        newb->prev_offset = ptr_to_offset(mgr, hdr);
        newb->next_offset = hdr->next_offset;
        newb->checksum = calculate_checksum_bytes(newb, sizeof(*newb));
        struct spm_ip_block_footer* nf = (void*)((uintptr_t)newb + newb->size - sizeof(*nf));
        nf->size = newb->size; nf->flags = newb->flags; nf->checksum = calculate_checksum_bytes(nf, sizeof(*nf));
        hdr->next_offset = ptr_to_offset(mgr, newb);
    }
}

/* API implementations */
SPM_IP_API spm_ip_error_t spm_ip_create_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name, size_t size) {
    if (shm_mgr == NULL || name == NULL || size < 1024) return SPM_IP_FAILED;
    size_t page = 4096;
    size_t aligned = align_up(size, page);
#ifdef _WIN32
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)aligned, norm_name);
    if (h == NULL) return SPM_IP_FAILED;
    void* ptr = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0,0,aligned);
    if (ptr == NULL) { CloseHandle(h); return SPM_IP_FAILED; }
#else
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    int fd = shm_open(norm_name, O_CREAT | O_RDWR | O_EXCL, 0666);
    if (fd == -1) return SPM_IP_FAILED;
    if (ftruncate(fd, aligned) == -1) { close(fd); shm_unlink(norm_name); return SPM_IP_FAILED; }
    void* ptr = mmap(NULL, aligned, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) { close(fd); shm_unlink(norm_name); return SPM_IP_FAILED; }
#endif
    struct spm_ip_metadata_header* metadata = (struct spm_ip_metadata_header*)ptr;
    initialize_metadata(metadata, aligned);
    spm_ip_shm_mgr_t* mgr = malloc(sizeof(*mgr));
    if (!mgr) {
#ifdef _WIN32
        UnmapViewOfFile(ptr); CloseHandle(h);
#else
        munmap(ptr, aligned); close(fd); shm_unlink(norm_name);
#endif
        return SPM_IP_FAILED;
    }
    mgr->base_address = ptr; mgr->size = aligned; mgr->metadata = metadata;
#ifdef _WIN32
    mgr->platform_handle = h;
#else
    mgr->fd = fd;
#endif
    mgr->global_lock = (uint32_t*)((uintptr_t)ptr + sizeof(*metadata)); /* place after header */
    *(mgr->global_lock) = 0;
    /* set name_buckets pointer */
    mgr->name_buckets = (struct spm_ip_hash_bucket*)((uintptr_t)ptr + metadata->name_index_offset);
    *shm_mgr = mgr;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_open_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name) {
    if (shm_mgr==NULL || name==NULL) return SPM_IP_FAILED;
#ifdef _WIN32
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    HANDLE h = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, norm_name);
    if (h==NULL) return SPM_IP_FAILED;
    /* size unknown; map entire object by querying info not implemented; assume user knows layout */
    /* Simplified: map first page to read metadata size */
    void* ptr = MapViewOfFile(h, FILE_MAP_ALL_ACCESS,0,0,4096);
    if (!ptr) { CloseHandle(h); return SPM_IP_FAILED; }
    struct spm_ip_metadata_header* m = (struct spm_ip_metadata_header*)ptr;
    size_t total = (size_t)m->total_size;
    UnmapViewOfFile(ptr);
    ptr = MapViewOfFile(h, FILE_MAP_ALL_ACCESS,0,0,total);
    if (!ptr) { CloseHandle(h); return SPM_IP_FAILED; }
    struct spm_ip_metadata_header* metadata = (struct spm_ip_metadata_header*)ptr;
#else
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    int fd = shm_open(norm_name, O_RDWR, 0666);
    if (fd==-1) return SPM_IP_FAILED;
    struct stat sb; if (fstat(fd,&sb)==-1) { close(fd); return SPM_IP_FAILED; }
    size_t total = sb.st_size;
    void* ptr = mmap(NULL, total, PROT_READ|PROT_WRITE, MAP_SHARED, fd,0);
    if (ptr==MAP_FAILED) { close(fd); return SPM_IP_FAILED; }
    struct spm_ip_metadata_header* metadata = (struct spm_ip_metadata_header*)ptr;
#endif
    if (!validate_metadata(metadata)) {
#ifdef _WIN32
        UnmapViewOfFile(ptr); CloseHandle(h);
#else
        munmap(ptr, total); close(fd);
#endif
        return SPM_IP_FAILED;
    }
    spm_ip_shm_mgr_t* mgr = malloc(sizeof(*mgr));
    if (!mgr) {
#ifdef _WIN32
        UnmapViewOfFile(ptr); CloseHandle(h);
#else
        munmap(ptr,total); close(fd);
#endif
        return SPM_IP_FAILED;
    }
    mgr->base_address = ptr; mgr->size = total; mgr->metadata = metadata;
#ifdef _WIN32
    mgr->platform_handle = h;
#else
    mgr->fd = fd;
#endif
    mgr->global_lock = (uint32_t*)((uintptr_t)ptr + sizeof(*metadata));
    mgr->name_buckets = (struct spm_ip_hash_bucket*)((uintptr_t)ptr + metadata->name_index_offset);

    /* Attempt to detect and recover locks held by crashed processes (best-effort). */
    spm_ip_recover_crashed_locks(mgr);

    *shm_mgr = mgr;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_delete_shm_mgr(spm_ip_shm_mgr_t** shm_mgr) {
    if (shm_mgr==NULL || *shm_mgr==NULL) return SPM_IP_FAILED;
    spm_ip_shm_mgr_t* mgr = *shm_mgr;
#ifdef _WIN32
    UnmapViewOfFile(mgr->base_address);
    CloseHandle(mgr->platform_handle);
#else
    munmap(mgr->base_address, mgr->size);
    close(mgr->fd);
#endif
    free(mgr);
    *shm_mgr = NULL;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_destroy_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name) {
    if (shm_mgr==NULL || *shm_mgr==NULL) return SPM_IP_FAILED;
    spm_ip_error_t r = spm_ip_delete_shm_mgr(shm_mgr);
#ifndef _WIN32
    if (name) {
        char norm_name[SPM_IP_MAX_NAME_LEN+1];
        if (spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) {
            shm_unlink(norm_name);
        } else {
            /* fallback: try original name */
            shm_unlink(name);
        }
    }
#else
    /* Windows: no explicit unlink; closing handles suffices */
    (void)name;
#endif
    return r;
}

SPM_IP_API size_t spm_ip_get_shm_size(spm_ip_shm_mgr_t* shm_mgr) {
    if (!shm_mgr) return 0;
    return shm_mgr->metadata->total_size;
}

SPM_IP_API size_t spm_ip_get_shm_free_size(spm_ip_shm_mgr_t* shm_mgr) {
    if (!shm_mgr) return 0;
    return (size_t)shm_mgr->metadata->free_size;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_allocate(spm_ip_shm_mgr_t* shm_mgr, const size_t size, void** address) {
    if (!shm_mgr || size==0 || address==NULL) return SPM_IP_FAILED;
    size_t actual = size + sizeof(struct spm_ip_block_header) + sizeof(struct spm_ip_block_footer);
    actual = align_up(actual, SPM_IP_MIN_ALLOC_GRANULARITY);
    /* acquire global lock */
    acquire_global_lock(shm_mgr);
    struct spm_ip_block_header* blk = find_free_block(shm_mgr, actual);
    if (!blk) {
        release_global_lock(shm_mgr);
        return SPM_IP_FAILED;
    }
    split_block_if_needed(shm_mgr, blk, actual);
    blk->flags = 1;
    blk->checksum = calculate_checksum_bytes(blk, sizeof(*blk));
    struct spm_ip_block_footer* f = (void*)((uintptr_t)blk + blk->size - sizeof(*f));
    f->flags = blk->flags; f->checksum = calculate_checksum_bytes(f, sizeof(*f));
    shm_mgr->metadata->free_size -= blk->size;
    shm_mgr->metadata->allocated_size += blk->size;
    shm_mgr->metadata->alloc_count++;
    shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);
    release_global_lock(shm_mgr);
    *address = (void*)((uintptr_t)blk + sizeof(*blk));
    fprintf(stderr, "Allocated %zu bytes at %p (block size %u)\n", size, *address, blk->size);
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_deallocate(spm_ip_shm_mgr_t* shm_mgr, void* address) {
    if (!shm_mgr || !address) return SPM_IP_FAILED;
    struct spm_ip_block_header* blk = (void*)((uintptr_t)address - sizeof(struct spm_ip_block_header));
    /* basic validation */
    if ((uintptr_t)blk < (uintptr_t)shm_mgr->base_address + shm_mgr->metadata->data_offset ||
        (uintptr_t)blk >= (uintptr_t)shm_mgr->base_address + shm_mgr->size) return SPM_IP_FAILED;
    /* lock */
    uint32_t expected=0;
    while (!atomic_compare_exchange_weak((atomic_uint*)shm_mgr->global_lock, &expected, 1)) {
        expected=0;
        platform_specific_wait(shm_mgr->global_lock, 1);
    }
    if (blk->flags != 1) {
        atomic_store((atomic_uint*)shm_mgr->global_lock, 0);
        return SPM_IP_FAILED;
    }
    blk->flags = 0;
    blk->checksum = calculate_checksum_bytes(blk, sizeof(*blk));
    struct spm_ip_block_footer* f = (void*)((uintptr_t)blk + blk->size - sizeof(*f));
    f->flags = blk->flags; f->checksum = calculate_checksum_bytes(f, sizeof(*f));
    shm_mgr->metadata->free_size += blk->size;
    shm_mgr->metadata->allocated_size -= blk->size;
    if (shm_mgr->metadata->alloc_count>0) shm_mgr->metadata->alloc_count--;
    shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);
    atomic_store((atomic_uint*)shm_mgr->global_lock, 0);
    platform_specific_wake(shm_mgr->global_lock, 1);
    return SPM_IP_SUCCESS;
}

/* name index helpers: simplistic implementation within metadata area */
static struct spm_ip_hash_bucket* get_bucket(spm_ip_shm_mgr_t* mgr, uint32_t idx) {
    if (!mgr || !mgr->metadata) return NULL;
    if (mgr->metadata->name_bucket_count == 0) return NULL;
    /* compute how many buckets actually fit into the reserved name_index_size */
    uint32_t max_buckets = (uint32_t)(mgr->metadata->name_index_size / sizeof(struct spm_ip_hash_bucket));
    if (max_buckets == 0) return NULL;
    if (idx >= max_buckets) return NULL; /* defensive: index out of physical range */
    uintptr_t base = (uintptr_t)mgr->base_address + mgr->metadata->name_index_offset;
    struct spm_ip_hash_bucket* buckets = (void*)base;
    return &buckets[idx];
}

SPM_IP_API spm_ip_error_t spm_ip_shm_named_allocate(spm_ip_shm_mgr_t* shm_mgr, const char* name, const size_t size, void** address) {
    if (!shm_mgr || !name || !address) return SPM_IP_FAILED;

    size_t nl = strlen(name);
    uint32_t hash = spm_ip_hash_name(name, nl);
    uint32_t bucket_idx;

    /* Ensure capacity (simple load-factor check). We'll perform rehash under global lock if needed. */
    if (shm_mgr->metadata->name_bucket_count > 0 &&
        (shm_mgr->metadata->name_index_count + 1) > shm_mgr->metadata->name_bucket_count) {
        /* attempt rehash (best-effort) */
        /* allocate temporary buckets on heap */
        uint32_t old_count = shm_mgr->metadata->name_bucket_count;
        uint32_t new_count = old_count * 2;
        size_t max_buckets = shm_mgr->metadata->name_index_size / sizeof(struct spm_ip_hash_bucket);
        if (new_count > max_buckets) new_count = (uint32_t)max_buckets;
        if (new_count > old_count) {
            struct spm_ip_hash_bucket* tmp = calloc(new_count, sizeof(struct spm_ip_hash_bucket));
            if (tmp) {
                /* mark rehashing flag */
                shm_mgr->metadata->reserved |= 1ULL;
                acquire_global_lock(shm_mgr);
                /* redistribute */
                struct spm_ip_hash_bucket* old_buckets = (struct spm_ip_hash_bucket*)((uintptr_t)shm_mgr->base_address + shm_mgr->metadata->name_index_offset);
                for (uint32_t i=0;i<old_count;i++) {
                    uint64_t off = old_buckets[i].head_offset;
                    while (off) {
                        struct spm_ip_hash_node* node = offset_to_ptr(shm_mgr, off);
                        uint64_t next = node->next_offset;
                        char* nbuf = (char*)(node + 1);
                        uint32_t nl2 = node->name_length;
                        uint32_t h2 = spm_ip_hash_name(nbuf, nl2);
                        uint32_t ni = h2 % new_count;
                        node->next_offset = tmp[ni].head_offset;
                        tmp[ni].head_offset = off;
                        off = next;
                    }
                }
                /* copy back into reserved bucket area */
                void* dest = (void*)((uintptr_t)shm_mgr->base_address + shm_mgr->metadata->name_index_offset);
                memcpy(dest, tmp, new_count * sizeof(struct spm_ip_hash_bucket));
                /* zero remaining buckets region if any */
                if (new_count < old_count) {
                    memset((uint8_t*)dest + new_count * sizeof(struct spm_ip_hash_bucket), 0,
                           (old_count - new_count) * sizeof(struct spm_ip_hash_bucket));
                }
                shm_mgr->metadata->name_bucket_count = new_count;
                shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);
                /* clear rehash flag */
                shm_mgr->metadata->reserved &= ~1ULL;
                release_global_lock(shm_mgr);
                free(tmp);
            }
        }
    }

    /* allocate data first (so allocator/global lock used for data allocation as before) */
    void* addr;
    if (spm_ip_shm_allocate(shm_mgr, size, &addr) != SPM_IP_SUCCESS) return SPM_IP_FAILED;

    /* allocate node in data area */
    size_t node_size = sizeof(struct spm_ip_hash_node) + nl + 1;
    void* node_mem;
    if (spm_ip_shm_allocate(shm_mgr, node_size, &node_mem) != SPM_IP_SUCCESS) {
        /* rollback data allocation */
        spm_ip_shm_deallocate(shm_mgr, addr);
        return SPM_IP_FAILED;
    }

    struct spm_ip_hash_node* node = (void*)node_mem;
    node->name_length = (uint32_t)nl;
    node->data_offset = ptr_to_offset(shm_mgr, addr);
    char* nbuf = (char*)(node + 1);
    memcpy(nbuf, name, nl+1);
    node->checksum = calculate_checksum_bytes(node, sizeof(*node) + nl +1);

    /* Recompute bucket index now that allocations are complete and any concurrent
     * rehash may have finished. If no buckets are available fail safely and roll
     * back the allocations to avoid dereferencing a NULL bucket pointer.
     */
    if (shm_mgr->metadata->name_bucket_count == 0) {
        /* rollback allocations */
        spm_ip_shm_deallocate(shm_mgr, addr);
        spm_ip_shm_deallocate(shm_mgr, node);
        return SPM_IP_FAILED;
    }
    bucket_idx = hash % shm_mgr->metadata->name_bucket_count;

    /* insert into bucket using bucket-level lock (with defensive bounds checks) */
    struct spm_ip_hash_bucket* b = get_bucket(shm_mgr, bucket_idx);
    if (!b) {
        /* defensive: rollback if bucket pointer invalid */
        spm_ip_shm_deallocate(shm_mgr, addr);
        spm_ip_shm_deallocate(shm_mgr, node);
        return SPM_IP_FAILED;
    }

    /* Ensure the bucket pointer actually lies inside the reserved name-index region.
     * This prevents a corrupted bucket index or bad metadata from causing writes that
     * overlap the global_lock or other metadata fields.
     */
    {
        uintptr_t nb_base = (uintptr_t)shm_mgr->base_address + shm_mgr->metadata->name_index_offset;
        uintptr_t nb_end = nb_base + shm_mgr->metadata->name_index_size;
        if ((uintptr_t)b < nb_base || ((uintptr_t)b + sizeof(*b)) > nb_end) {
            /* rollback allocations */
            spm_ip_shm_deallocate(shm_mgr, addr);
            spm_ip_shm_deallocate(shm_mgr, node);
            return SPM_IP_FAILED;
        }
    }

    /* Validate the node offset lies in the data region before storing it into the bucket. */
    {
        spm_ip_shm_offset_t node_off = ptr_to_offset(shm_mgr, node);
        if (node_off < shm_mgr->metadata->data_offset || node_off >= shm_mgr->size) {
            spm_ip_shm_deallocate(shm_mgr, addr);
            spm_ip_shm_deallocate(shm_mgr, node);
            return SPM_IP_FAILED;
        }

        bucket_lock(shm_mgr, b);
        node->next_offset = b->head_offset;
        b->head_offset = node_off;
        /* Maintain bucket count for bookkeeping */
        b->count++;
        bucket_unlock(b);
    }

    shm_mgr->metadata->name_index_count++;
    shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);

    *address = addr;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_find_address_by_name(spm_ip_shm_mgr_t* shm_mgr, const char* name, void** address) {
    if (!shm_mgr || !name || !address) return SPM_IP_FAILED;
    size_t nl = strlen(name);
    uint32_t hash = spm_ip_hash_name(name, nl);
    if (shm_mgr->metadata->name_bucket_count==0) return SPM_IP_FAILED;
    uint32_t bucket = hash % shm_mgr->metadata->name_bucket_count;
    struct spm_ip_hash_bucket* b = get_bucket(shm_mgr, bucket);
    if (!b) return SPM_IP_FAILED; /* defensive: invalid bucket pointer */
    bucket_lock(shm_mgr, b);
    uint64_t off = b->head_offset;
    while (off) {
        struct spm_ip_hash_node* node = offset_to_ptr(shm_mgr, off);
        if (!node) break;
        char* nbuf = (char*)(node +1);
        if (node->name_length==nl && memcmp(nbuf, name, nl)==0) {
            void* addr = offset_to_ptr(shm_mgr, node->data_offset);
            bucket_unlock(b);
            *address = addr;
            return SPM_IP_SUCCESS;
        }
        off = node->next_offset;
    }
    bucket_unlock(b);
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_named_deallocate(spm_ip_shm_mgr_t* shm_mgr, const char* name) {
    if (!shm_mgr || !name) return SPM_IP_FAILED;
    size_t nl = strlen(name);
    if (shm_mgr->metadata->name_bucket_count==0) return SPM_IP_FAILED;
    uint32_t hash = spm_ip_hash_name(name, nl);
    uint32_t bucket = hash % shm_mgr->metadata->name_bucket_count;
    struct spm_ip_hash_bucket* b = get_bucket(shm_mgr, bucket);
    if (!b) return SPM_IP_FAILED; /* defensive */
    bucket_lock(shm_mgr, b);
    uint64_t prev = 0; uint64_t cur = b->head_offset;
    while (cur) {
        struct spm_ip_hash_node* node = offset_to_ptr(shm_mgr, cur);
        if (!node) break;
        char* nbuf = (char*)(node+1);
        uint64_t next = node->next_offset;
        if (node->name_length==nl && memcmp(nbuf,name,nl)==0) {
            /* remove from list */
            if (prev==0) b->head_offset = next;
            else {
                struct spm_ip_hash_node* pnode = offset_to_ptr(shm_mgr, prev);
                if (pnode) pnode->next_offset = next;
            }
            bucket_unlock(b);
            /* free data */
            void* data = offset_to_ptr(shm_mgr, node->data_offset);
            spm_ip_shm_deallocate(shm_mgr, data);
            /* free node */
            spm_ip_shm_deallocate(shm_mgr, node);
            if (shm_mgr->metadata->name_index_count>0) shm_mgr->metadata->name_index_count--;
            shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);
            return SPM_IP_SUCCESS;
        }
        prev = cur; cur = next;
    }
    bucket_unlock(b);
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_get_address_from_offset(spm_ip_shm_mgr_t* shm_mgr, const spm_ip_shm_offset_t offset, void** address) {
    if (!shm_mgr || !address) return SPM_IP_FAILED;
    if (offset==0 || offset >= shm_mgr->size) return SPM_IP_FAILED;
    if (offset < shm_mgr->metadata->data_offset) return SPM_IP_FAILED;
    void* p = offset_to_ptr(shm_mgr, offset);
    if (!p) return SPM_IP_FAILED;
    if (((uintptr_t)p) % SPM_IP_MIN_ALIGNMENT != 0) return SPM_IP_FAILED;
    *address = p;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_get_offset_from_address(spm_ip_shm_mgr_t* shm_mgr, const void* address, spm_ip_shm_offset_t* offset) {
    if (!shm_mgr || !address || !offset) return SPM_IP_FAILED;
    if (address < shm_mgr->base_address) return SPM_IP_FAILED;
    uintptr_t addr = (uintptr_t)address;
    uintptr_t base = (uintptr_t)shm_mgr->base_address;
    if (addr < base + shm_mgr->metadata->data_offset) return SPM_IP_FAILED;
    if (addr >= base + shm_mgr->size) return SPM_IP_FAILED;
    if ((addr - base) % SPM_IP_MIN_ALIGNMENT != 0) return SPM_IP_FAILED;
    *offset = (spm_ip_shm_offset_t)(addr - base);
    return SPM_IP_SUCCESS;
}

SPM_IP_API size_t spm_ip_get_metadata_size(void) {
    return 152;
}

/* Mutex (user-space) implementation stored in shared memory */
struct spm_ip_mutex {
    uint32_t lock;
    uint32_t owner_pid;
    uint32_t lock_count;
    uint32_t waiter_count;
    uint64_t name_offset;
};

SPM_IP_API spm_ip_error_t spm_ip_named_mutex_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex) {
    if (!shm_mgr || !name || !mutex) return SPM_IP_FAILED;
    size_t n = strlen(name);
    size_t sz = sizeof(struct spm_ip_mutex) + n +1;
    void* mem;
    if (spm_ip_shm_allocate(shm_mgr, sz, &mem) != SPM_IP_SUCCESS) return SPM_IP_FAILED;
    struct spm_ip_mutex* m = (struct spm_ip_mutex*)mem;
    memset(m,0,sizeof(*m));
    char* s = (char*)(m+1);
    memcpy(s, name, n+1);
    m->name_offset = ptr_to_offset(shm_mgr, m);
    /* register in sync-object registry */
    if (register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_MUTEX, name, m->name_offset) != SPM_IP_SUCCESS) {
        /* registration failed, but mutex object still valid; continue */
    }
    *mutex = (spm_ip_mutex_t*)m;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_named_mutex_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex) {
    if (!shm_mgr || !name || !mutex) return SPM_IP_FAILED;
    struct spm_ip_sync_object_entry* e = NULL;
    spm_ip_shm_offset_t eoff = 0;
    if (find_sync_object_by_name(shm_mgr, name, &e, &eoff) == SPM_IP_SUCCESS) {
        if (e->type == SPM_IP_SYNC_TYPE_MUTEX && e->object_offset != 0) {
            void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)e->object_offset);
            if (p) { *mutex = (spm_ip_mutex_t*)p; return SPM_IP_SUCCESS; }
        }
    }
    /* fallback: not found in registry */
    return SPM_IP_FAILED;
}

static uint32_t get_current_pid_u32(void) {
#ifdef _WIN32
    return (uint32_t)GetCurrentProcessId();
#else
    return (uint32_t)getpid();
#endif
}

/* Check whether a process with given PID is still running (best-effort). */
static bool is_process_running(uint32_t pid) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD exit_code = 0;
    BOOL ok = GetExitCodeProcess(h, &exit_code);
    CloseHandle(h);
    return ok && exit_code == STILL_ACTIVE;
#else
    if (pid == 0) return false;
    int r = kill((pid_t)pid, 0);
    return (r == 0) || (errno == EPERM);
#endif
}

/* Best-effort: scan for mutex objects in data area and release locks held by dead processes.
 * This is a heuristic and may not find all synchronization objects; it's intended as an
 * emergency recovery step during open_shm().
 */
static void spm_ip_recover_crashed_locks(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->metadata) return;
    struct spm_ip_metadata_header* m = mgr->metadata;
    uint8_t* base = (uint8_t*)mgr->base_address;
    uint32_t used = m->sync_obj_count;
    uint32_t pos = 0;
    while (pos + sizeof(struct spm_ip_sync_object_entry) <= used) {
        struct spm_ip_sync_object_entry* e = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + pos);
        uint32_t nl = e->name_length;
        if (pos + sizeof(struct spm_ip_sync_object_entry) + nl + 1 > used) break;
        if (e->type == SPM_IP_SYNC_TYPE_MUTEX && e->object_offset != 0) {
            struct spm_ip_mutex* mut = (struct spm_ip_mutex*)offset_to_ptr(mgr, (spm_ip_shm_offset_t)e->object_offset);
            if (mut) {
                uint32_t owner = atomic_load((atomic_uint*)&mut->owner_pid);
                if (owner != 0 && !is_process_running(owner)) {
                    /* clear lock state */
                    atomic_store((atomic_uint*)&mut->lock, 0);
                    mut->owner_pid = 0;
                    mut->lock_count = 0;
                    uint32_t waiters = atomic_load((atomic_uint*)&mut->waiter_count);
                    if (waiters > 0) {
                        platform_specific_wake(&mut->lock, (int)waiters);
                    }
                }
            }
        }
        pos += (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + nl + 1);
    }
}

SPM_IP_API spm_ip_error_t spm_ip_mutex_lock(spm_ip_mutex_t* mutex) {
    if (!mutex) return SPM_IP_FAILED;
    struct spm_ip_mutex* m = (struct spm_ip_mutex*)mutex;
    uint32_t pid = get_current_pid_u32();
    uint32_t expected = 0;
    if (atomic_compare_exchange_strong((atomic_uint*)&m->lock, &expected, 1)) {
        m->owner_pid = pid; m->lock_count = 1; return SPM_IP_SUCCESS;
    }
    if (m->owner_pid == pid) { if (m->lock_count < UINT32_MAX) { m->lock_count++; return SPM_IP_SUCCESS;} else return SPM_IP_FAILED; }
    atomic_fetch_add((atomic_uint*)&m->waiter_count, 1);
    while (1) {
        expected = 0;
        if (atomic_compare_exchange_strong((atomic_uint*)&m->lock, &expected, 1)) {
            atomic_fetch_sub((atomic_uint*)&m->waiter_count, 1);
            m->owner_pid = pid; m->lock_count = 1; return SPM_IP_SUCCESS;
        }
        platform_specific_wait(&m->lock, 1);
    }
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_mutex_unlock(spm_ip_mutex_t* mutex) {
    if (!mutex) return SPM_IP_FAILED;
    struct spm_ip_mutex* m = (struct spm_ip_mutex*)mutex;
    uint32_t pid = get_current_pid_u32();
    if (m->owner_pid != pid) return SPM_IP_FAILED;
    if (m->lock_count > 1) { m->lock_count--; return SPM_IP_SUCCESS; }

    /* Clear ownership */
    m->owner_pid = 0;
    m->lock_count = 0;

    /* Decrement waiter count only if there are waiters (avoid underflow). */
    uint32_t prev_waiters = atomic_load((atomic_uint*)&m->waiter_count);
    if (prev_waiters > 0) {
        prev_waiters = atomic_fetch_sub((atomic_uint*)&m->waiter_count, 1);
    }

    /* Release the lock and wake one waiter if present */
    atomic_store((atomic_uint*)&m->lock, 0);
    if (prev_waiters > 0) {
        platform_specific_wake(&m->lock, 1);
    }

    return SPM_IP_SUCCESS;
}

/* Semaphore and condition: support two backends on POSIX:
 *  - inline sem_t stored in shared memory (sem_init with pshared=1)
 *  - OS-named semaphore via sem_open -> sem_t*
 *
 * The struct stores a pointer for sem_open backend (sem_ptr != NULL) and an
 * inline sem object for the shared-memory backend (sem_ptr == NULL).
 */
struct spm_ip_semaphore {
#ifdef _WIN32
    HANDLE handle;
#else
    sem_t* sem_ptr;   /* non-NULL when using sem_open-backed semaphore */
    sem_t  sem_inline;/* inline semaphore (used when sem_ptr == NULL) */
#endif
    uint64_t name_offset;
};

SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore, int init_val) {
    if (!shm_mgr || !name || !semaphore) return SPM_IP_FAILED;
#ifdef _WIN32
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    HANDLE h = CreateSemaphoreA(NULL, init_val, INT_MAX, norm_name);
    if (!h) return SPM_IP_FAILED;
    struct spm_ip_semaphore* s = malloc(sizeof(*s)); s->handle = h; s->name_offset=0;
    /* register name in registry (object_offset unused for OS semaphores) */
    register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_SEMAPHORE, name, 0);
    *semaphore = (spm_ip_semaphore_t*)s;
    return SPM_IP_SUCCESS;
#else
    /* POSIX: attempt to honor existing registry entry first to avoid creating
     * duplicate semaphore objects that other processes will use.
     *
     * If a registry entry exists with a non-zero object_offset, return a pointer
     * to that inline semaphore instead of allocating a new one. This prevents
     * create/find races where multiple processes create separate inline semaphores
     * but the registry points at one of them, causing post/wait to operate on
     * different semaphore instances (deadlock).
     */

    /* Check registry for existing semaphore entry */
    struct spm_ip_sync_object_entry* existing = NULL;
    if (find_sync_object_by_name(shm_mgr, name, &existing, NULL) == SPM_IP_SUCCESS) {
        if (existing->type == SPM_IP_SYNC_TYPE_SEMAPHORE && existing->object_offset != 0) {
            void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)existing->object_offset);
            if (p) {
                fprintf(stderr, "named_semaphore_create: registry already has semaphore '%s' at offset=%llu -> %p, returning existing\n",
                        name, (unsigned long long)existing->object_offset, p);
                *semaphore = (spm_ip_semaphore_t*)p;
                return SPM_IP_SUCCESS;
            }
        }
    }

    /* No existing usable registry entry: allocate a new inline semaphore in shared memory */
    size_t n = strlen(name);
    size_t sz = sizeof(struct spm_ip_semaphore) + n + 1;
    void* mem;
    /* Allocate raw bytes from shared allocator */
    if (spm_ip_shm_allocate(shm_mgr, sz, &mem) != SPM_IP_SUCCESS) {
        return SPM_IP_FAILED;
    }
    struct spm_ip_semaphore* s = (struct spm_ip_semaphore*)mem;
    /* Initialize inline semaphore in shared memory with pshared = 1 */
    if (sem_init(&s->sem_inline, 1, (unsigned)init_val) != 0) {
        /* rollback allocation */
        spm_ip_shm_deallocate(shm_mgr, mem);
        return SPM_IP_FAILED;
    }
    /* indicate inline backend */
    s->sem_ptr = NULL;
    char* sname = (char*)(s + 1);
    memcpy(sname, name, n + 1);
    s->name_offset = ptr_to_offset(shm_mgr, s);

    /* Attempt to register into the sync-object registry. If registration fails
     * because an existing entry with a non-zero object_offset is present (race),
     * prefer the existing registered object and clean up the one just created.
     */
    if (register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_SEMAPHORE, name, s->name_offset) != SPM_IP_SUCCESS) {
        /* Try to find the existing registry entry and use it if available */
        struct spm_ip_sync_object_entry* e = NULL;
        if (find_sync_object_by_name(shm_mgr, name, &e, NULL) == SPM_IP_SUCCESS && e->type == SPM_IP_SYNC_TYPE_SEMAPHORE && e->object_offset != 0) {
            void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)e->object_offset);
            if (p) {
                /* Cleanup newly created semaphore and return existing one */
                sem_destroy(&s->sem_inline);
                spm_ip_shm_deallocate(shm_mgr, mem);
                fprintf(stderr, "named_semaphore_create: race detected, using existing registry entry at offset=%llu -> %p\n",
                        (unsigned long long)e->object_offset, p);
                *semaphore = (spm_ip_semaphore_t*)p;
                return SPM_IP_SUCCESS;
            }
        }
        /* Registration failed and no usable existing entry found: cleanup and fail */
        sem_destroy(&s->sem_inline);
        spm_ip_shm_deallocate(shm_mgr, mem);
        return SPM_IP_FAILED;
    }

    fprintf(stderr, "named_semaphore_create: name='%s' object_offset=%llu mem_ptr=%p init_val=%d (inline)\n",
            name, (unsigned long long)s->name_offset, (void*)s, init_val);
    *semaphore = (spm_ip_semaphore_t*)s;
    return SPM_IP_SUCCESS;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore) {
    if (!shm_mgr || !name || !semaphore) return SPM_IP_FAILED;
    /* consult registry first */
    struct spm_ip_sync_object_entry* e = NULL;
    if (find_sync_object_by_name(shm_mgr, name, &e, NULL) == SPM_IP_SUCCESS) {
        fprintf(stderr, "named_semaphore_find: registry hit for name='%s' type=%u object_offset=%llu\n",
                name, (unsigned)e->type, (unsigned long long)e->object_offset);
        if (e->type == SPM_IP_SYNC_TYPE_SEMAPHORE) {
#ifdef _WIN32
            char norm_name[SPM_IP_MAX_NAME_LEN+1];
            if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
            HANDLE h = OpenSemaphoreA(SEMAPHORE_ALL_ACCESS, FALSE, norm_name);
            if (!h) return SPM_IP_FAILED;
            struct spm_ip_semaphore* s = malloc(sizeof(*s)); s->handle = h; s->name_offset=0;
            *semaphore = (spm_ip_semaphore_t*)s;
            return SPM_IP_SUCCESS;
#else
            if (e->object_offset != 0) {
                /* Return pointer to the semaphore object stored in shared memory */
                void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)e->object_offset);
                if (!p) {
                    fprintf(stderr, "named_semaphore_find: offset_to_ptr returned NULL for offset=%llu\n", (unsigned long long)e->object_offset);
                    return SPM_IP_FAILED;
                }
                struct spm_ip_semaphore* s = (struct spm_ip_semaphore*)p;
                fprintf(stderr, "named_semaphore_find: returning inline sem at %p (name_offset=%llu)\n", p, (unsigned long long)e->object_offset);
                *semaphore = (spm_ip_semaphore_t*)p;
                return SPM_IP_SUCCESS;
            } else {
                /* Registry entry present but object_offset==0: fall back to OS-named semaphore via sem_open */
                char norm_name[SPM_IP_MAX_NAME_LEN+1];
                if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
                sem_t* sem = sem_open(norm_name, 0);
                if (sem != SEM_FAILED) {
                    struct spm_ip_semaphore* s = malloc(sizeof(*s));
                    if (!s) {
                        sem_close(sem);
                        return SPM_IP_FAILED;
                    }
                    s->sem_ptr = sem;
                    s->name_offset = 0;
                    fprintf(stderr, "named_semaphore_find: falling back to sem_open for name='%s', sem=%p\n", name, (void*)sem);
                    *semaphore = (spm_ip_semaphore_t*)s;
                    return SPM_IP_SUCCESS;
                } else {
                    fprintf(stderr, "named_semaphore_find: sem_open fallback failed for name='%s'\n", name);
                    return SPM_IP_FAILED;
                }
            }
#endif
        }
    } else {
        fprintf(stderr, "named_semaphore_find: registry miss for name='%s'\n", name);
    }
    /* not found in registry or unsupported case */
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_post(spm_ip_semaphore_t* semaphore) {
    if (!semaphore) return SPM_IP_FAILED;
#ifdef _WIN32
    struct spm_ip_semaphore* s = (void*)semaphore;
    if (!ReleaseSemaphore(s->handle,1,NULL)) return SPM_IP_FAILED;
    return SPM_IP_SUCCESS;
#else
    struct spm_ip_semaphore* s = (void*)semaphore;
    sem_t* target = s->sem_ptr ? s->sem_ptr : &s->sem_inline;
    if (sem_post(target) == 0) return SPM_IP_SUCCESS;
    return SPM_IP_FAILED;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_wait(spm_ip_semaphore_t* semaphore) {
    if (!semaphore) return SPM_IP_FAILED;
#ifdef _WIN32
    struct spm_ip_semaphore* s=(void*)semaphore;
    DWORD r = WaitForSingleObject(s->handle, INFINITE);
    return (r==WAIT_OBJECT_0)?SPM_IP_SUCCESS:SPM_IP_FAILED;
#else
    struct spm_ip_semaphore* s=(void*)semaphore;
    sem_t* target = s->sem_ptr ? s->sem_ptr : &s->sem_inline;
    return (sem_wait(target) == 0) ? SPM_IP_SUCCESS : SPM_IP_FAILED;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_try_wait(spm_ip_semaphore_t* semaphore, bool* success) {
    if (!semaphore || !success) return SPM_IP_FAILED;
#ifdef _WIN32
    struct spm_ip_semaphore* s=(void*)semaphore;
    DWORD r = WaitForSingleObject(s->handle, 0);
    *success = (r==WAIT_OBJECT_0);
    return SPM_IP_SUCCESS;
#else
    struct spm_ip_semaphore* s=(void*)semaphore;
    sem_t* target = s->sem_ptr ? s->sem_ptr : &s->sem_inline;
    int r = sem_trywait(target);
    *success = (r==0);
    return SPM_IP_SUCCESS;
#endif
}

/* Condition: simplified using OS primitive (POSIX pthread_cond in shared memory or Windows event) */
struct spm_ip_condition {
#ifdef _WIN32
    HANDLE handle;
#else
    pthread_cond_t cond;
    pthread_mutex_t mutex; /* internal mutex used with pthread_cond_wait */
#endif
    uint64_t name_offset;
};

SPM_IP_API spm_ip_error_t spm_ip_named_condition_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition) {
    if (!shm_mgr || !name || !condition) return SPM_IP_FAILED;
#ifdef _WIN32
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    HANDLE h = CreateEventA(NULL, TRUE, FALSE, norm_name);
    if (!h) return SPM_IP_FAILED;
    struct spm_ip_condition* c = malloc(sizeof(*c)); c->handle = h; c->name_offset=0;
    register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_COND, name, 0);
    *condition = (spm_ip_condition_t*)c; return SPM_IP_SUCCESS;
#else
    struct spm_ip_condition* c = malloc(sizeof(*c));
    if (!c) return SPM_IP_FAILED;
    pthread_condattr_t cattr; pthread_condattr_init(&cattr); pthread_condattr_setpshared(&cattr, PTHREAD_PROCESS_SHARED);
    if (pthread_cond_init(&c->cond, &cattr) != 0) { free(c); return SPM_IP_FAILED; }
    /* initialize internal mutex for condition variable */
    pthread_mutexattr_t mattr; pthread_mutexattr_init(&mattr); pthread_mutexattr_setpshared(&mattr, PTHREAD_PROCESS_SHARED);
    if (pthread_mutex_init(&c->mutex, &mattr) != 0) { pthread_cond_destroy(&c->cond); free(c); return SPM_IP_FAILED; }
    c->name_offset=0;
    register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_COND, name, 0);
    *condition = (spm_ip_condition_t*)c; return SPM_IP_SUCCESS;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_named_condition_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition) {
    if (!shm_mgr || !name || !condition) return SPM_IP_FAILED;
    /* consult registry first */
    struct spm_ip_sync_object_entry* e = NULL;
    if (find_sync_object_by_name(shm_mgr, name, &e, NULL) == SPM_IP_SUCCESS) {
        if (e->type == SPM_IP_SYNC_TYPE_COND) {
#ifdef _WIN32
            {
                char norm_name[SPM_IP_MAX_NAME_LEN+1];
                if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
                HANDLE h = OpenEventA(EVENT_ALL_ACCESS, FALSE, norm_name);
                if (!h) return SPM_IP_FAILED;
                struct spm_ip_condition* c = malloc(sizeof(*c)); c->handle = h; c->name_offset=0;
                *condition = (spm_ip_condition_t*)c; return SPM_IP_SUCCESS;
            }
#else
            /* POSIX condition objects in our implementation are not globally discoverable
             * via name unless we stored their offsets; the registry contains entries for named
             * conditions but object_offset is 0 for POSIX in this implementation.
             * Fall back to failure so callers create/find using shared registry patterns.
             */
            return SPM_IP_FAILED;
#endif
        }
    }
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_condition_notify_all(spm_ip_condition_t* condition) {
    if (!condition) return SPM_IP_FAILED;
#ifdef _WIN32
    struct spm_ip_condition* c=(void*)condition;
    if (!PulseEvent(c->handle)) return SPM_IP_FAILED;
    return SPM_IP_SUCCESS;
#else
    struct spm_ip_condition* c=(void*)condition;
    if (pthread_cond_broadcast(&c->cond)==0) return SPM_IP_SUCCESS;
    return SPM_IP_FAILED;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_condition_wait(spm_ip_condition_t* condition, spm_ip_mutex_t* mutex) {
    if (!condition || !mutex) return SPM_IP_FAILED;
#ifdef _WIN32
    /* Windows: wait on event with releasing mutex is complex; simplified as wait with infinite */
    struct spm_ip_condition* c=(void*)condition;
    DWORD r = WaitForSingleObject(c->handle, INFINITE);
    return (r==WAIT_OBJECT_0)?SPM_IP_SUCCESS:SPM_IP_FAILED;
#else
    struct spm_ip_condition* c=(void*)condition;
    struct spm_ip_mutex* m=(void*)mutex;
    /* Use internal pthread mutex to wait; release user-space mutex around wait */
    pthread_mutex_lock(&c->mutex);
    spm_ip_mutex_unlock(mutex);
    int r = pthread_cond_wait(&c->cond, &c->mutex);
    pthread_mutex_unlock(&c->mutex);
    spm_ip_mutex_lock(mutex);
    return (r==0)?SPM_IP_SUCCESS:SPM_IP_FAILED;
#endif
}

/* End of file */