/**
 * @file examples/spm_ip_complex_data.c
 * @brief Example showing read/write of a complex data structure using spm_ip interface.
 *
 * This single-file example can act as producer or consumer.
 *
 * Producer:
 *   - creates spm_ip shared memory manager via spm_ip_create_shm()
 *   - creates named mutex and semaphore via spm_ip_named_mutex_create() / spm_ip_named_semaphore_create()
 *   - allocates a named region via spm_ip_shm_named_allocate()
 *   - serializes a complex structure (with nested struct, fixed arrays and a dynamic string)
 *     into the named region using a simple on-wire layout (header + data)
 *   - notifies consumer via semaphore
 *
 * Consumer:
 *   - opens manager via spm_ip_open_shm()
 *   - finds named mutex / semaphore via spm_ip_named_mutex_find() / spm_ip_named_semaphore_find()
 *   - finds named allocation via spm_ip_find_address_by_name() (fallbacks to offset are implemented)
 *   - reads the on-wire header and accesses the string via relative offset (safe inside same manager mapping)
 *
 * Notes:
 *  - Pointers are not written directly into shared memory. Instead the example uses
 *    a wire-format header that stores a relative offset for the dynamic string.
 *  - All accesses to the shared region are protected by a named mutex.
 *  - The producer posts a semaphore to signal new data is available.
 *  - Cleanup deallocates named allocation (producer) and deletes manager resources.
 */
#include "spm_ip_shm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <inttypes.h>

#if defined(_WIN32) || defined(_WIN64)
    #include <windows.h>
    #define sleep_ms(x) Sleep(x)
#else
    #include <unistd.h>
    #define sleep_ms(x) usleep((x) * 1000)
#endif

/* Example complex types (in-process representation) */
typedef struct nested_t {
    int32_t a;
    double  b;
    char    name[32];
} nested_t;

typedef struct complex_t {
    uint32_t id;
    nested_t nested;
    int32_t values[5];
    /* dynamic string stored outside this struct in shared region */
    char* dynamic_str;
    size_t dynamic_str_len;
} complex_t;

/* Wire/header format stored in shared memory (no raw pointers) */
typedef struct complex_wire_header_t {
    uint32_t id;
    nested_t nested;
    int32_t values[5];
    size_t str_len;                    /* length of string (excluding NUL) */
    spm_ip_shm_offset_t str_offset;    /* offset from start of allocation to string bytes */
} complex_wire_header_t;

/* Defaults */
#define DEFAULT_SHM_NAME "spm_ip_complex_demo"
#define NAMED_ALLOC_NAME "complex_region"
#define NAMED_MUTEX_NAME "complex_mutex"
#define NAMED_SEM_NAME   "complex_sem"
#define DEFAULT_SHM_SIZE (64 * 1024) /* 64KB */

/* Global run flag for clean shutdown */
static volatile int running = 1;
static void handle_signal(int sig) { (void)sig; running = 0; }

/* Serialize complex_t into the provided named allocation base address.
 * base    - pointer returned by spm_ip_shm_named_allocate() (start of allocation)
 * base_size - total size of the allocation
 * data    - source structure to serialize
 *
 * Layout used:
 *  [complex_wire_header_t][string bytes...]
 *
 * Returns SPM_IP_SUCCESS on success, SPM_IP_FAILED otherwise.
 */
static spm_ip_error_t serialize_complex_to_region(void* base, size_t base_size, const complex_t* data) {
    if (!base || !data) return SPM_IP_FAILED;

    const size_t header_size = sizeof(complex_wire_header_t);
    if (base_size < header_size) return SPM_IP_FAILED;

    size_t str_len = (data->dynamic_str && data->dynamic_str_len > 0) ? data->dynamic_str_len : 0;
    if (header_size + str_len > base_size) return SPM_IP_FAILED;

    complex_wire_header_t header;
    memset(&header, 0, sizeof(header));
    header.id = data->id;
    header.nested = data->nested;
    memcpy(header.values, data->values, sizeof(header.values));
    header.str_len = str_len;
    header.str_offset = (spm_ip_shm_offset_t)header_size; /* string immediately follows header */

    /* write header */
    memcpy(base, &header, header_size);

    /* write string data (no NUL required but we will write NUL to be friendly) */
    if (str_len > 0) {
        void* str_dest = (uint8_t*)base + header.str_offset;
        memcpy(str_dest, data->dynamic_str, str_len);
        /* ensure NUL if room */
        if (header_size + str_len + 1 <= base_size) {
            ((char*)str_dest)[str_len] = '\0';
        }
    } else {
        /* write a single NUL if room */
        if (header_size + 1 <= base_size) {
            ((char*)base)[header_size] = '\0';
        }
    }

    return SPM_IP_SUCCESS;
}

/* Deserialize from shared region into an in-process complex_t.
 * The dynamic_str in the returned complex_t will point into the shared region
 * (i.e. it is NOT separately malloc'd). Caller must not free dynamic_str and
 * must ensure the manager remains valid while pointer is used.
 *
 * base - pointer to named allocation base
 * base_size - total size of allocation
 * out - output complex_t (filled in). dynamic_str points into base.
 *
 * Returns SPM_IP_SUCCESS on success.
 */
static spm_ip_error_t deserialize_complex_from_region(void* base, size_t base_size, complex_t* out) {
    if (!base || !out) return SPM_IP_FAILED;

    const size_t header_size = sizeof(complex_wire_header_t);
    if (base_size < header_size) return SPM_IP_FAILED;

    complex_wire_header_t header;
    memcpy(&header, base, header_size);

    /* basic sanity */
    if (header.str_offset + header.str_len > base_size) return SPM_IP_FAILED;

    out->id = header.id;
    out->nested = header.nested;
    memcpy(out->values, header.values, sizeof(out->values));
    out->dynamic_str_len = header.str_len;
    out->dynamic_str = (header.str_len > 0) ? (char*)((uint8_t*)base + header.str_offset) : NULL;

    /* Ensure NUL termination if possible */
    if (out->dynamic_str && header.str_offset + header.str_len < base_size) {
        ((char*)out->dynamic_str)[header.str_len] = '\0';
    }

    return SPM_IP_SUCCESS;
}

/* Producer logic: create manager, create sync objects, allocate named region and write N messages */
static int run_producer(const char* shm_name, size_t shm_size, int interval_ms, int count) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_error_t rc = spm_ip_create_shm(&mgr, shm_name, shm_size);
    if (rc != SPM_IP_SUCCESS || !mgr) {
        fprintf(stderr, "Producer: failed to create spm_ip shm\n");
        return 1;
    }

    spm_ip_mutex_t* mutex = NULL;
    rc = spm_ip_named_mutex_create(mgr, NAMED_MUTEX_NAME, &mutex);
    if (rc != SPM_IP_SUCCESS || !mutex) {
        fprintf(stderr, "Producer: failed to create named mutex\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 1;
    }

    spm_ip_semaphore_t* sem = NULL;
    rc = spm_ip_named_semaphore_create(mgr, NAMED_SEM_NAME, &sem, 0);
    if (rc != SPM_IP_SUCCESS || !sem) {
        fprintf(stderr, "Producer: failed to create named semaphore\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 1;
    }

    /* allocate a named region large enough for header + string */
    size_t alloc_size = 4096; /* ample for example */
    void* base = NULL;
    rc = spm_ip_shm_named_allocate(mgr, NAMED_ALLOC_NAME, alloc_size, &base);
    if (rc != SPM_IP_SUCCESS || !base) {
        fprintf(stderr, "Producer: failed to allocate named region\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 1;
    }

    printf("Producer: created shm \"%s\" size=%zu; named allocation \"%s\" size=%zu at %p\n",
           shm_name, shm_size, NAMED_ALLOC_NAME, alloc_size, base);

    int sent = 0;
    for (int i = 0; running && (count == 0 || i < count); ++i) {
        complex_t obj;
        obj.id = (uint32_t)(i + 1);
        obj.nested.a = i * 10;
        obj.nested.b = i * 0.12345;
        snprintf(obj.nested.name, sizeof(obj.nested.name), "nested_%d", i + 1);
        for (int k = 0; k < 5; ++k) obj.values[k] = i + k;
        const char* msg = "This is a dynamic string stored inside the named allocation.";
        obj.dynamic_str_len = strlen(msg);
        obj.dynamic_str = (char*)msg; /* source pointer for serialization */

        /* lock, serialize, unlock, post semaphore */
        if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Producer: failed to lock mutex\n");
            break;
        }

        rc = serialize_complex_to_region(base, alloc_size, &obj);
        if (rc != SPM_IP_SUCCESS) {
            fprintf(stderr, "Producer: serialization failed\n");
            spm_ip_mutex_unlock(mutex);
            break;
        }

        if (spm_ip_mutex_unlock(mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Producer: failed to unlock mutex\n");
            break;
        }

        /* notify consumers */
        if (spm_ip_semaphore_post(sem) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Producer: failed to post semaphore\n");
            break;
        }

        printf("Producer: wrote object id=%u, nested.name=%s, str_len=%zu\n",
               obj.id, obj.nested.name, obj.dynamic_str_len);
        sent++;

        sleep_ms(interval_ms);
    }

    printf("Producer: shutting down (sent %d messages)\n", sent);

    /* deallocate named buffer and destroy shared manager */
    rc = spm_ip_shm_named_deallocate(mgr, NAMED_ALLOC_NAME);
    if (rc != SPM_IP_SUCCESS) {
        fprintf(stderr, "Producer: warning: failed to deallocate named buffer\n");
    }

    if (spm_ip_destroy_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
        fprintf(stderr, "Producer: warning: failed to destroy shared memory manager\n");
    }

    return 0;
}

/* Consumer logic: open manager, find sync objects and allocation, then wait/read */
static int run_consumer(const char* shm_name, int interval_ms, int count) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_error_t rc;
    int retries = 0;
    const int max_retries = 30;

    while (retries < max_retries) {
        rc = spm_ip_open_shm(&mgr, shm_name);
        if (rc == SPM_IP_SUCCESS && mgr) break;
        if (retries == 0) printf("Consumer: waiting for producer to create shared memory");
        printf(".");
        fflush(stdout);
        sleep_ms(1000);
        retries++;
    }
    printf("\n");

    if (rc != SPM_IP_SUCCESS || !mgr) {
        fprintf(stderr, "Consumer: failed to open spm_ip shm\n");
        return 1;
    }

    /* Try to find named allocation by name first */
    void* base = NULL;
    rc = spm_ip_find_address_by_name(mgr, NAMED_ALLOC_NAME, &base);
    if (rc == SPM_IP_SUCCESS && base) {
        printf("Consumer: found named allocation \"%s\" at %p\n", NAMED_ALLOC_NAME, base);
    } else {
        /* Fallback: use an offset equal to zero (allocation likely placed just after manager header in some implementations).
         * For this example we attempt offset = 0 which often corresponds to start of manager's data region.
         * If spm_ip provides a known offset (e.g. sizeof some header), adjust here.
         */
        spm_ip_shm_offset_t offset = 0;
        rc = spm_ip_get_address_from_offset(mgr, offset, &base);
        if (rc != SPM_IP_SUCCESS || !base) {
            fprintf(stderr, "Consumer: failed to resolve named allocation (lookup and offset fallback failed)\n");
            spm_ip_delete_shm_mgr(&mgr);
            return 1;
        }
        printf("Consumer: using fallback address from offset: %p\n", base);
    }

    /* Compute allocation size: consumer cannot directly query named allocation size via API in this example,
     * so we conservatively assume a known size matching producer (4096). */
    size_t alloc_size = 4096;

    /* find sync objects */
    spm_ip_mutex_t* mutex = NULL;
    rc = spm_ip_named_mutex_find(mgr, NAMED_MUTEX_NAME, &mutex);
    if (rc != SPM_IP_SUCCESS || !mutex) {
        fprintf(stderr, "Consumer: failed to find named mutex\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 1;
    }

    spm_ip_semaphore_t* sem = NULL;
    rc = spm_ip_named_semaphore_find(mgr, NAMED_SEM_NAME, &sem);
    if (rc != SPM_IP_SUCCESS || !sem) {
        fprintf(stderr, "Consumer: failed to find named semaphore\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 1;
    }

    int received = 0;
    while (running && (count == 0 || received < count)) {
        /* wait for signal from producer */
        rc = spm_ip_semaphore_wait(sem);
        if (rc != SPM_IP_SUCCESS) {
            if (!running) break;
            sleep_ms(interval_ms);
            continue;
        }

        /* lock, deserialize, unlock */
        if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Consumer: failed to lock mutex\n");
            break;
        }

        complex_t obj;
        rc = deserialize_complex_from_region(base, alloc_size, &obj);
        if (rc != SPM_IP_SUCCESS) {
            fprintf(stderr, "Consumer: failed to deserialize object\n");
            spm_ip_mutex_unlock(mutex);
            break;
        }

        if (spm_ip_mutex_unlock(mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Consumer: failed to unlock mutex\n");
            break;
        }

        printf("Consumer: read id=%u nested.name=%s values=[%d,%d,%d,%d,%d] str_len=%zu str=\"%s\"\n",
               obj.id,
               obj.nested.name,
               obj.values[0], obj.values[1], obj.values[2], obj.values[3], obj.values[4],
               obj.dynamic_str_len,
               obj.dynamic_str ? obj.dynamic_str : "(null)");

        received++;
    }

    printf("Consumer: shutting down (received %d messages)\n", received);

    if (spm_ip_delete_shm_mgr(&mgr) != SPM_IP_SUCCESS) {
        fprintf(stderr, "Consumer: warning: failed to delete shm manager\n");
    }

    return 0;
}

static void print_usage(const char* prog) {
    printf("Usage: %s [--producer|--consumer] [options]\n", prog);
    printf("Options:\n");
    printf("  --producer                 Run in producer mode (create shm)\n");
    printf("  --consumer                 Run in consumer mode (open existing shm)\n");
    printf("  --name NAME                Shared memory name (default: %s)\n", DEFAULT_SHM_NAME);
    printf("  --size BYTES               Shared memory total size (producer only, default: %d)\n", DEFAULT_SHM_SIZE);
    printf("  --interval MS              Interval between messages in ms (default: 1000 producer, 100 consumer)\n");
    printf("  --count N                  Send/Receive N messages (0 = unlimited)\n");
    printf("  --help                     Show this help\n");
}

int main(int argc, char* argv[]) {
    const char* shm_name = DEFAULT_SHM_NAME;
    int is_producer = 0;
    int is_consumer = 0;
    size_t shm_size = DEFAULT_SHM_SIZE;
    int interval_ms = 0;
    int count = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--producer") == 0) { is_producer = 1; }
        else if (strcmp(argv[i], "--consumer") == 0) { is_consumer = 1; }
        else if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) { shm_name = argv[++i]; }
        else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) { shm_size = (size_t)atol(argv[++i]); }
        else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) { interval_ms = atoi(argv[++i]); }
        else if (strcmp(argv[i], "--count") == 0 && i + 1 < argc) { count = atoi(argv[++i]); }
        else if (strcmp(argv[i], "--help") == 0) { print_usage(argv[0]); return 0; }
    }

    if (!is_producer && !is_consumer) {
        fprintf(stderr, "Error: must specify --producer or --consumer\n");
        print_usage(argv[0]);
        return 1;
    }

    if (is_producer && is_consumer) {
        fprintf(stderr, "Error: specify only one of --producer or --consumer\n");
        print_usage(argv[0]);
        return 1;
    }

    if (is_producer && interval_ms == 0) interval_ms = 1000;
    if (is_consumer && interval_ms == 0) interval_ms = 100;

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    if (is_producer) {
        return run_producer(shm_name, shm_size, interval_ms, count);
    } else {
        return run_consumer(shm_name, interval_ms, count);
    }
}