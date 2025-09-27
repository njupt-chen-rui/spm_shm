/*
 * examples/spm_ip_producer.c
 *
 * Simple producer example for spm_ip_shm API.
 *
 * Usage:
 *   ./spm_ip_producer [--name NAME] [--count N] [--interval MS]
 *
 * Default:
 *   name: spm_ip_example
 *   count: 100
 *   interval: 100 ms
 *
 * The producer will create the shared memory region (or open if already exists),
 * create a ring buffer object and sync objects (mutex + semaphores) and then
 * push N messages into the ring at the given interval.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "spm_ip_shm.h"

#ifdef _WIN32
#include <windows.h>
static void msleep(unsigned ms) { Sleep(ms); }
static int getpid_wrap(void) { return (int)GetCurrentProcessId(); }
#else
#include <unistd.h>
#include <time.h>
static void msleep(unsigned ms) {
    struct timespec ts = { ms/1000, (ms%1000) * 1000000 };
    nanosleep(&ts, NULL);
}
static int getpid_wrap(void) { return (int)getpid(); }
#endif

#define DEFAULT_SHM_NAME "spm_ip_example"
#define RING_NAME "example_ring"
#define MUTEX_NAME "example_mutex"
#define SLOTS_SEM_NAME "example_slots"
#define ITEMS_SEM_NAME "example_items"

#define DEFAULT_CAPACITY 64
#define ITEM_SIZE 256

struct ring {
    uint32_t capacity;
    uint32_t item_size;
    uint32_t head;
    uint32_t tail;
    uint8_t data[]; /* capacity * item_size */
};

/* Create ring in shm (only call when creating shm for first time) */
static int create_ring_in_shm(spm_ip_shm_mgr_t* mgr, const char* name, uint32_t capacity, uint32_t item_size, struct ring** out_ring) {
    if (!mgr || !name || !out_ring) return -1;
    size_t needed = sizeof(struct ring) + (size_t)capacity * item_size;
    void* addr = NULL;
    if (spm_ip_shm_named_allocate(mgr, name, needed, &addr) != SPM_IP_SUCCESS) {
        return -1;
    }
    struct ring* r = (struct ring*)addr;
    r->capacity = capacity;
    r->item_size = item_size;
    r->head = 0;
    r->tail = 0;
    memset(r->data, 0, (size_t)capacity * item_size);
    *out_ring = r;
    return 0;
}

/* Push one item (blocking) */
static int producer_push(struct ring* r, spm_ip_mutex_t* mutex, spm_ip_semaphore_t* slots, spm_ip_semaphore_t* items, const void* item, uint32_t item_size) {
    if (!r || !mutex || !slots || !items || !item) return -1;
    if (spm_ip_semaphore_wait(slots) != SPM_IP_SUCCESS) return -1; /* wait for free slot */
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        spm_ip_semaphore_post(slots);
        return -1;
    }
    uint32_t idx = r->head % r->capacity;
    uint8_t* dest = r->data + (size_t)idx * r->item_size;
    memcpy(dest, item, item_size);
    r->head = r->head + 1;
    spm_ip_mutex_unlock(mutex);
    spm_ip_semaphore_post(items); /* signal item available */
    return 0;
}

static void print_usage(const char* argv0) {
    printf("Usage: %s [--name NAME] [--count N] [--interval MS]\n", argv0);
    printf("Defaults: name=%s count=100 interval=100\n", DEFAULT_SHM_NAME);
}

int main(int argc, char** argv) {
    const char* shm_name = DEFAULT_SHM_NAME;
    int count = 100;
    int interval_ms = 100;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--name") == 0 && i+1 < argc) {
            shm_name = argv[++i];
        } else if (strcmp(argv[i], "--count") == 0 && i+1 < argc) {
            count = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--interval") == 0 && i+1 < argc) {
            interval_ms = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            print_usage(argv[0]);
            return 1;
        }
    }

    printf("Producer: shm_name=%s count=%d interval=%dms\n", shm_name, count, interval_ms);

    spm_ip_shm_mgr_t* mgr = NULL;
    size_t shm_size = 2 * 1024 * 1024; /* 2MB for example */

    /* Try create, if exists then open */
    if (spm_ip_create_shm(&mgr, shm_name, shm_size) != SPM_IP_SUCCESS) {
        if (spm_ip_open_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
            fprintf(stderr, "producer: create/open shm failed\n");
            return 1;
        }
    } else {
        printf("producer: created shared memory '%s'\n", shm_name);
    }

    /* Try to create ring; if already exists, find it. */
    struct ring* r = NULL;
    if (create_ring_in_shm(mgr, RING_NAME, DEFAULT_CAPACITY, ITEM_SIZE, &r) != 0) {
        void* addr = NULL;
        if (spm_ip_find_address_by_name(mgr, RING_NAME, &addr) != SPM_IP_SUCCESS || !addr) {
            fprintf(stderr, "producer: create/find ring failed\n");
            spm_ip_destroy_shm(&mgr, shm_name);
            return 2;
        }
        r = (struct ring*)addr;
    } else {
        printf("producer: ring '%s' created capacity=%u item_size=%u\n", RING_NAME, r->capacity, r->item_size);
    }

    /* Create or find sync objects */
    spm_ip_mutex_t* mutex = NULL;
    if (spm_ip_named_mutex_create(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS) {
        if (spm_ip_named_mutex_find(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "producer: mutex create/find failed\n");
            spm_ip_destroy_shm(&mgr, shm_name);
            return 3;
        }
    }

    spm_ip_semaphore_t* slots = NULL;
    spm_ip_semaphore_t* items_sem = NULL;
    if (spm_ip_named_semaphore_create(mgr, SLOTS_SEM_NAME, &slots, (int)r->capacity) != SPM_IP_SUCCESS) {
        if (spm_ip_named_semaphore_find(mgr, SLOTS_SEM_NAME, &slots) != SPM_IP_SUCCESS) {
            fprintf(stderr, "producer: slots semaphore create/find failed\n");
            spm_ip_destroy_shm(&mgr, shm_name);
            return 4;
        }
    }
    if (spm_ip_named_semaphore_create(mgr, ITEMS_SEM_NAME, &items_sem, 0) != SPM_IP_SUCCESS) {
        if (spm_ip_named_semaphore_find(mgr, ITEMS_SEM_NAME, &items_sem) != SPM_IP_SUCCESS) {
            fprintf(stderr, "producer: items semaphore create/find failed\n");
            spm_ip_destroy_shm(&mgr, shm_name);
            return 5;
        }
    }

    /* produce messages */
    char item[ITEM_SIZE];
    for (int i = 0; i < count; ++i) {
        int written = snprintf(item, sizeof(item), "msg=%d pid=%d", i, getpid_wrap());
        (void)written;
        if (producer_push(r, mutex, slots, items_sem, item, r->item_size) != 0) {
            fprintf(stderr, "producer: push failed at iter %d\n", i);
        } else {
            printf("producer: pushed %d (head=%u)\n", i, r->head);
        }
        msleep((unsigned)interval_ms);
    }

    /* Leave shared memory for consumer to consume; cleanup local manager */
    spm_ip_delete_shm_mgr(&mgr);
    printf("producer: finished\n");
    return 0;
}