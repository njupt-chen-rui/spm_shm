/*
 * tests/test_spm_ip_mpmc.c
 *
 * Multi-producer / multi-consumer example & test using spm_ip_shm API.
 *
 * Parent process:
 *   - create shared memory
 *   - create a ring buffer object in shared memory (named "mpmc_ring")
 *   - create a named mutex "mpmc_mutex"
 *   - create two named semaphores: "mpmc_slots" (initial = capacity) and "mpmc_items" (initial = 0)
 *   - spawn producer and consumer child processes
 *
 * Child processes (producers / consumers):
 *   - open shared memory by name
 *   - find ring address by name
 *   - find mutex and semaphores by name
 *   - producers push 'iterations' items
 *   - consumers pop until they have consumed their share (or until total produced consumed)
 *
 * Usage:
 *   Parent: ./spm_ip_mpmc_test
 *   (parent spawns children automatically; supports environment with fork on POSIX)
 *
 * Notes:
 *   This test aims to be simple and portable across POSIX/Windows (where possible).
 *   It intentionally keeps validation lightweight (prints progress and basic sanity checks).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "spm_ip_shm.h"

static spm_ip_shm_mgr_t* g_mgr = NULL;

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <time.h>
#endif

#define DEFAULT_SHM_NAME "spm_ip_mpmc_test"
#define RING_NAME "mpmc_ring"
#define MUTEX_NAME "mpmc_mutex"
#define SLOTS_SEM_NAME "mpmc_slots"
#define ITEMS_SEM_NAME "mpmc_items"

#define DEFAULT_CAPACITY 64
#define ITEM_SIZE 64

/* defaults */
#define DEFAULT_PRODUCERS 3
#define DEFAULT_CONSUMERS 3
#define DEFAULT_ITERATIONS 200

/* ring buffer structure stored in shared memory */
struct mpmc_ring {
    uint32_t capacity;
    uint32_t item_size;
    uint32_t head; /* index for next write (mod capacity) */
    uint32_t tail; /* index for next read  (mod capacity) */
    /* padding to 8 bytes alignment if needed */
    uint8_t data[]; /* capacity * item_size bytes */
};

static void msleep(unsigned ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = { ms/1000, (ms%1000)*1000000 };
    nanosleep(&ts, NULL);
#endif
}

/* helper: create ring in shm (parent) */
static int create_ring_in_shm(spm_ip_shm_mgr_t* mgr, const char* name, uint32_t capacity, uint32_t item_size, struct mpmc_ring** out_ring) {
    if (!mgr || !name || !out_ring) return -1;
    size_t needed = sizeof(struct mpmc_ring) + (size_t)capacity * item_size;
    void* addr = NULL;
    if (spm_ip_shm_named_allocate(mgr, name, needed, &addr) != SPM_IP_SUCCESS) {
        return -1;
    }
    struct mpmc_ring* r = (struct mpmc_ring*)addr;
    /* initialize only once (parent calls create) */
    r->capacity = capacity;
    r->item_size = item_size;
    r->head = 0;
    r->tail = 0;
    /* zero data region */
    memset(r->data, 0, (size_t)capacity * item_size);
    *out_ring = r;
    return 0;
}

/* helper: producer pushes a single item (blocking) */
static int producer_push(struct mpmc_ring* r, spm_ip_mutex_t* mutex, spm_ip_semaphore_t* slots, spm_ip_semaphore_t* items, const void* item, uint32_t item_size) {
    if (!r || !mutex || !slots || !items || !item) return -1;
    if (spm_ip_semaphore_wait(slots) != SPM_IP_SUCCESS) return -1; /* wait for free slot */
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        /* restore slot if lock fails */
        spm_ip_semaphore_post(slots);
        return -1;
    }
    uint32_t idx = r->head % r->capacity;
    uint8_t* dest = r->data + (size_t)idx * r->item_size;
    memcpy(dest, item, item_size);
    /* memory visible to other processes after unlock (mutex implementation uses atomic/futex) */
    r->head = r->head + 1;
    spm_ip_mutex_unlock(mutex);
    spm_ip_semaphore_post(items); /* signal item available */
    return 0;
}

/* helper: consumer pops a single item (blocking) */
static int consumer_pop(struct mpmc_ring* r, spm_ip_mutex_t* mutex, spm_ip_semaphore_t* slots, spm_ip_semaphore_t* items, void* out_item, uint32_t item_size) {
    if (!r || !mutex || !slots || !items || !out_item) return -1;
    if (spm_ip_semaphore_wait(items) != SPM_IP_SUCCESS) return -1; /* wait for item */
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        /* restore item semaphore if lock fails */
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

/* Child main for producers */
static int producer_main(const char* shm_name, int iterations, int id) {
    /* Try to reuse inherited mapping (g_mgr) when forked; otherwise open by name. */
    spm_ip_shm_mgr_t* mgr = g_mgr;
    if (!mgr) {
        if (spm_ip_open_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
            fprintf(stderr, "producer %d: open_shm failed\n", id);
            return 1;
        }
    }
    void* ring_addr = NULL;
    if (spm_ip_find_address_by_name(mgr, RING_NAME, &ring_addr) != SPM_IP_SUCCESS || !ring_addr) {
        fprintf(stderr, "producer %d: find ring failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    }
    struct mpmc_ring* r = (struct mpmc_ring*)ring_addr;
    spm_ip_mutex_t* mutex = NULL;
    spm_ip_semaphore_t* slots = NULL;
    spm_ip_semaphore_t* items = NULL;
    if (spm_ip_named_mutex_find(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "producer %d: mutex find failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    }
    if (spm_ip_named_semaphore_find(mgr, SLOTS_SEM_NAME, &slots) != SPM_IP_SUCCESS ||
        spm_ip_named_semaphore_find(mgr, ITEMS_SEM_NAME, &items) != SPM_IP_SUCCESS) {
        fprintf(stderr, "producer %d: semaphore find failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }

    char item[ITEM_SIZE];
    for (int i = 0; i < iterations; ++i) {
        /* prepare simple payload */
        int written = snprintf(item, sizeof(item), "P%d seq=%d pid=%d", id, i, (int)getpid());
        (void)written;
        if (producer_push(r, mutex, slots, items, item, r->item_size) != 0) {
            fprintf(stderr, "producer %d: push failed at iter %d\n", id, i);
            msleep(1);
        }
        if ((i % 50) == 0) {
            fprintf(stderr, "producer %d: iter=%d head=%u\n", id, i, r->head);
        }
    }

    spm_ip_delete_shm_mgr(&mgr);
    return 0;
}

/* Child main for consumers */
static int consumer_main(const char* shm_name, int iterations, int id) {
    /* Try to reuse inherited mapping (g_mgr) when forked; otherwise open by name. */
    spm_ip_shm_mgr_t* mgr = g_mgr;
    if (!mgr) {
        if (spm_ip_open_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
            fprintf(stderr, "consumer %d: open_shm failed\n", id);
            return 1;
        }
    }
    void* ring_addr = NULL;
    if (spm_ip_find_address_by_name(mgr, RING_NAME, &ring_addr) != SPM_IP_SUCCESS || !ring_addr) {
        fprintf(stderr, "consumer %d: find ring failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    }
    struct mpmc_ring* r = (struct mpmc_ring*)ring_addr;
    spm_ip_mutex_t* mutex = NULL;
    spm_ip_semaphore_t* slots = NULL;
    spm_ip_semaphore_t* items = NULL;
    if (spm_ip_named_mutex_find(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "consumer %d: mutex find failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    }
    if (spm_ip_named_semaphore_find(mgr, SLOTS_SEM_NAME, &slots) != SPM_IP_SUCCESS ||
        spm_ip_named_semaphore_find(mgr, ITEMS_SEM_NAME, &items) != SPM_IP_SUCCESS) {
        fprintf(stderr, "consumer %d: semaphore find failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }

    char item[ITEM_SIZE];
    for (int i = 0; i < iterations; ++i) {
        if (consumer_pop(r, mutex, slots, items, item, r->item_size) != 0) {
            fprintf(stderr, "consumer %d: pop failed at iter %d\n", id, i);
            msleep(1);
            continue;
        }
        if ((i % 50) == 0) {
            fprintf(stderr, "consumer %d: iter=%d tail=%u item=\"%s\"\n", id, i, r->tail, item);
        }
    }

    spm_ip_delete_shm_mgr(&mgr);
    return 0;
}

int main(int argc, char** argv) {
    const char* shm_name = DEFAULT_SHM_NAME;
    int producers = DEFAULT_PRODUCERS;
    int consumers = DEFAULT_CONSUMERS;
    int iterations = DEFAULT_ITERATIONS;
    int capacity = DEFAULT_CAPACITY;

    /* allow overriding via argv for flexibility */
    if (argc > 1 && strcmp(argv[1], "prod") == 0) {
        /* direct child producer mode: argv: prod <shmname> <iterations> <id> */
        const char* name = (argc > 2) ? argv[2] : shm_name;
        int it = (argc > 3) ? atoi(argv[3]) : iterations;
        int id = (argc > 4) ? atoi(argv[4]) : 0;
        return producer_main(name, it, id);
    }
    if (argc > 1 && strcmp(argv[1], "cons") == 0) {
        /* direct child consumer mode: argv: cons <shmname> <iterations> <id> */
        const char* name = (argc > 2) ? argv[2] : shm_name;
        int it = (argc > 3) ? atoi(argv[3]) : iterations;
        int id = (argc > 4) ? atoi(argv[4]) : 0;
        return consumer_main(name, it, id);
    }

    /* Parent: optional args: <producers> <consumers> <iterations> <capacity> */
    if (argc > 1) producers = atoi(argv[1]);
    if (argc > 2) consumers = atoi(argv[2]);
    if (argc > 3) iterations = atoi(argv[3]);
    if (argc > 4) capacity = atoi(argv[4]);

    printf("MPMC test: producers=%d consumers=%d iterations=%d capacity=%d\n",
           producers, consumers, iterations, capacity);

    spm_ip_shm_mgr_t* mgr = NULL;
    size_t shm_size = 8 * 1024 * 1024; /* 8MB default */
    if (spm_ip_create_shm(&mgr, shm_name, shm_size) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: create_shm failed\n");
        return 1;
    }

    /* create ring buffer in shared memory */
    struct mpmc_ring* ring = NULL;
    if (create_ring_in_shm(mgr, RING_NAME, (uint32_t)capacity, ITEM_SIZE, &ring) != 0) {
        fprintf(stderr, "parent: create ring failed\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 2;
    }
    printf("parent: ring created capacity=%u item_size=%u\n", ring->capacity, ring->item_size);

    /* create sync objects */
    spm_ip_mutex_t* mutex = NULL;
    if (spm_ip_named_mutex_create(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: mutex create failed\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 3;
    }
    spm_ip_semaphore_t* slots = NULL;
    spm_ip_semaphore_t* items = NULL;
    if (spm_ip_named_semaphore_create(mgr, SLOTS_SEM_NAME, &slots, (int)capacity) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: slots semaphore create failed\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 4;
    }
    if (spm_ip_named_semaphore_create(mgr, ITEMS_SEM_NAME, &items, 0) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: items semaphore create failed\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 5;
    }

    /* spawn producers and consumers as child processes */
    /* expose manager to forked children so they can reuse inherited mapping */
    g_mgr = mgr;
#ifdef _WIN32
    /* Windows process spawning: use CreateProcess and pass args "prod"/"cons" */
    int total_children = producers + consumers;
    PROCESS_INFORMATION* pinfo = (PROCESS_INFORMATION*)calloc((size_t)total_children, sizeof(PROCESS_INFORMATION));
    if (!pinfo) {
        fprintf(stderr, "parent: failed to allocate PROCESS_INFORMATION array\n");
        spm_ip_destroy_shm(&mgr, shm_name);
        return 7;
    }

    char exe_path[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
    if (len == 0) {
        fprintf(stderr, "parent: GetModuleFileNameA failed\n");
        free(pinfo);
        spm_ip_destroy_shm(&mgr, shm_name);
        return 8;
    }

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);

    int idx = 0;
    /* spawn producers */
    for (int i = 0; i < producers; ++i) {
        char cmd[512];
        snprintf(cmd, sizeof(cmd), "\"%s\" prod %s %d %d", exe_path, shm_name, iterations, i);
        ZeroMemory(&pinfo[idx], sizeof(PROCESS_INFORMATION));
        BOOL created = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pinfo[idx]);
        if (!created) {
            /* fallback: try using exe_path as application name and cmd args separately */
            char args[256];
            snprintf(args, sizeof(args), "prod %s %d %d", shm_name, iterations, i);
            created = CreateProcessA(exe_path, args, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pinfo[idx]);
        }
        if (!created) {
            fprintf(stderr, "parent: CreateProcess failed for producer %d (err=%lu)\n", i, GetLastError());
            /* terminate already started children */
            for (int j = 0; j < idx; ++j) {
                TerminateProcess(pinfo[j].hProcess, 1);
                CloseHandle(pinfo[j].hProcess);
                CloseHandle(pinfo[j].hThread);
            }
            free(pinfo);
            spm_ip_destroy_shm(&mgr, shm_name);
            return 9;
        }
        idx++;
    }

    /* spawn consumers */
    for (int i = 0; i < consumers; ++i) {
        char cmd[512];
        snprintf(cmd, sizeof(cmd), "\"%s\" cons %s %d %d", exe_path, shm_name, iterations, i);
        ZeroMemory(&pinfo[idx], sizeof(PROCESS_INFORMATION));
        BOOL created = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pinfo[idx]);
        if (!created) {
            char args[256];
            snprintf(args, sizeof(args), "cons %s %d %d", shm_name, iterations, i);
            created = CreateProcessA(exe_path, args, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pinfo[idx]);
        }
        if (!created) {
            fprintf(stderr, "parent: CreateProcess failed for consumer %d (err=%lu)\n", i, GetLastError());
            for (int j = 0; j < idx; ++j) {
                TerminateProcess(pinfo[j].hProcess, 1);
                CloseHandle(pinfo[j].hProcess);
                CloseHandle(pinfo[j].hThread);
            }
            free(pinfo);
            spm_ip_destroy_shm(&mgr, shm_name);
            return 10;
        }
        idx++;
    }

    /* wait for children */
    for (int i = 0; i < total_children; ++i) {
        WaitForSingleObject(pinfo[i].hProcess, INFINITE);
        CloseHandle(pinfo[i].hProcess);
        CloseHandle(pinfo[i].hThread);
    }
    free(pinfo);
#else
    pid_t pids[256];
    int total_children = 0;
    /* producers */
    for (int i = 0; i < producers; ++i) {
        pid_t pid = fork();
        if (pid == 0) {
            /* child: directly run producer_main to preserve inherited mappings */
            int r = producer_main(shm_name, iterations, i);
            _exit(r);
        } else if (pid > 0) {
            pids[total_children++] = pid;
        } else {
            fprintf(stderr, "fork failed for producer %d\n", i);
        }
    }
    /* consumers */
    for (int i = 0; i < consumers; ++i) {
        pid_t pid = fork();
        if (pid == 0) {
            /* child: directly run consumer_main to preserve inherited mappings */
            int r = consumer_main(shm_name, iterations, i);
            _exit(r);
        } else if (pid > 0) {
            pids[total_children++] = pid;
        } else {
            fprintf(stderr, "fork failed for consumer %d\n", i);
        }
    }

    /* wait for children */
    for (int i = 0; i < total_children; ++i) {
        int status = 0;
        waitpid(pids[i], &status, 0);
    }
#endif

    /* cleanup resources */
    if (spm_ip_destroy_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: destroy_shm failed\n");
        return 6;
    }
    printf("mpmc test completed\n");
    return 0;
}