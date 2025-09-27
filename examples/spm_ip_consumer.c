/*
 * examples/spm_ip_consumer.c
 *
 * Simple consumer example for spm_ip_shm API.
 *
 * Usage:
 *   ./spm_ip_consumer [--name NAME] [--count N] [--help]
 *
 * Default:
 *   name: spm_ip_example
 *   count: 100
 *
 * The consumer will open an existing shared memory region, find the ring buffer
 * and sync objects created by the producer, then consume N messages.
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

#define ITEM_SIZE 256

struct ring {
    uint32_t capacity;
    uint32_t item_size;
    uint32_t head;
    uint32_t tail;
    uint8_t data[]; /* capacity * item_size */
};

static int consumer_pop(struct ring* r, spm_ip_mutex_t* mutex, spm_ip_semaphore_t* slots, spm_ip_semaphore_t* items, void* out_item, uint32_t item_size) {
    if (!r || !mutex || !slots || !items || !out_item) return -1;
    /* wait for item available */
    if (spm_ip_semaphore_wait(items) != SPM_IP_SUCCESS) return -1;
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        /* restore item semaphore on failure */
        spm_ip_semaphore_post(items);
        return -1;
    }
    uint32_t idx = r->tail % r->capacity;
    uint8_t* src = r->data + (size_t)idx * r->item_size;
    memcpy(out_item, src, item_size);
    /* optionally clear slot for debugging */
    memset(src, 0, item_size);
    r->tail = r->tail + 1;
    spm_ip_mutex_unlock(mutex);
    spm_ip_semaphore_post(slots); /* signal free slot */
    return 0;
}

static void print_usage(const char* argv0) {
    printf("Usage: %s [--name NAME] [--count N] [--help]\n", argv0);
    printf("Defaults: name=%s count=100\n", DEFAULT_SHM_NAME);
}

int main(int argc, char** argv) {
    const char* shm_name = DEFAULT_SHM_NAME;
    int count = 100;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--name") == 0 && i+1 < argc) {
            shm_name = argv[++i];
        } else if (strcmp(argv[i], "--count") == 0 && i+1 < argc) {
            count = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            print_usage(argv[0]);
            return 1;
        }
    }

    printf("Consumer: shm_name=%s count=%d\n", shm_name, count);

    spm_ip_shm_mgr_t* mgr = NULL;
    if (spm_ip_open_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
        fprintf(stderr, "consumer: open_shm failed\n");
        return 1;
    }

    void* addr = NULL;
    if (spm_ip_find_address_by_name(mgr, RING_NAME, &addr) != SPM_IP_SUCCESS || !addr) {
        fprintf(stderr, "consumer: find ring failed\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    }
    struct ring* r = (struct ring*)addr;

    spm_ip_mutex_t* mutex = NULL;
    spm_ip_semaphore_t* slots = NULL;
    spm_ip_semaphore_t* items = NULL;
    if (spm_ip_named_mutex_find(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "consumer: mutex find failed\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    }
    if (spm_ip_named_semaphore_find(mgr, SLOTS_SEM_NAME, &slots) != SPM_IP_SUCCESS ||
        spm_ip_named_semaphore_find(mgr, ITEMS_SEM_NAME, &items) != SPM_IP_SUCCESS) {
        fprintf(stderr, "consumer: semaphore find failed\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }

    char item[ITEM_SIZE];
    for (int i = 0; i < count; ++i) {
        if (consumer_pop(r, mutex, slots, items, item, r->item_size) != 0) {
            fprintf(stderr, "consumer: pop failed at iter %d, retrying\n", i);
            msleep(1);
            --i; /* retry until we consume requested count */
            continue;
        }
        printf("consumer: got %d -> \"%s\" (tail=%u)\n", i, item, r->tail);
    }

    spm_ip_delete_shm_mgr(&mgr);
    printf("consumer: finished\n");
    return 0;
}