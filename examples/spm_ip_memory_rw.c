/**
 * @file example_memory_rw.c
 * @brief Example using spm_ip interface: named allocation for shared data
 *
 * This example adapts a spm_xp_memory_manager example to use the spm_ip API.
 * It creates a named buffer inside shared memory using spm_ip_shm_named_allocate.
 * Buffer layout (bytes):
 *   [uint32_t count][example_data_t entries...]
 *
 * Producer (--write) creates shared memory (if absent), allocates or reuses the named buffer,
 * writes records under mutex protection and updates count.
 *
 * Consumer (--read) opens the shared memory (if producer created it), finds the buffer by name,
 * and reads a specific id. List (--list) shows count and stats.
 *
 * The implementation uses named mutex/semaphore primitives for synchronization.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <inttypes.h>

#include "spm_ip_shm.h"
#include "spm_xp_shm.h" /* for sizeof(spm_xp_shm_header_t) */

#define SHM_NAME "example_memory_rw"
#define NAMED_BUFFER_NAME "example_data"
#define INITIAL_SIZE (1024 * 1024)  /* 1MB */
#define MAX_SIZE (8 * 1024 * 1024)  /* 8MB */

typedef struct {
    uint32_t id;
    char name[64];
    double value;
    uint64_t timestamp;
} example_data_t;

/* Header placed at start of named buffer */
typedef struct {
    uint32_t count;
    /* followed by example_data_t array */
} named_buffer_header_t;

static void print_usage(const char* program_name) {
    printf("Usage: %s [options]\n", program_name);
    printf("Options:\n");
    printf("  -w, --write <count>    Write test data (default: 10)\n");
    printf("  -r, --read <id>        Read specific data entry (id starting from 1)\n");
    printf("  -l, --list             List stored data count and stats\n");
    printf("  -c, --clear            Clear named buffer (deallocate)\n");
    printf("  -h, --help             Show this help\n");
}

static void generate_test_data(example_data_t* data, uint32_t id) {
    data->id = id;
    snprintf(data->name, sizeof(data->name), "TestData_%04u", id);
    data->value = (double)(rand() % 1000) + (double)(rand() % 100) / 100.0;
    data->timestamp = (uint64_t)time(NULL);
}

static void print_data(const example_data_t* data) {
    printf("ID: %u\n", data->id);
    printf("Name: %s\n", data->name);
    printf("Value: %.2f\n", data->value);
    printf("Timestamp: %llu\n", (unsigned long long)data->timestamp);
}

static int write_test_data(spm_ip_shm_mgr_t* mgr, int count) {
    if (!mgr) return -1;

    void* base = NULL;
    spm_ip_error_t rc = spm_ip_find_address_by_name(mgr, NAMED_BUFFER_NAME, &base);

    size_t total = spm_ip_get_shm_size(mgr);
    size_t header_size = sizeof(spm_xp_shm_header_t);
    size_t meta_size = spm_ip_get_metadata_size();
    if (total <= header_size + meta_size) {
        fprintf(stderr, "Shared memory too small for data region\n");
        return -1;
    }
    size_t data_region_size = total - header_size - meta_size;

    if (rc != SPM_IP_SUCCESS || !base) {
        rc = spm_ip_shm_named_allocate(mgr, NAMED_BUFFER_NAME, data_region_size, &base);
        if (rc != SPM_IP_SUCCESS || !base) {
            fprintf(stderr, "Failed to allocate named buffer '%s'\n", NAMED_BUFFER_NAME);
            return -1;
        }
    }

    spm_ip_mutex_t* data_mutex = NULL;
    rc = spm_ip_named_mutex_find(mgr, "data_mutex", &data_mutex);
    if (rc != SPM_IP_SUCCESS || !data_mutex) {
        rc = spm_ip_named_mutex_create(mgr, "data_mutex", &data_mutex);
        if (rc != SPM_IP_SUCCESS || !data_mutex) {
            fprintf(stderr, "Warning: failed to obtain named mutex, continuing without it\n");
            data_mutex = NULL;
        }
    }

    named_buffer_header_t* header = (named_buffer_header_t*)base;
    size_t header_bytes = sizeof(named_buffer_header_t);
    size_t capacity = 0;
    if (data_region_size > header_bytes) {
        capacity = (data_region_size - header_bytes) / sizeof(example_data_t);
    }
    if (capacity == 0) {
        fprintf(stderr, "Named buffer has no capacity for entries\n");
        return -1;
    }

    printf("Writing up to %d entries into named buffer (capacity=%zu)\n", count, capacity);

    for (int i = 0; i < count; i++) {
        example_data_t data;
        generate_test_data(&data, (uint32_t)(i + 1));

        if (data_mutex) spm_ip_mutex_lock(data_mutex);

        uint32_t idx = header->count;
        uint32_t write_idx = idx % (uint32_t)capacity;
        example_data_t* arr = (example_data_t*)((uint8_t*)base + header_bytes);
        arr[write_idx] = data;
        header->count = header->count + 1;

        if (data_mutex) spm_ip_mutex_unlock(data_mutex);

        printf("  [o] Written entry #%u at slot %u\n", data.id, write_idx);
    }

    return 0;
}

static int list_all_data(spm_ip_shm_mgr_t* mgr) {
    if (!mgr) return -1;

    void* base = NULL;
    spm_ip_error_t rc = spm_ip_find_address_by_name(mgr, NAMED_BUFFER_NAME, &base);
    if (rc != SPM_IP_SUCCESS || !base) {
        printf("No named buffer '%s' found in shared memory\n", NAMED_BUFFER_NAME);
        return -1;
    }

    size_t total = spm_ip_get_shm_size(mgr);
    size_t header_size = sizeof(spm_xp_shm_header_t);
    size_t meta_size = spm_ip_get_metadata_size();
    size_t data_region_size = (total > header_size + meta_size) ? (total - header_size - meta_size) : 0;
    size_t header_bytes = sizeof(named_buffer_header_t);
    size_t capacity = (data_region_size > header_bytes) ? (data_region_size - header_bytes) / sizeof(example_data_t) : 0;

    named_buffer_header_t* header = (named_buffer_header_t*)base;
    uint32_t written = header->count;

    printf("Named buffer: '%s'\n", NAMED_BUFFER_NAME);
    printf("  Shared memory total: %zu bytes\n", total);
    printf("  Data region size: %zu bytes\n", data_region_size);
    printf("  Capacity (entries): %zu\n", capacity);
    printf("  Total written (append count): %u\n", written);
    printf("  Currently stored (min(total_written, capacity)): %zu\n", (written < capacity) ? written : capacity);

    size_t to_show = 5;
    if (capacity == 0) return 0;
    example_data_t* arr = (example_data_t*)((uint8_t*)base + header_bytes);
    uint32_t available = (written < capacity) ? written : (uint32_t)capacity;
    uint32_t start = (available > 0) ? ((written == 0) ? 0 : (uint32_t)((written - 1) % capacity)) : 0;

    printf("Sample entries (up to %zu latest):\n", to_show);
    for (size_t i = 0; i < to_show && i < available; i++) {
        uint32_t slot = (start + capacity - (uint32_t)i) % (uint32_t)capacity;
        example_data_t* e = &arr[slot];
        printf("  Slot %u: ID=%u Name=%s Value=%.2f Timestamp=%llu\n",
               slot, e->id, e->name, e->value, (unsigned long long)e->timestamp);
    }

    return 0;
}

static int read_specific_data(spm_ip_shm_mgr_t* mgr, uint32_t id) {
    if (!mgr) return -1;

    void* base = NULL;
    spm_ip_error_t rc = spm_ip_find_address_by_name(mgr, NAMED_BUFFER_NAME, &base);
    if (rc != SPM_IP_SUCCESS || !base) {
        spm_ip_shm_offset_t offset = (spm_ip_shm_offset_t)spm_ip_get_metadata_size();
        rc = spm_ip_get_address_from_offset(mgr, offset, &base);
        if (rc != SPM_IP_SUCCESS || !base) {
            fprintf(stderr, "Failed to resolve named buffer address (and fallback) for '%s'\n", NAMED_BUFFER_NAME);
            return -1;
        }
    }

    named_buffer_header_t* header = (named_buffer_header_t*)base;
    size_t header_bytes = sizeof(named_buffer_header_t);

    size_t total = spm_ip_get_shm_size(mgr);
    size_t header_size = sizeof(spm_xp_shm_header_t);
    size_t meta_size = spm_ip_get_metadata_size();
    size_t data_region_size = (total > header_size + meta_size) ? (total - header_size - meta_size) : 0;
    size_t capacity = (data_region_size > header_bytes) ? (data_region_size - header_bytes) / sizeof(example_data_t) : 0;
    if (capacity == 0) {
        fprintf(stderr, "Named buffer has zero capacity\n");
        return -1;
    }

    example_data_t* arr = (example_data_t*)((uint8_t*)base + header_bytes);
    uint32_t total_written = header->count;
    uint32_t stored = (total_written < capacity) ? total_written : (uint32_t)capacity;

    if (stored == 0) {
        printf("No entries stored yet\n");
        return -1;
    }

    for (uint32_t i = 0; i < stored; i++) {
        uint32_t slot = (uint32_t)((total_written + capacity - 1 - i) % capacity);
        example_data_t* e = &arr[slot];
        if (e->id == id) {
            print_data(e);
            return 0;
        }
    }

    printf("Entry with ID %u not found among the %u stored entries\n", id, stored);
    return -1;
}

static int clear_all_data(spm_ip_shm_mgr_t* mgr) {
    if (!mgr) return -1;

    spm_ip_error_t rc = spm_ip_shm_named_deallocate(mgr, NAMED_BUFFER_NAME);
    if (rc != SPM_IP_SUCCESS) {
        fprintf(stderr, "Failed to deallocate named buffer '%s'\n", NAMED_BUFFER_NAME);
        return -1;
    }

    printf("  [o] Named buffer '%s' deallocated\n", NAMED_BUFFER_NAME);
    return 0;
}

int main(int argc, char* argv[]) {
    printf("SPM IP Named Shared Data Example\n");
    printf("================================\n");

    int write_count = 0;
    int read_id = -1;
    int list_flag = 0;
    int clear_flag = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-w") == 0 || strcmp(argv[i], "--write") == 0) {
            if (i + 1 < argc) {
                write_count = atoi(argv[++i]);
            }
        } else if (strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "--read") == 0) {
            if (i + 1 < argc) {
                read_id = atoi(argv[++i]);
            }
        } else if (strcmp(argv[i], "-l") == 0 || strcmp(argv[i], "--list") == 0) {
            list_flag = 1;
        } else if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--clear") == 0) {
            clear_flag = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }

    srand((unsigned int)time(NULL));

    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_error_t err = SPM_IP_FAILED;

    if (write_count > 0) {
        err = spm_ip_create_shm(&mgr, SHM_NAME, INITIAL_SIZE);
        if (err != SPM_IP_SUCCESS || !mgr) {
            err = spm_ip_open_shm(&mgr, SHM_NAME);
            if (err != SPM_IP_SUCCESS || !mgr) {
                fprintf(stderr, "Failed to create or open shared memory '%s'\n", SHM_NAME);
                return 1;
            }
        }
    } else {
        err = spm_ip_open_shm(&mgr, SHM_NAME);
        if (err != SPM_IP_SUCCESS || !mgr) {
            fprintf(stderr, "Failed to open shared memory '%s' (is a producer running?)\n", SHM_NAME);
            return 1;
        }
    }

    printf("Shared memory manager ready. name=%s\n", SHM_NAME);

    if (write_count > 0) {
        if (write_test_data(mgr, write_count) != 0) {
            fprintf(stderr, "Write operation failed\n");
        }
        printf("\n");
    }

    if (read_id >= 0) {
        read_specific_data(mgr, (uint32_t)read_id);
        printf("\n");
    }

    if (list_flag) {
        list_all_data(mgr);
        printf("\n");
    }

    if (clear_flag) {
        clear_all_data(mgr);
        printf("\n");
    }

    // Only delete the manager if we're not doing a write operation
    // This ensures the shared memory remains available for subsequent read/list operations
    if (write_count == 0) {
        if (spm_ip_delete_shm_mgr(&mgr) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Warning: failed to delete shm manager\n");
        } else {
            printf("Shm manager resources released\n");
        }
    } else {
        printf("Keeping shared memory for subsequent operations\n");
    }

    return 0;
}