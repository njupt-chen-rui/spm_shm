
/**
 * @file xplatform_shm_windows.c
 * @brief Windows implementation of cross-platform shared memory
 */

#ifdef _WIN32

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
            h->header->consumer_ids[i] = 0;
        }
    } else {
        /* Validate existing shared memory */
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
    }
    
    /* Create synchronization objects */
    char sync_name[XP_MAX_NAME_LEN];
    
    /* Mutex */
    normalize_name(name, sync_name, sizeof(sync_name), "_mutex");
    h->mutex = CreateMutexA(get_security_attributes(), FALSE, sync_name);
    if (!h->mutex) {
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    /* Data available event */
    normalize_name(name, sync_name, sizeof(sync_name), "_data");
    h->data_event = CreateEventA(get_security_attributes(), TRUE, FALSE, sync_name);
    if (!h->data_event) {
        CloseHandle(h->mutex);
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    /* Space available event */
    normalize_name(name, sync_name, sizeof(sync_name), "_space");
    h->space_event = CreateEventA(get_security_attributes(), TRUE, TRUE, sync_name);
    if (!h->space_event) {
        CloseHandle(h->data_event);
        CloseHandle(h->mutex);
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return XP_ERROR_PLATFORM;
    }
    
    return XP_SUCCESS;
}

xp_error_t xp_shm_open(xp_shm_handle_t** handle, const char* name, bool is_producer) {
    if (!handle || !name) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Try to open existing shared memory */
    xp_error_t result = xp_shm_create(handle, name, 0, 0);
    if (result == XP_SUCCESS && *handle) {
        (*handle)->is_producer = is_producer;
        (*handle)->is_owner = false;
        
        if (!is_producer) {
            /* Register as consumer */
            uint32_t consumer_id;
            result = xp_shm_register_consumer(*handle, &consumer_id);
            if (result != XP_SUCCESS) {
                xp_shm_close(*handle);
                *handle = NULL;
                return result;
            }
            (*handle)->consumer_id = consumer_id;
        }
    }
    
    return result;
}

void* xp_shm_get_address(xp_shm_handle_t* handle) {
    return handle ? handle->data_area : NULL;
}

size_t xp_shm_get_size(xp_shm_handle_t* handle) {
    return handle ? handle->header->data_size : 0;
}

xp_shm_header_t* xp_shm_get_header(xp_shm_handle_t* handle) {
    return handle ? handle->header : NULL;
}

void xp_shm_close(xp_shm_handle_t* handle) {
    if (!handle) return;
    
    /* Unregister consumer if applicable */
    if (!handle->is_producer && handle->consumer_id > 0) {
        xp_shm_unregister_consumer(handle, handle->consumer_id);
    }
    
    /* Close synchronization objects */
    if (handle->mutex) CloseHandle(handle->mutex);
    if (handle->data_event) CloseHandle(handle->data_event);
    if (handle->space_event) CloseHandle(handle->space_event);
    
    /* Unmap and close file mapping */
    if (handle->base_address) UnmapViewOfFile(handle->base_address);
    if (handle->file_mapping) CloseHandle(handle->file_mapping);
    
    free(handle);
}

void xp_shm_unlink(const char* name) {
    /* Windows automatically cleans up when all handles are closed */
    /* This function is provided for API compatibility */
}

/* Ring buffer operations */
xp_error_t xp_shm_write(xp_shm_handle_t* handle, uint32_t type, const void* data, size_t size, uint32_t timeout_ms) {
    if (!handle || !data || size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    if (!handle->is_producer) {
        return XP_ERROR_ACCESS_DENIED;
    }
    
    size_t total_size = sizeof(xp_message_t) + size;
    if (total_size > handle->header->data_size) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Wait for space */
    DWORD wait_time = (timeout_ms == INFINITE) ? INFINITE : timeout_ms;
    DWORD wait_result = WaitForSingleObject(handle->space_event, wait_time);
    if (wait_result == WAIT_TIMEOUT) {
        return XP_ERROR_TIMEOUT;
    }
    if (wait_result != WAIT_OBJECT_0) {
        return XP_ERROR_PLATFORM;
    }
    
    /* Lock mutex */
    wait_result = WaitForSingleObject(handle->mutex, wait_time);
    if (wait_result == WAIT_TIMEOUT) {
        return XP_ERROR_TIMEOUT;
    }
    if (wait_result != WAIT_OBJECT_0) {
        return XP_ERROR_PLATFORM;
    }
    
    /* Check available space */
    uint64_t available_space = handle->header->data_size - 
                              (handle->header->write_pos - handle->header->read_pos);
    
    if (available_space < total_size) {
        ReleaseMutex(handle->mutex);
        ResetEvent(handle->space_event);
        InterlockedIncrement((LONG*)&handle->header->overflow_count);
        return XP_ERROR_BUFFER_FULL;
    }
    
    /* Write message */
    uint64_t write_pos = handle->header->write_pos % handle->header->data_size;
    xp_message_t* msg = (xp_message_t*)(handle->data_area + write_pos);
    
    msg->size = (uint32_t)size;
    msg->type = type;
    msg->timestamp = get_timestamp_us_internal();
    msg->sequence = InterlockedIncrement((LONG*)&handle->header->sequence);
    msg->flags = 0;
    msg->checksum = xp_crc32(data, size);
    
    /* Handle wrap-around */
    if (write_pos + total_size <= handle->header->data_size) {
        memcpy(msg->data, data, size);
    } else {
        /* Message wraps around */
        size_t first_part = handle->header->data_size - write_pos - sizeof(xp_message_t);
        memcpy(msg->data, data, first_part);
        memcpy(handle->data_area, (uint8_t*)data + first_part, size - first_part);
    }
    
    /* Update header */
    handle->header->write_pos += total_size;
    InterlockedIncrement((LONG*)&handle->header->item_count);
    InterlockedIncrement64((LONGLONG*)&handle->header->total_writes);
    handle->header->last_write_time = msg->timestamp;
    
    /* Signal data available */
    SetEvent(handle->data_event);
    
    /* Release mutex */
    ReleaseMutex(handle->mutex);
    
    return XP_SUCCESS;
}

xp_error_t xp_shm_read(xp_shm_handle_t* handle, uint32_t* type, void* buffer, size_t* size, uint32_t timeout_ms) {
    if (!handle || !buffer || !size || *size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* Wait for data */
    DWORD wait_time = (timeout_ms == INFINITE) ? INFINITE : timeout_ms;
    DWORD wait_result = WaitForSingleObject(handle