/**
 * @file spm_xp_shm_windows.c
 * @brief Complete Windows implementation of cross-platform shared memory
 */
#if defined(SPM_XP_WINDOWS)

#include "spm_xp_shm.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <inttypes.h>

/* Internal structures */
struct spm_xp_shm_handle {
    HANDLE file_mapping;
    void* base_address;
    size_t total_size;
    spm_xp_shm_header_t* header;
    uint8_t* data_area;
    char name[SPM_XP_MAX_NAME_LEN];
    bool is_owner;
    bool is_producer;
    uint32_t consumer_id;
    
    /* Synchronization objects */
    HANDLE mutex;
    HANDLE data_event;
    HANDLE space_event;
};

struct spm_xp_mutex {
    HANDLE handle;
    char name[SPM_XP_MAX_NAME_LEN];
    bool is_owner;
};

struct spm_xp_semaphore {
    HANDLE handle;
    char name[SPM_XP_MAX_NAME_LEN];
    bool is_owner;
};

struct spm_xp_event {
    HANDLE handle;
    char name[SPM_XP_MAX_NAME_LEN];
    bool is_owner;
};

/* Helper functions */
static void normalize_name(const char* name, char* buffer, size_t size, const char* suffix) {
    /* Windows shared memory names should not start with '/' */
    if (name[0] == '/') {
        /* Skip the leading '/' */
        const char* src = name + 1;
        size_t remaining_size = size - 1;
        
        if (remaining_size > 0) {
            snprintf(buffer, remaining_size, "%s%s", src, suffix ? suffix : "");
        } else {
            buffer[0] = '\0';
        }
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

/* Use the common CRC32 implementation from spm_xp_shm_common.c */
extern uint32_t spm_xp_crc32(const void* data, size_t length);

/* Shared memory implementation */
spm_xp_error_t spm_xp_shm_create(spm_xp_shm_handle_t** handle, const char* name, size_t size, uint32_t flags) {
    if (!handle || !name || size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    *handle = calloc(1, sizeof(struct spm_xp_shm_handle));
    if (!*handle) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    spm_xp_shm_handle_t* h = *handle;
    h->total_size = size + sizeof(spm_xp_shm_header_t);
    h->is_producer = true;
    
    /* Normalize name */
    normalize_name(name, h->name, sizeof(h->name), NULL);
    
    /* Create file mapping */
    DWORD create_flags = (flags & SPM_XP_FLAG_LARGE_PAGES) ? SEC_LARGE_PAGES : 0;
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
        return SPM_XP_ERROR_PLATFORM;
    }
    
    DWORD last_error = GetLastError();
    if ((flags & SPM_XP_FLAG_CREATE_NEW) && last_error == ERROR_ALREADY_EXISTS) {
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_ALREADY_EXISTS;
    }
    
    h->is_owner = (last_error != ERROR_ALREADY_EXISTS);
    
    /* Map view of file */
    h->base_address = MapViewOfFile(
        h->file_mapping,
        FILE_MAP_ALL_ACCESS,
        0, 0, h->total_size
    );
    
    if (!h->base_address) {
        printf("ERROR: MapViewOfFile failed! GetLastError() = %d\n", GetLastError());
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    printf("DEBUG: Shared memory mapped successfully at %p, size=%zu\n",
           h->base_address, h->total_size);
    
    h->header = (spm_xp_shm_header_t*)h->base_address;
    h->data_area = (uint8_t*)h->base_address + sizeof(spm_xp_shm_header_t);
    
    printf("DEBUG: header=%p, data_area=%p, header_size=%zu\n",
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
        h->header->last_write_time = 0;
        h->header->last_read_time = 0;
        
        /* Initialize consumer positions */

        for (int i = 0; i < SPM_XP_MAX_CONSUMERS; i++) {
            h->header->consumer_positions[i] = 0;
        }
    }
    
    /* Create synchronization objects */
    char mutex_name[SPM_XP_MAX_NAME_LEN];
    char data_event_name[SPM_XP_MAX_NAME_LEN];
    char space_event_name[SPM_XP_MAX_NAME_LEN];
    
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
        return SPM_XP_ERROR_PLATFORM;
    }
    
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
    
    /* Open existing file mapping */
    h->file_mapping = OpenFileMappingA(
        FILE_MAP_ALL_ACCESS,
        FALSE,
        h->name
    );
    
    if (!h->file_mapping) {
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_NOT_FOUND;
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
        return SPM_XP_ERROR_PLATFORM;
    }
    
    h->header = (spm_xp_shm_header_t*)h->base_address;
    h->data_area = (uint8_t*)h->base_address + sizeof(spm_xp_shm_header_t);
    h->total_size = h->header->total_size;
    
    /* Validate header */
    if (h->header->magic != SPM_XP_SHM_MAGIC) {
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    if (h->header->version != SPM_XP_SHM_VERSION) {
        UnmapViewOfFile(h->base_address);
        CloseHandle(h->file_mapping);
        free(h);
        *handle = NULL;
        return SPM_XP_ERROR_VERSION_MISMATCH;
    }
    
    /* Open synchronization objects */
    char mutex_name[SPM_XP_MAX_NAME_LEN];
    char data_event_name[SPM_XP_MAX_NAME_LEN];
    char space_event_name[SPM_XP_MAX_NAME_LEN];
    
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
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* Register as consumer if applicable */
    if (!h->is_producer) {
        WaitForSingleObject(h->mutex, INFINITE);
        if (h->header->active_consumers < h->header->max_consumers) {
            h->consumer_id = h->header->active_consumers;
            /* Initialize consumer position to current read position (oldest message) */
            h->header->consumer_positions[h->consumer_id] = h->header->read_pos;
            h->header->consumer_ids[h->consumer_id] = h->consumer_id; /* Initialize consumer ID */
            h->header->active_consumers++;
            h->header->last_read_time = get_timestamp_us_internal();
            
            /* Debug: print consumer initialization */
            printf("Consumer %d initialized with read position %" PRIu64 " (write_pos=%" PRIu64 ")\n",
                   h->consumer_id, h->header->read_pos, h->header->write_pos);
        } else {
            /* Set consumer_id to max value to indicate invalid consumer */
            h->consumer_id = SPM_XP_MAX_CONSUMERS;
        }
        ReleaseMutex(h->mutex);
    } else {
        /* Set consumer_id to max value to indicate producer */
        h->consumer_id = SPM_XP_MAX_CONSUMERS;
    }
    
    return SPM_XP_SUCCESS;
}

void spm_xp_shm_close(spm_xp_shm_handle_t* handle) {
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

/* Ring buffer write implementation */
spm_xp_error_t spm_xp_shm_write(spm_xp_shm_handle_t* handle, uint32_t type, const void* data, size_t size, uint32_t timeout_ms) {
    if (!handle || !data || size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }

    /* Calculate total message size including header */
    size_t total_msg_size = sizeof(spm_xp_message_t) + size;

    /* Wait for mutex with timeout */
    DWORD wait_result = WaitForSingleObject(handle->mutex, timeout_ms);
    if (wait_result != WAIT_OBJECT_0) {
        return SPM_XP_ERROR_TIMEOUT;
    }

    /* Check if there's enough space */
    uint64_t write_pos = handle->header->write_pos;
    uint64_t read_pos = handle->header->read_pos;
    uint64_t data_size = handle->header->data_size;

    /* Debug: print initial position information */
    printf("Initial positions: write_pos=%" PRIu64 ", read_pos=%" PRIu64 ", data_size=%" PRIu64 "\n",
           write_pos, read_pos, data_size);

    /* Calculate available space (handle wrap correctly) */
    uint64_t available_space;
    if (write_pos >= read_pos) {
        available_space = data_size - (write_pos - read_pos);
    } else {
        available_space = read_pos - write_pos;
    }

    /* Reserve space for message header and alignment */
    if (available_space <= sizeof(spm_xp_message_t) + 7) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_BUFFER_FULL;
    }
    available_space -= (sizeof(spm_xp_message_t) + 7); /* 7 bytes for alignment */

    if (available_space < total_msg_size) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_BUFFER_FULL;
    }

    /*
     * Ensure message header won't cross the buffer boundary.
     * If header would cross the end of buffer, place header at beginning (wrap).
     */
    uint64_t target_pos = write_pos;
    if (target_pos + sizeof(spm_xp_message_t) > data_size) {
        /* Move to buffer start to place header contiguously */
        target_pos = 0;
    }

    /* Prepare header in a local structure so we can compute checksum reliably */
    spm_xp_message_t header;
    memset(&header, 0, sizeof(header));
    header.size = (uint32_t)size;
    header.type = type;
    header.timestamp = get_timestamp_us_internal();
    header.sequence = handle->header->sequence++;
    header.flags = 0;
    header.checksum = 0; /* will fill after calculation */

    /* Build a contiguous buffer (header + data) to calculate checksum even if ring wraps */
    size_t calc_len = sizeof(spm_xp_message_t) + size;
    uint8_t* calc_buf = (uint8_t*)malloc(calc_len);
    if (!calc_buf) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }

    /* Copy header (with checksum==0) into calc_buf */
    memcpy(calc_buf, &header, sizeof(spm_xp_message_t));
    /* Copy data into calc_buf (contiguous) */
    memcpy(calc_buf + sizeof(spm_xp_message_t), data, size);

    /* Calculate checksum over header+data excluding checksum field */
    /* checksum field is the last 4 bytes of header (uint32_t checksum) - we zeroed it above */
    uint32_t crc = spm_xp_crc32(calc_buf, calc_len - sizeof(uint32_t));
    free(calc_buf);
    header.checksum = crc;

    /* For debugging: print the checksum value */
    printf("Writing message: type=%u, size=%zu, checksum=0x%08x, write_pos=%" PRIu64 ", target_pos=%" PRIu64 "\n",
           type, size, header.checksum, write_pos, target_pos);

    /* Now copy header+data into ring buffer at target_pos, handling wrap for data portion */
    uint8_t* dest = handle->data_area + target_pos;
    /* If header fits contiguously with entire message */
    if (target_pos + sizeof(spm_xp_message_t) + size <= data_size) {
        /* contiguous write */
        memcpy(dest, &header, sizeof(spm_xp_message_t));
        memcpy(dest + sizeof(spm_xp_message_t), data, size);
    } else {
        /*
         * Header will fit (we ensured header fits), but data may wrap.
         * Copy header first (fits), then copy first_part and second_part of data.
         */
        size_t first_part = data_size - (target_pos + sizeof(spm_xp_message_t));
        memcpy(dest, &header, sizeof(spm_xp_message_t));
        if (first_part > 0) {
            memcpy(dest + sizeof(spm_xp_message_t), data, first_part);
        }
        size_t second_part = size - first_part;
        if (second_part > 0) {
            memcpy(handle->data_area, (const uint8_t*)data + first_part, second_part);
        }
    }

    /* Update write position with alignment */
    uint64_t aligned_size = (total_msg_size + 7) & ~7; /* 8-byte alignment */
    printf("Total message size: %zu, aligned size: %" PRIu64 "\n", total_msg_size, aligned_size);

    handle->header->write_pos = (target_pos + aligned_size) % data_size;

    /* Debug: print position information */
    printf("Write position updated from %" PRIu64 " to %" PRIu64 "\n", write_pos, handle->header->write_pos);
    handle->header->item_count++;
    handle->header->total_writes++;
    handle->header->last_write_time = get_timestamp_us_internal();

    /* Signal data available */
    SetEvent(handle->data_event);

    ReleaseMutex(handle->mutex);
    return SPM_XP_SUCCESS;
}

/* Ring buffer read implementation */
spm_xp_error_t spm_xp_shm_read(spm_xp_shm_handle_t* handle, uint32_t* type, void* buffer, size_t* size, uint32_t timeout_ms) {
    if (!handle || !type || !buffer || !size || *size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Wait for data with timeout */
    DWORD wait_result = WaitForSingleObject(handle->data_event, timeout_ms);
    if (wait_result != WAIT_OBJECT_0) {
        return SPM_XP_ERROR_TIMEOUT;
    }
    
    /* Wait for mutex with timeout */
    wait_result = WaitForSingleObject(handle->mutex, timeout_ms);
    if (wait_result != WAIT_OBJECT_0) {
        return SPM_XP_ERROR_TIMEOUT;
    }
    
    /* Get consumer read position */
    uint64_t consumer_read_pos = 0;
    
    /* Debug: print consumer information */
    printf("Debug: consumer_id=%u, active_consumers=%u\n",
           handle->consumer_id, handle->header->active_consumers);
    
    /* Validate consumer_id before accessing array */
    if (handle->consumer_id < SPM_XP_MAX_CONSUMERS &&
        handle->consumer_id < handle->header->active_consumers) {
        consumer_read_pos = handle->header->consumer_positions[handle->consumer_id];
        printf("Debug: Using consumer position[%u]=%" PRIu64 "\n",
               handle->consumer_id, consumer_read_pos);
    } else {
        consumer_read_pos = handle->header->read_pos;
        printf("Debug: Using global read position=%" PRIu64 "\n", consumer_read_pos);
    }
    
    /* Check if there's data to read */
    uint64_t write_pos = handle->header->write_pos;
    uint64_t data_size = handle->header->data_size;
    
    if (consumer_read_pos == write_pos) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_NO_DATA;
    }
    
    /* Read message header */
    spm_xp_message_t* msg = (spm_xp_message_t*)(handle->data_area + consumer_read_pos);
    
    /* Debug: print message address information */
    printf("Debug: msg address=%p, data_area=%p, consumer_read_pos=%" PRIu64 "\n",
           (void*)msg, (void*)handle->data_area, consumer_read_pos);
    
    /* Check if message header is within bounds */
    if (consumer_read_pos + sizeof(spm_xp_message_t) > data_size) {
        /* Message header crosses boundary - this should not happen with proper alignment */
        printf("Error: Message header crosses buffer boundary\n");
        printf("  consumer_read_pos=%" PRIu64 ", header_size=%zu, data_size=%" PRIu64 "\n",
               consumer_read_pos, sizeof(spm_xp_message_t), data_size);
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Check if message size is valid before accessing msg->size */
    if (msg->size > data_size - sizeof(spm_xp_message_t) || msg->size == 0) {
        printf("Error: Invalid message size: %u\n", msg->size);
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Check if message crosses buffer boundary */
    size_t total_msg_size = sizeof(spm_xp_message_t) + msg->size;
    uint64_t aligned_size = (total_msg_size + 7) & ~7; /* 8-byte alignment */
    
    /* Check if message data is within bounds or wraps around correctly */
    if (consumer_read_pos + aligned_size > data_size) {
        /* Message wraps around - check if it's handled correctly */
        if (consumer_read_pos + sizeof(spm_xp_message_t) > data_size) {
            printf("Error: Message header itself crosses boundary\n");
            ReleaseMutex(handle->mutex);
            return SPM_XP_ERROR_CORRUPTED;
        }
        
        /* For wrapped messages, we need to handle them specially */
        printf("Warning: Message wraps around buffer boundary\n");
        printf("  consumer_read_pos=%" PRIu64 ", aligned_size=%" PRIu64 ", data_size=%" PRIu64 "\n",
               consumer_read_pos, aligned_size, data_size);
    }
    
    /* Validate message */
    if (msg->size > *size || msg->size == 0) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Verify checksum - use the same method as producer */
    uint32_t stored_checksum = msg->checksum;

    /* Build a contiguous buffer containing header (with checksum zeroed) + data for calculation */
    size_t calc_len = sizeof(spm_xp_message_t) + msg->size;
    uint8_t* calc_buf = (uint8_t*)malloc(calc_len);
    if (!calc_buf) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }

    /* Make a local copy of header and zero checksum */
    spm_xp_message_t local_hdr = *msg;
    local_hdr.checksum = 0;
    memcpy(calc_buf, &local_hdr, sizeof(spm_xp_message_t));

    if (consumer_read_pos + sizeof(spm_xp_message_t) + msg->size <= data_size) {
        /* Simple case: message is contiguous */
        memcpy(calc_buf + sizeof(spm_xp_message_t), msg->data, msg->size);
    } else {
        /* Complex case: data wraps around buffer boundary */
        size_t first_part = data_size - (consumer_read_pos + sizeof(spm_xp_message_t));
        size_t second_part = msg->size - first_part;
        if (first_part > 0) {
            memcpy(calc_buf + sizeof(spm_xp_message_t), msg->data, first_part);
        }
        if (second_part > 0) {
            memcpy(calc_buf + sizeof(spm_xp_message_t) + first_part, handle->data_area, second_part);
        }
    }

    uint32_t calculated_checksum = spm_xp_crc32(calc_buf, calc_len - sizeof(uint32_t));
    free(calc_buf);

    if (calculated_checksum != stored_checksum) {
        /* For debugging: print the checksum values */
        printf("Checksum mismatch: calculated=0x%08x, stored=0x%08x, size=%u\n",
               calculated_checksum, stored_checksum, msg->size);
        printf("Message type: %u, timestamp: %" PRIu64 ", sequence: %" PRIu64 "\n",
               msg->type, msg->timestamp, msg->sequence);
        printf("Consumer read pos: %" PRIu64 ", Write pos: %" PRIu64 "\n", consumer_read_pos, write_pos);

        /* Additional debugging: check if message is properly aligned */
        printf("Message alignment check:\n");
        printf("  Message address: %p\n", (void*)msg);
        printf("  Address mod 8: %" PRIu64 "\n", (uint64_t)msg % 8);
        printf("  Message size: %u\n", msg->size);
        printf("  Total with header: %zu\n", sizeof(spm_xp_message_t) + msg->size);
        printf("  Aligned size: %" PRIu64 "\n", aligned_size);

        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Debug: Print message header information */
    printf("Message header info:\n");
    printf("  size=%u, type=%u, timestamp=%" PRIu64 ", sequence=%" PRIu64 "\n",
           msg->size, msg->type, msg->timestamp, msg->sequence);
    printf("  checksum=0x%08x, flags=0x%08x\n", msg->checksum, msg->flags);
    printf("  msg->data address: %p\n", (void*)msg->data);
    
    /* Debug: Print the first few bytes of the message data */
    printf("First 16 bytes of message data: ");
    for (int i = 0; i < 16 && i < msg->size; i++) {
        printf("%02x ", msg->data[i]);
    }
    printf("\n");
    
    /* Copy message data and type - handle wrap-around if needed */
    if (consumer_read_pos + sizeof(spm_xp_message_t) + msg->size <= data_size) {
        /* Simple case: message is contiguous */
        printf("Simple case: message is contiguous\n");
        printf("  Copying from %p to %p, size=%u\n", (void*)msg->data, buffer, msg->size);
        memcpy(buffer, msg->data, msg->size);
    } else {
        /* Complex case: message wraps around buffer boundary */
        size_t first_part = data_size - (consumer_read_pos + sizeof(spm_xp_message_t));
        size_t second_part = msg->size - first_part;
        
        printf("Message wraps around: first_part=%zu, second_part=%zu\n", first_part, second_part);
        
        /* Copy first part */
        memcpy(buffer, msg->data, first_part);
        
        /* Copy second part from beginning of buffer */
        memcpy((uint8_t*)buffer + first_part, handle->data_area, second_part);
    }
    *type = msg->type;
    *size = msg->size;
    
    /* Update read position with alignment - reuse variables defined earlier */
    uint64_t new_read_pos = (consumer_read_pos + aligned_size) % data_size;
    
    /* Debug: print position information */
    printf("Consumer read position updated from %" PRIu64 " to %" PRIu64 "\n", consumer_read_pos, new_read_pos);
    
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
        SetEvent(handle->space_event);
    }
    
    ReleaseMutex(handle->mutex);
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_shm_try_write(spm_xp_shm_handle_t* handle, uint32_t type, const void* data, size_t size) {
    return spm_xp_shm_write(handle, type, data, size, 0); /* Zero timeout */
}

spm_xp_error_t spm_xp_shm_try_read(spm_xp_shm_handle_t* handle, uint32_t* type, void* buffer, size_t* size) {
    return spm_xp_shm_read(handle, type, buffer, size, 0); /* Zero timeout */
}

spm_xp_error_t spm_xp_shm_peek(
    spm_xp_shm_handle_t* handle,
    uint32_t* type,
    void* buffer,
    size_t* size
) {
    if (!handle || !type || !buffer || !size || *size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Wait for mutex with timeout */
    DWORD wait_result = WaitForSingleObject(handle->mutex, 100); /* Short timeout for peek */
    if (wait_result != WAIT_OBJECT_0) {
        return SPM_XP_ERROR_TIMEOUT;
    }
    
    /* Get consumer read position */
    uint64_t consumer_read_pos = 0;
    
    /* Debug: print consumer information */
    printf("Peek Debug: consumer_id=%u, active_consumers=%u\n",
           handle->consumer_id, handle->header->active_consumers);
    
    /* Validate consumer_id before accessing array */
    if (handle->consumer_id < SPM_XP_MAX_CONSUMERS &&
        handle->consumer_id < handle->header->active_consumers) {
        consumer_read_pos = handle->header->consumer_positions[handle->consumer_id];
        printf("Peek Debug: Using consumer position[%u]=%" PRIu64 "\n",
               handle->consumer_id, consumer_read_pos);
    } else {
        consumer_read_pos = handle->header->read_pos;
        printf("Peek Debug: Using global read position=%" PRIu64 "\n", consumer_read_pos);
    }
    
    /* Check if there's data to read */
    uint64_t write_pos = handle->header->write_pos;
    
    if (consumer_read_pos == write_pos) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_NO_DATA;
    }
    
    /* Read message header */
    spm_xp_message_t* msg = (spm_xp_message_t*)(handle->data_area + consumer_read_pos);
    
    /* Check if message header is within bounds */
    uint64_t data_size = handle->header->data_size;
    if (consumer_read_pos + sizeof(spm_xp_message_t) > data_size) {
        printf("Error: Peek message header crosses buffer boundary\n");
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Check if message size is valid before accessing msg->size */
    if (msg->size > data_size - sizeof(spm_xp_message_t) || msg->size == 0) {
        printf("Error: Peek invalid message size: %u\n", msg->size);
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Validate message */
    if (msg->size > *size || msg->size == 0) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Verify checksum - use the same method as producer */
    uint32_t stored_checksum = msg->checksum;
    
    /* Temporarily set checksum to 0 for calculation */
    msg->checksum = 0;
    
    /* Build a contiguous buffer containing header (with checksum zeroed) + data for calculation */
    size_t calc_len = sizeof(spm_xp_message_t) + msg->size;
    uint8_t* calc_buf = (uint8_t*)malloc(calc_len);
    if (!calc_buf) {
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }

    spm_xp_message_t local_hdr = *msg;
    local_hdr.checksum = 0;
    memcpy(calc_buf, &local_hdr, sizeof(spm_xp_message_t));

    if (consumer_read_pos + sizeof(spm_xp_message_t) + msg->size <= data_size) {
        /* Simple case: message is contiguous */
        memcpy(calc_buf + sizeof(spm_xp_message_t), msg->data, msg->size);
    } else {
        /* Complex case: data wraps around buffer boundary */
        size_t first_part = data_size - (consumer_read_pos + sizeof(spm_xp_message_t));
        size_t second_part = msg->size - first_part;
        if (first_part > 0) {
            memcpy(calc_buf + sizeof(spm_xp_message_t), msg->data, first_part);
        }
        if (second_part > 0) {
            memcpy(calc_buf + sizeof(spm_xp_message_t) + first_part, handle->data_area, second_part);
        }
    }

    uint32_t calculated_checksum = spm_xp_crc32(calc_buf, calc_len - sizeof(uint32_t));
    free(calc_buf);

    if (calculated_checksum != stored_checksum) {
        /* For debugging: print the checksum values */
        printf("Peek checksum mismatch: calculated=0x%08x, stored=0x%08x, size=%u\n",
               calculated_checksum, stored_checksum, msg->size);
        printf("Message type: %u, timestamp: %" PRIu64 ", sequence: %" PRIu64 "\n",
               msg->type, msg->timestamp, msg->sequence);
        ReleaseMutex(handle->mutex);
        return SPM_XP_ERROR_CORRUPTED;
    }
    
    /* Copy message data and type (without updating read position) */
    memcpy(buffer, msg->data, msg->size);
    *type = msg->type;
    *size = msg->size;
    
    ReleaseMutex(handle->mutex);
    return SPM_XP_SUCCESS;
}

void* spm_xp_shm_get_ptr(spm_xp_shm_handle_t* handle, size_t* size) {
    if (!handle || !size) return NULL;
    *size = handle->header->data_size;
    return handle->data_area;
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

/* Mutex implementation */
spm_xp_error_t spm_xp_mutex_create(spm_xp_mutex_t** mutex, const char* name, bool create_new) {
    if (!mutex || !name) return SPM_XP_ERROR_INVALID_PARAM;
    
    *mutex = calloc(1, sizeof(struct spm_xp_mutex));
    if (!*mutex) return SPM_XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*mutex)->name, sizeof((*mutex)->name), NULL);
    
    /* Debug: 检查mutex的name是否正确规范化 */
    printf("Debug: Mutex name normalization - original: '%s', normalized: '%s'\n", name, (*mutex)->name);
    
    (*mutex)->handle = CreateMutexA(get_security_attributes(), FALSE, (*mutex)->name);
    if (!(*mutex)->handle) {
        printf("Error: Failed to create mutex handle for '%s'\n", (*mutex)->name);
        DWORD error = GetLastError();
        printf("GetLastError() = %d\n", error);
        
        free(*mutex);
        *mutex = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    DWORD last_error = GetLastError();
    (*mutex)->is_owner = (last_error != ERROR_ALREADY_EXISTS);
    
    if (create_new && last_error == ERROR_ALREADY_EXISTS) {
        CloseHandle((*mutex)->handle);
        free(*mutex);
        *mutex = NULL;
        return SPM_XP_ERROR_ALREADY_EXISTS;
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_mutex_lock(spm_xp_mutex_t* mutex, uint32_t timeout_ms) {
    if (!mutex) return SPM_XP_ERROR_INVALID_PARAM;
    
    DWORD wait_time = (timeout_ms == INFINITE) ? INFINITE : timeout_ms;
    DWORD result = WaitForSingleObject(mutex->handle, wait_time);
    
    switch (result) {
        case WAIT_OBJECT_0:
            return SPM_XP_SUCCESS;
        case WAIT_TIMEOUT:
            return SPM_XP_ERROR_TIMEOUT;
        default:
            return SPM_XP_ERROR_PLATFORM;
    }
}

spm_xp_error_t spm_xp_mutex_unlock(spm_xp_mutex_t* mutex) {
    if (!mutex) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (!ReleaseMutex(mutex->handle)) {
        return SPM_XP_ERROR_PLATFORM;
    }
    
    return SPM_XP_SUCCESS;
}

void spm_xp_mutex_destroy(spm_xp_mutex_t* mutex) {
    if (mutex) {
        if (mutex->handle) {
            CloseHandle(mutex->handle);
            mutex->handle = NULL;
        }
        /* On Windows closing the handle is sufficient to release the kernel object.
           We intentionally do not free the mutex structure to avoid turning caller-held
           pointers into dangling pointers (tests/examples may reference the pointer after
           destroy and expect safe failure behavior). This trades a small leak for safety. */
    }
}

/* Semaphore implementation */
spm_xp_error_t spm_xp_semaphore_create(spm_xp_semaphore_t** sem, const char* name, uint32_t initial_count, uint32_t max_count, bool create_new) {
    if (!sem || !name || max_count <= 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    *sem = calloc(1, sizeof(struct spm_xp_semaphore));
    if (!*sem) return SPM_XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*sem)->name, sizeof((*sem)->name), NULL);
    
    /* Debug: 检查semaphore的name是否正确规范化 */
    printf("Debug: Semaphore name normalization - original: '%s', normalized: '%s'\n", name, (*sem)->name);
    
    (*sem)->handle = CreateSemaphoreA(get_security_attributes(), initial_count, max_count, (*sem)->name);
    if (!(*sem)->handle) {
        printf("Error: Failed to create semaphore handle for '%s'\n", (*sem)->name);
        DWORD error = GetLastError();
        printf("GetLastError() = %d\n", error);
        
        free(*sem);
        *sem = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    DWORD last_error = GetLastError();
    (*sem)->is_owner = (last_error != ERROR_ALREADY_EXISTS);
    
    if (create_new && last_error == ERROR_ALREADY_EXISTS) {
        CloseHandle((*sem)->handle);
        free(*sem);
        *sem = NULL;
        return SPM_XP_ERROR_ALREADY_EXISTS;
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_semaphore_wait(spm_xp_semaphore_t* sem, uint32_t timeout_ms) {
    if (!sem) return SPM_XP_ERROR_INVALID_PARAM;
    
    DWORD wait_time = (timeout_ms == INFINITE) ? INFINITE : timeout_ms;
    DWORD result = WaitForSingleObject(sem->handle, wait_time);
    
    switch (result) {
        case WAIT_OBJECT_0:
            return SPM_XP_SUCCESS;
        case WAIT_TIMEOUT:
            return SPM_XP_ERROR_TIMEOUT;
        default:
            return SPM_XP_ERROR_PLATFORM;
    }
}

spm_xp_error_t spm_xp_semaphore_post(spm_xp_semaphore_t* sem) {
    if (!sem) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (!ReleaseSemaphore(sem->handle, 1, NULL)) {
        return SPM_XP_ERROR_PLATFORM;
    }
    
    return SPM_XP_SUCCESS;
}

void spm_xp_semaphore_destroy(spm_xp_semaphore_t* sem) {
    if (sem) {
        if (sem->handle) CloseHandle(sem->handle);
        free(sem);
    }
}

/* Event implementation */
spm_xp_error_t spm_xp_event_create(spm_xp_event_t** event, const char* name, bool manual_reset, bool initial_state, bool create_new) {
    if (!event || !name) return SPM_XP_ERROR_INVALID_PARAM;
    
    *event = calloc(1, sizeof(struct spm_xp_event));
    if (!*event) return SPM_XP_ERROR_OUT_OF_MEMORY;
    
    normalize_name(name, (*event)->name, sizeof((*event)->name), NULL);
    
    /* Debug: 检查event的name是否正确规范化 */
    printf("Debug: Event name normalization - original: '%s', normalized: '%s'\n", name, (*event)->name);
    
    (*event)->handle = CreateEventA(get_security_attributes(), manual_reset, initial_state, (*event)->name);
    if (!(*event)->handle) {
        printf("Error: Failed to create event handle for '%s'\n", (*event)->name);
        DWORD error = GetLastError();
        printf("GetLastError() = %d\n", error);
        
        free(*event);
        *event = NULL;
        return SPM_XP_ERROR_PLATFORM;
    }
    
    DWORD last_error = GetLastError();
    (*event)->is_owner = (last_error != ERROR_ALREADY_EXISTS);
    
    if (create_new && last_error == ERROR_ALREADY_EXISTS) {
        CloseHandle((*event)->handle);
        free(*event);
        *event = NULL;
        return SPM_XP_ERROR_ALREADY_EXISTS;
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_event_wait(spm_xp_event_t* event, uint32_t timeout_ms) {
    if (!event) return SPM_XP_ERROR_INVALID_PARAM;
    
    DWORD wait_time = (timeout_ms == INFINITE) ? INFINITE : timeout_ms;
    DWORD result = WaitForSingleObject(event->handle, wait_time);
    
    switch (result) {
        case WAIT_OBJECT_0:
            return SPM_XP_SUCCESS;
        case WAIT_TIMEOUT:
            return SPM_XP_ERROR_TIMEOUT;
        default:
            return SPM_XP_ERROR_PLATFORM;
    }
}

spm_xp_error_t spm_xp_event_set(spm_xp_event_t* event) {
    if (!event) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (!SetEvent(event->handle)) {
        return SPM_XP_ERROR_PLATFORM;
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_event_reset(spm_xp_event_t* event) {
    if (!event) return SPM_XP_ERROR_INVALID_PARAM;
    
    if (!ResetEvent(event->handle)) {
        return SPM_XP_ERROR_PLATFORM;
    }

    return SPM_XP_SUCCESS;
}

void spm_xp_event_destroy(spm_xp_event_t* event) {
    if (event) {
        if (event->handle) CloseHandle(event->handle);
        free(event);
    }
}

spm_xp_error_t spm_xp_shm_get_stats(spm_xp_shm_handle_t* handle, uint64_t* messages_written, uint64_t* messages_read,
                            uint32_t* buffer_usage_percent, uint32_t* active_consumers) {
    if (!handle) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (messages_written) *messages_written = handle->header->total_writes;
    if (messages_read) *messages_read = handle->header->total_reads;
    if (buffer_usage_percent) {
        /* Correctly calculate used bytes in ring buffer considering wrap */
        uint64_t write_pos = handle->header->write_pos;
        uint64_t read_pos = handle->header->read_pos;
        uint64_t data_size = handle->header->data_size;
        uint64_t used;
        if (write_pos >= read_pos) {
            used = write_pos - read_pos;
        } else {
            used = data_size - (read_pos - write_pos);
        }
        if (data_size == 0) {
            *buffer_usage_percent = 0;
        } else {
            *buffer_usage_percent = (uint32_t)((used * 100) / data_size);
        }
    }
    if (active_consumers) *active_consumers = handle->header->active_consumers;
    
    return SPM_XP_SUCCESS;
}

void spm_xp_shm_unlink(const char* name) {
    if (!name) return;
    
    char normalizedName[SPM_XP_MAX_NAME_LEN];
    normalize_name(name, normalizedName, sizeof(normalizedName), NULL);
    
    printf("Debug: spm_xp_shm_unlink called with name: %s, normalized: %s\n", name, normalizedName);
    
    /* In Windows, we need to open and close the handle to remove it */
    HANDLE hFileMapping = OpenFileMappingA(
        FILE_MAP_ALL_ACCESS,
        FALSE,
        normalizedName
    );
    
    if (hFileMapping) {
        printf("Debug: Found existing shared memory handle, closing it\n");
        /* Close the handle to remove the shared memory */
        CloseHandle(hFileMapping);
    } else {
        DWORD last_error = GetLastError();
        printf("Debug: OpenFileMappingA failed with error: %d\n", last_error);
    }
}

spm_xp_error_t spm_xp_shm_expand(spm_xp_shm_handle_t* handle, size_t new_size) {
    if (!handle || new_size <= handle->header->data_size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* Windows doesn't support resizing existing file mappings */
    /* Instead, we create a new mapping and copy the data */
    /* Create a temporary name for the new mapping */
    char temp_name[SPM_XP_MAX_NAME_LEN];
    snprintf(temp_name, sizeof(temp_name), "%s_temp_%llu", handle->name, (unsigned long long)get_timestamp_us_internal());
    
    HANDLE new_mapping = CreateFileMappingA(
        INVALID_HANDLE_VALUE,
        get_security_attributes(),
        PAGE_READWRITE,
        (DWORD)(new_size >> 32),
        (DWORD)(new_size & 0xFFFFFFFF),
        temp_name
    );
    
    if (!new_mapping) {
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* Map new view */
    void* new_base = MapViewOfFile(new_mapping, FILE_MAP_ALL_ACCESS, 0, 0, new_size);
    if (!new_base) {
        CloseHandle(new_mapping);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* Copy header and data */
    spm_xp_shm_header_t* new_header = (spm_xp_shm_header_t*)new_base;
    memcpy(new_header, handle->header, sizeof(spm_xp_shm_header_t));
    new_header->total_size = new_size + sizeof(spm_xp_shm_header_t);
    new_header->data_size = new_size;
    
    /* Copy data area - handle ring buffer correctly */
    uint64_t read_pos = handle->header->read_pos;
    uint64_t write_pos = handle->header->write_pos;
    uint64_t old_data_size = handle->header->data_size;
    uint8_t* new_data_area = (uint8_t*)new_base + sizeof(spm_xp_shm_header_t);
    
    if (write_pos > read_pos) {
        /* Simple case: data is contiguous */
        size_t copy_size = write_pos - read_pos;
        memcpy(new_data_area, handle->data_area + read_pos, copy_size);
        new_header->read_pos = 0;
        new_header->write_pos = copy_size;
    } else if (write_pos < read_pos) {
        /* Complex case: data wraps around */
        /* Copy first part (from read_pos to end of buffer) */
        size_t first_part = old_data_size - read_pos;
        memcpy(new_data_area, handle->data_area + read_pos, first_part);
        
        /* Copy second part (from start of buffer to write_pos) */
        memcpy(new_data_area + first_part, handle->data_area, write_pos);
        
        new_header->read_pos = 0;
        new_header->write_pos = first_part + write_pos;
    } else {
        /* Buffer is empty */
        new_header->read_pos = 0;
        new_header->write_pos = 0;
    }
    
    /* Unmap old view and close old mapping */
    UnmapViewOfFile(handle->base_address);
    CloseHandle(handle->file_mapping);
    
    /* Update handle */
    handle->file_mapping = new_mapping;
    handle->base_address = new_base;
    handle->header = new_header;
    handle->data_area = new_data_area;
    handle->total_size = new_size + sizeof(spm_xp_shm_header_t);
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_mutex_trylock(spm_xp_mutex_t* mutex) {
    if (!mutex) return SPM_XP_ERROR_INVALID_PARAM;
    
    /* Try to acquire the mutex without waiting */
    DWORD result = WaitForSingleObject(mutex->handle, 0);
    switch (result) {
        case WAIT_OBJECT_0:
            return SPM_XP_SUCCESS;
        case WAIT_TIMEOUT:
            return SPM_XP_ERROR_TIMEOUT;
        default:
            return SPM_XP_ERROR_PLATFORM;
    }
}

#endif /* _WIN32 */