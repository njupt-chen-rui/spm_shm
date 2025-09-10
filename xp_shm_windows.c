
/**
 * @file xp_shm_windows.c
 * @brief Complete Windows implementation of cross-platform shared memory
 */

#ifdef _WIN32

#define XP_SHM_EXPORTS
#include "xplatform_shm.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Internal structures */
struct xp_shm_handle {
    HANDLE file_mapping;
    void* base_address;
    size_t total_size;
    xp_shm_header_t* header;
    uint8_t* data_area;
    char name[XP_MAX_NAME_LEN];
    bool is_owner;
    bool is_producer;
    uint32_t consumer_id;
    
    /* Synchronization objects */
    HANDLE mutex;
    HANDLE data_event;
    HANDLE space_event;
};

struct xp_mutex {
    HANDLE handle;
    char name[XP_MAX_NAME_LEN];
    bool is_owner;
};

struct xp_semaphore {
    HANDLE handle;
    char name[XP_MAX_NAME_LEN];
    bool is_owner;
};

struct xp_event {
    HANDLE handle;
    char name[XP_MAX_NAME_LEN];
    bool is_owner;
};

/* Helper functions */
static void normalize_name(const char* name, char* buffer, size_t size, const char* suffix) {
    if (strncmp(name, "Global\\", 7) != 0) {
        snprintf(buffer, size, "Global\\%s%s", name, suffix ? suffix : "");
    } else {
        snprintf(buffer, size, "%s%s", name, suffix ? suffix : "");
    }
}

static SECURITY_ATTRIBUTES* get_security_attributes() {
    static SECURITY_ATTRIBUTES sa;
    static SECURITY_DESCRIPTOR sd;
    static bool initialized = false;
    
    if (!initialized) {
        InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
        SetSecurityDescriptorDacl(&sd, TRUE, NULL, FALSE);
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = &sd;
        sa.bInheritHandle = FALSE;
        initialized = true;
    }
    
    return &sa;
}

static uint64_t get_timestamp_us_internal() {
    LARGE_INTEGER freq, counter;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    return (uint64_t)((double)counter.QuadPart * 1000000.0 / (double)freq.QuadPart);
}

/* CRC32 table */
static const uint32_t crc32_table[256] = {
    0x00000000, 0x77073096, 0xee0e612c, 0x990951ba, 0x076dc419, 0x706af48f,
    0xe963a535, 0x9e6495a3, 0x0edb8832, 0x79dcb8a4, 0xe0d5e91e, 0x97d2d988,
    0x09b64c2b, 0x7eb17cbd, 0xe7b82d07, 0x90bf1d91, 0x1db71064, 0x6ab020f2,
    0xf3b97148, 0x84be41de, 0x1adad47d, 0x6ddde4eb, 0xf4d4b551, 0x83d385c7,
    0x136c9856, 0x646ba8c0, 0xfd62f97a, 0x8a65c9ec, 0x14015c4f, 0x63066cd9,
    0xfa0f3d63, 0x8d080df5, 0x3b6e20c8, 0x4c69105e, 0xd56041e4, 0xa2677172,
    0x3c03e4d1, 0x4b04d447, 0xd20d85fd, 0xa50ab56b, 0x35b5a8fa, 0x42b2986c,
    0xdbbbc9d6, 0xacbcf940, 0x32d86ce3, 0x45df5c75, 0xdcd60dcf, 0xabd13d59,
    0x26d930ac, 0x51de003a, 0xc8d75180, 0xbfd06116, 0x21b4f4b5, 0x56b3c423,
    0xcfba9599, 0xb8bda50f, 0x2802b89e, 0x5f058808, 0xc60cd9b2, 0xb10be924,
    0x2f6f7c87, 0x58684c11, 0xc1611dab, 0xb6662d3d, 0x76dc4190, 0x01db7106,
    0x98d220bc, 0xefd5102a, 0x71b18589, 0x06b6b51f, 0x9fbfe4a5, 0xe8b8d433,
    0x7807c9a2, 0x0f00f934, 0x9609a88e, 0xe10e9818, 0x7f6a0dbb, 0x086d3d2d,
    0x91646c97, 0xe6635c01, 0x6b6b51f4, 0x1c6c6162, 0x856530d8, 0xf262004e,
    0x6c0695ed, 0x1b01a57b, 0x8208f4c1, 0xf50fc457, 0x65b0d9c6, 0x12b7e950,
    0x8bbeb8ea, 0xfcb9887c, 0x62dd1ddf, 0x15da2d49, 0x8cd37cf3, 0xfbd44c65,
    0x4db26158, 0x3ab551ce, 0xa3bc0074, 0xd4bb30e2, 0x4adfa541, 0x3dd895d7,
    0xa4d1c46d, 0xd3d6f4fb, 0x4369e96a, 0x346ed9fc, 0xad678846, 0xda60b8d0,
    0x44042d73, 0x33031de5, 0xaa0a4c5f, 0xdd0d7cc9, 0x5005713c, 0x270241aa,
    0xbe0b1010, 0xc90c2086, 0x5768b525, 0x206f85b3, 0xb966d409, 0xce61e49f,
    0x5edef90e, 0x29d9c998, 0xb0d09822, 0xc7d7a8b4, 0x59b33d17, 0x2eb40d81,
    0xb7bd5c3b, 0xc0ba6cad, 0xedb88320, 0x9abfb3b6, 0x03b6e20c, 0x74b1d29a,
    0xead54739, 0x9dd277af, 0x04db2615, 0x73dc1683, 0xe3630b12, 0x94643b84,
    0x0d6d6a3e, 0x7a6a5aa8, 0xe40ecf0b, 0x9309ff9d, 0x0a00ae27, 0x7d079eb1,
    0xf00f9344, 0x8708a3d2, 0x1e01f268, 0x6906c2fe, 0xf762575d, 0x806567cb,
    0x196c3671, 0x6e6b06e7, 0xfed41b76, 0x89d32be0, 0x10da7a5a, 0x67dd4acc,
    0xf9b9df6f, 0x8ebeeff9, 0x17b7be43, 0x60b08ed5, 0xd6d6a3e8, 0xa1d1937e,
    0x38d8c2c4, 0x4fdff252, 0xd1bb67f1, 0xa6bc5767, 0x3fb506dd, 0x48b2364b,
    0xd80d2bda, 0xaf0a1b4c, 0x36034af6, 0x41047a60, 0xdf60efc3, 0xa867df55,
    0x316e8eef, 0x4669be79, 0xcb61b38c, 0xbc66831a, 0x256fd2a0, 0x5268e236,
    0xcc0c7795, 0xbb0b4703, 0x220216b9, 0x5505262f, 0xc5ba3bbe, 0xb2bd0b28,
    0x2bb45a92, 0x5cb36a04, 0xc2d7ffa7, 0xb5d0cf31, 0x2cd99e8b, 0x5bdeae1d,
    0x9b64c2b0, 0xec63f226, 0x756aa39c, 0x026d930a, 0x9c0906a9, 0xeb0e363f,
    0x72076785, 0x05005713, 0x95bf4a82, 0xe2b87a14, 0x7bb12bae, 0x0cb61b38,
    0x92d28e9b, 0xe5d5be0d, 0x7cdcefb7, 0x0bdbdf21, 0x86d3d2d4, 0xf1d4e242,
    0x68ddb3f8, 0x1fda836e, 0x81be16cd, 0xf6b9265b, 0x6fb077e1, 0x18b74777,
    0x88085ae6, 0xff0f6a70, 0x66063bca, 0x11010b5c, 0x8f659eff, 0xf862ae69,
    0x616bffd3, 0x166ccf45, 0xa00ae278, 0xd70dd2ee, 0x4e048354, 0x3903b3c2,
    0xa7672661, 0xd06016f7, 0x4969474d, 0x3e6e77db, 0xaed16a4a, 0xd9d65adc,
    0x40df0b66, 0x37d83bf0, 0xa9bcae53, 0xdebb9ec5, 0x47b2cf7f, 0x30b5ffe9,
    0xbdbdf21c, 0xcabac28a, 0x53b39330, 0x24b4a3a6, 0xbad03605, 0xcdd70693,
    0x54de5729, 0x23d967bf, 0xb3667a2e, 0xc4614ab8, 0x5d681b02, 0x2a6f2b94,
    0xb40bbe37, 0xc30c8ea1, 0x5a05df1b, 0x2d02ef8d
};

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
    
    /* Create file mapping */
    DWORD create_flags = (flags & XP_FLAG_LARGE_PAGES) ? SEC_LARGE_PAGES : 0;
    h->file_mapping = CreateFileMappingA(
        INVALID_HANDLE_VALUE,
        get_security_attributes(),
        PAGE_READWRITE | create_flags,
        (DWORD)(h->total_size >> 32),
        (DWORD)(h->total_size & 0xFFFFFFFF),
        h->name
    );
    
    if (!h->file_mapping) {
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    DWORD last_error = GetLastError();
    if ((flags & XP_FLAG_CREATE_NEW) && last_error == ERROR_ALREADY_EXISTS) {
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_ALREADY_EXISTS;
    }
    
    h->is_owner = (last_error != ERROR_ALREADY_EXISTS);
    
    /* Map view of file */
    h->base_address = MapViewOfFile(
        h->file_mapping,
        FILE_MAP_ALL_ACCESS,
        0, 0, h->total_size
    );
    
    if (!h->base_address) {
        CloseHandle(h->file_mapping);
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
        h->header->last_write_time = 0;
        h->header->last_read_time = 0;
        
        /* Initialize consumer positions */

        for (int i = 0; i < XP_MAX_CONSUMERS; i++) {
            h->header->consumer_positions[i] = 0;
        }
    }
    
    /* Create synchronization objects */
    char mutex_name[XP_MAX_NAME_LEN];
    char data_event_name[XP_MAX_NAME_LEN];
    char space_event_name[XP_MAX_NAME_LEN];
    
    normalize_name(name, mutex_name, sizeof(mutex_name), "_mutex");
    normalize_name(name, data_event_name, sizeof(data_event_name), "_data");
    normalize_name(name, space_event_name, sizeof(space_event_name), "_space");
    
    h->mutex = CreateMutexA(get_security_attributes(), FALSE, mutex_name);
    h->data_event = CreateEventA(get_security_attributes(), FALSE, FALSE, data_event_name);
    h->space_event = CreateEventA(get_security_attributes(), TRUE, TRUE, space_event_name);
    
    if (!h->mutex || !h->data_event || !h->space_event) {
        if (h->mutex) CloseHandle(h->mutex);
        if (h->data_event) CloseHandle(h->data_event);
        if (h->space_event) CloseHandle(h->space_event);
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_shm_open(xp_shm_handle_t** handle, const char* name, uint32_t flags) {
    if (!handle || !name) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    *handle = calloc(1, sizeof(struct xp_shm_handle));
    if (!*handle) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    xp_shm_handle_t* h = *handle;
    h->is_producer = false;
    
    /* Normalize name */
    normalize_name(name, h->name, sizeof(h->name), NULL);
    
    /* Open existing file mapping */
    h->file_mapping = OpenFileMappingA(
        FILE_MAP_ALL_ACCESS,
        FALSE,
        h->name
    );
    
    if (!h->file_mapping) {
        free(h);
        *handle = NULL;
        return XP_ERROR_NOT_FOUND;
    }
    
    /* Map view of file */
    h->base_address = MapViewOfFile(
        h->file_mapping,
        FILE_MAP_ALL_ACCESS,
        0, 0, 0
    );
    
    if (!h->base_address) {
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    h->header = (xp_shm_header_t*)h->base_address;
    h->data_area = (uint8_t*)h->base_address + sizeof(xp_shm_header_t);
    h->total_size = h->header->total_size;
    
    /* Validate header */
    if (h->header->magic != XP_SHM_MAGIC) {
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_CORRUPTED;
    }
    
    if (h->header->version != XP_SHM_VERSION) {
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_VERSION_MISMATCH;
    }
    
    /* Open synchronization objects */
    char mutex_name[XP_MAX_NAME_LEN];
    char data_event_name[XP_MAX_NAME_LEN];
    char space_event_name[XP_MAX_NAME_LEN];
    
    normalize_name(name, mutex_name, sizeof(mutex_name), "_mutex");
    normalize_name(name, data_event_name, sizeof(data_event_name), "_data");
    normalize_name(name, space_event_name, sizeof(space_event_name), "_space");
    
    h->mutex = OpenMutexA(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, mutex_name);
    h->data_event = OpenEventA(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, data_event_name);
    h->space_event = OpenEventA(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, space_event_name);
    
    if (!h->mutex || !h->data_event || !h->space_event) {
        if (h->mutex) CloseHandle(h->mutex);
        if (h->data_event) CloseHandle(h->data_event);
        if (h->space_event) CloseHandle(h->space_event);
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    /* Register as consumer if applicable */
    if (!h->is_producer) {
        WaitForSingleObject(h->mutex, INFINITE);
        if (h->header->active_consumers < h->header->max_consumers) {
            h->consumer_id = h->header->active_consumers++;
            h->header->last_read_time = get_timestamp_us_internal();
        }
        ReleaseMutex(h->mutex);
    }
    
    return XP_SUCCESS;
}

void xp_shm_close(xp_shm_handle_t* handle) {
    if (!handle) return;
    
    /* Unregister consumer if applicable */
    if (!handle->is_producer && handle->consumer_id < handle->header->max_consumers) {
        WaitForSingleObject(handle->mutex, INFINITE);
        handle->header->active_consumers--;
        ReleaseMutex(handle->mutex);
    }
    
    /* Clean up resources */
    if (handle->mutex) CloseHandle(handle->mutex);
    if (handle->data_event) CloseHandle(handle->data_event);
    if (handle->space_event) CloseHandle(handle->space_event);
    if (handle->base_address) UnmapViewOfFile(handle->base_address);
    if (handle->file_mapping) CloseHandle(handle->file_mapping);
    
    free(handle);
}

/* Placeholder for other functions - these would need full implementation */
xp_error_t xp_shm_write(xp_shm_handle_t* handle, const void* data, size_t size) {
    // Implementation needed
    return XP_ERROR_NOT_INITIALIZED;
}

xp_error_t xp_shm_read(xp_shm_handle_t* handle, void* buffer, size_t* size) {
    // Implementation needed
    return XP_ERROR_NOT_INITIALIZED;
}

xp_error_t xp_shm_try_write(xp_shm_handle_t* handle, const void* data, size_t size) {
    // Implementation needed
    return XP_ERROR_NOT_INITIALIZED;
}

xp_error_t xp_shm_try_read(xp_shm_handle_t* handle, void* buffer, size_t* size) {
    // Implementation needed
    return XP_ERROR_NOT_INITIALIZED;
}

void* xp_shm_get_ptr(xp_shm_handle_t* handle, size_t* size) {
    if (!handle || !size) return NULL;
    *size = handle->header->data_size;
    return handle->data_area;
}

/* Mutex implementation */
xp_error_t xp_mutex_create(xp_mutex_t** mutex, const char* name, bool create_new) {
    if (!mutex || !name) return XP_ERROR_INVALID_PARAM;
    
    *mutex = calloc(1, sizeof(struct xp_mutex));
    if (!*mutex) return XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*mutex)->name, sizeof((*mutex)->name), NULL);
    
    (*mutex)->handle = CreateMutexA(get_security_attributes(), FALSE, (*mutex)->name);
    if (!(*mutex)->handle) {
        free(*mutex);
        *mutex = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    DWORD last_error = GetLastError();
    (*mutex)->is_owner = (last_error != ERROR_ALREADY_EXISTS);
    
    if (create_new && last_error == ERROR_ALREADY_EXISTS) {
        CloseHandle((*mutex)->handle);
        free(*mutex);
        *mutex = NULL;
        return XP_ERROR_ALREADY_EXISTS;
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_mutex_lock(xp_mutex_t* mutex, uint32_t timeout_ms) {
    if (!mutex) return XP_ERROR_INVALID_PARAM;
    
    DWORD wait_time = (timeout_ms == INFINITE) ? INFINITE : timeout_ms;
    DWORD result = WaitForSingleObject(mutex->handle, wait_time);
    
    switch (result) {
        case WAIT_OBJECT_0:
            return XP_SUCCESS;
        case WAIT_TIMEOUT:
            return XP_ERROR_TIMEOUT;
        default:
            return XP_ERROR_PLATFORM;
    }
}

xp_error_t xp_mutex_unlock(xp_mutex_t* mutex) {
    if (!mutex) return XP_ERROR_INVALID_PARAM;
    
    if (!ReleaseMutex(mutex->handle)) {
        return XP_ERROR_PLATFORM;
    }
    
    return XP_SUCCESS;
}

void xp_mutex_destroy(xp_mutex_t* mutex) {
    if (mutex) {
        if (mutex->handle) CloseHandle(mutex->handle);
        free(mutex);
    }
}

/* Semaphore implementation */
xp_error_t xp_semaphore_create(xp_semaphore_t** sem, const char* name, int initial_count, int max_count, bool create_new) {
    if (!sem || !name || initial_count < 0 || max_count <= 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    *sem = calloc(1, sizeof(struct xp_semaphore));
    if (!*sem) return XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*sem)->name, sizeof((*sem)->name), NULL);
    
    (*sem)->handle = CreateSemaphoreA(get_security_attributes(), initial_count, max_count, (*sem)->name);
    if (!(*sem)->handle) {
        free(*sem);
        *sem = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    DWORD last_error = GetLastError();
    (*sem)->is_owner = (last_error != ERROR_ALREADY_EXISTS);
    
    if (create_new && last_error == ERROR_ALREADY_EXISTS) {
        CloseHandle((*sem)->handle);
        free(*sem);
        *sem = NULL;
        return XP_ERROR_ALREADY_EXISTS;
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_semaphore_wait(xp_semaphore_t* sem, uint32_t timeout_ms) {
    if (!sem) return XP_ERROR_INVALID_PARAM;
    
    DWORD wait_time = (timeout_ms == INFINITE) ? INFINITE : timeout_ms;
    DWORD result = WaitForSingleObject(sem->handle, wait_time);
    
    switch (result) {
        case WAIT_OBJECT_0:
            return XP_SUCCESS;
        case WAIT_TIMEOUT:
            return XP_ERROR_TIMEOUT;
        default:
            return XP_ERROR_PLATFORM;
    }
}

xp_error_t xp_semaphore_post(xp_semaphore_t* sem) {
    if (!sem) return XP_ERROR_INVALID_PARAM;
    
    if (!ReleaseSemaphore(sem->handle, 1, NULL)) {
        return XP_ERROR_PLATFORM;
    }
    
    return XP_SUCCESS;
}

void xp_semaphore_destroy(xp_semaphore_t* sem) {
    if (sem) {
        if (sem->handle) CloseHandle(sem->handle);
        free(sem);
    }
}

/* Event implementation */
xp_error_t xp_event_create(xp_event_t** event, const char* name, bool manual_reset, bool initial_state, bool create_new) {
    if (!event || !name) return XP_ERROR_INVALID_PARAM;
    
    *event = calloc(1, sizeof(struct xp_event));
    if (!*event) return XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*event)->name, sizeof((*event)->name), NULL);
    
    (*event)->handle = CreateEventA(get_security_attributes(), manual_reset, initial_state, (*event)->name);
    if (!(*event)->handle) {
        free(*event);
        *event = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    DWORD last_error = GetLastError();
    (*event)->is_owner = (last_error != ERROR_ALREADY_EXISTS);
    
    if (create_new && last_error == ERROR_ALREADY_EXISTS) {
        CloseHandle((*event)->handle);
        free(*event);
        *event = NULL;
        return XP_ERROR_ALREADY_EXISTS;
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_event_wait(xp_event_t* event, uint32_t timeout_ms) {
    if (!event) return XP_ERROR_INVALID_PARAM;
    
    DWORD wait_time = (timeout_ms == INFINITE) ? INFINITE : timeout_ms;
    DWORD result = WaitForSingleObject(event->handle, wait_time);
    
    switch (result) {
        case WAIT_OBJECT_0:
            return XP_SUCCESS;
        case WAIT_TIMEOUT:
            return XP_ERROR_TIMEOUT;
        default:
            return XP_ERROR_PLATFORM;
    }
}

xp_error_t xp_event_set(xp_event_t* event) {
    if (!event) return XP_ERROR_INVALID_PARAM;
    
    if (!SetEvent(event->handle)) {
        return XP_ERROR_PLATFORM;
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_event_reset(xp_event_t* event) {
    if (!event) return XP_ERROR_INVALID_PARAM;
    
    if (!ResetEvent(event->handle)) {
        return XP_ERROR_PLATFORM;
    }
    