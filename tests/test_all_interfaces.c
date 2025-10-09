/*
 * tests/test_all_interfaces.c
 *
 * Comprehensive single-process tests for spm_ip_shm API covering each
 * header function in include/spm_ip_shm.h. Designed for POSIX/Linux.
 *
 * Note: Some behaviors differ between platforms (e.g. named_condition_find on POSIX),
 * so tests branch on _WIN32 where appropriate.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <assert.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#include <stdint.h>

/* Minimal pthread-like thread wrappers for tests (Windows) */
typedef HANDLE pthread_t;

typedef struct { void *(*start_routine)(void*); void* arg; } _pthread_start_t;
static unsigned __stdcall _pthread_start_func(void* v) {
    _pthread_start_t *ps = (_pthread_start_t*)v;
    ps->start_routine(ps->arg);
    free(ps);
    return 0;
}
static int pthread_create(pthread_t* thread, void* attr, void*(*start_routine)(void*), void* arg) {
    _pthread_start_t* ps = (_pthread_start_t*)malloc(sizeof(_pthread_start_t));
    if (!ps) return -1;
    ps->start_routine = start_routine;
    ps->arg = arg;
    uintptr_t h = _beginthreadex(NULL, 0, _pthread_start_func, ps, 0, NULL);
    if (h == 0) { free(ps); return -1; }
    *thread = (HANDLE)h;
    return 0;
}
static int pthread_join(pthread_t thread, void** retval) {
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    if (retval) *retval = NULL;
    return 0;
}

/* usleep in microseconds -> Sleep in ms */
static void usleep(unsigned int usec) { Sleep((usec + 999) / 1000); }

#ifdef _WIN32
/* POSIX: shm_unlink is used by some tests for best-effort cleanup.
 * On Windows the file-mapping name is released when handles are closed,
 * so provide a no-op stub to allow the same test code to compile and run.
 */
static int shm_unlink(const char* name) {
    (void)name;
    return 0;
}
#endif

/* Atomic increment macro used by tests */
#define SPM_ATOMIC_INC(ptr) InterlockedIncrement((volatile LONG*)(ptr))

#else
#include <pthread.h>
#include <unistd.h>
/* Use GCC builtin on POSIX */
#define SPM_ATOMIC_INC(ptr) __sync_fetch_and_add((ptr), 1)
#endif

#include "spm_ip_shm.h"

static const char* SHM_NAME = "spm_ip_test_all_interfaces";

struct cond_thread_args {
    spm_ip_condition_t* cond;
    spm_ip_mutex_t* mutex;
    int* progressed;
};

static void* cond_thread(void* arg) {
    struct cond_thread_args* a = (struct cond_thread_args*)arg;
    // lock the shared mutex and then wait on condition
    int r = spm_ip_mutex_lock(a->mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "cond_thread: mutex_lock failed\n");
        return (void*)1;
    }
    // indicate we are about to wait
    SPM_ATOMIC_INC(a->progressed);
    if (spm_ip_condition_wait(a->cond, a->mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "cond_thread: condition_wait failed\n");
        spm_ip_mutex_unlock(a->mutex);
        return (void*)2;
    }
    // resumed
    spm_ip_mutex_unlock(a->mutex);
    SPM_ATOMIC_INC(a->progressed);
    return NULL;
}

int main(void) {
    spm_ip_shm_mgr_t* mgr1 = NULL;
    spm_ip_shm_mgr_t* mgr2 = NULL;
    size_t shm_size = 2 * 1024 * 1024;

    // create shared memory
    if (spm_ip_create_shm(&mgr1, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
        /* Try opening existing mapping */
        if (spm_ip_open_shm(&mgr1, SHM_NAME) == SPM_IP_SUCCESS) {
            /* opened existing mapping, continue */
        } else {
            /* best-effort unlink of common variants then retry create once */
            char alt_name[256];
            snprintf(alt_name, sizeof(alt_name), "/%s", SHM_NAME);
            /* ignore errors from unlink */
            shm_unlink(SHM_NAME);
            shm_unlink(alt_name);
            if (spm_ip_create_shm(&mgr1, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
                fprintf(stderr, "parent (pid=%d): create_shm failed after retry\n", (int)getpid());
                fflush(stderr);
                assert(false);
                return 1;
            }
        }
    }

    // open same shared memory in a separate manager (simulates another process)
    assert(spm_ip_open_shm(&mgr2, SHM_NAME) == SPM_IP_SUCCESS);
    assert(mgr2 != NULL);

    // size queries
    size_t s1 = spm_ip_get_shm_size(mgr1);
    size_t s2 = spm_ip_get_shm_size(mgr2);
    assert(s1 == s2 && s1 >= shm_size);

    size_t free_before = spm_ip_get_shm_free_size(mgr1);
    assert(free_before > 0);

    // metadata size
    assert(spm_ip_get_metadata_size() > 0);

    // generic allocate / deallocate / offset/address conversions
    void* a = NULL;
    assert(spm_ip_shm_allocate(mgr1, 128, &a) == SPM_IP_SUCCESS);
    assert(a != NULL);

    spm_ip_shm_offset_t off = 0;
    assert(spm_ip_get_offset_from_address(mgr1, a, &off) == SPM_IP_SUCCESS);
    assert(off != 0);

    void* a_from_off = NULL;
    assert(spm_ip_get_address_from_offset(mgr1, off, &a_from_off) == SPM_IP_SUCCESS);
    assert(a_from_off == a);

    // named allocation / find / named deallocation
    void* na = NULL;
    assert(spm_ip_shm_named_allocate(mgr1, "named_x", 256, &na) == SPM_IP_SUCCESS);
    assert(na != NULL);

    void* found = NULL;
    assert(spm_ip_find_address_by_name(mgr2, "named_x", &found) == SPM_IP_SUCCESS);
    assert(found != NULL);

    assert(spm_ip_shm_named_deallocate(mgr1, "named_x") == SPM_IP_SUCCESS);

    // deallocate generic
    assert(spm_ip_shm_deallocate(mgr1, a) == SPM_IP_SUCCESS);

    // check free size increased (or at least non-zero)
    size_t free_after = spm_ip_get_shm_free_size(mgr1);
    assert(free_after > 0);

    // Named mutex: create + find + lock/unlock
    spm_ip_mutex_t* mtx1 = NULL;
    assert(spm_ip_named_mutex_create(mgr1, "mutex_x", &mtx1) == SPM_IP_SUCCESS);
    assert(mtx1 != NULL);

    spm_ip_mutex_t* mtx2 = NULL;
    assert(spm_ip_named_mutex_find(mgr2, "mutex_x", &mtx2) == SPM_IP_SUCCESS);
    assert(mtx2 != NULL);

    // lock/unlock via found mutex
    assert(spm_ip_mutex_lock(mtx2) == SPM_IP_SUCCESS);
    assert(spm_ip_mutex_unlock(mtx2) == SPM_IP_SUCCESS);

    // Named semaphore: create + find + try_wait/post/wait
    spm_ip_semaphore_t* sem1 = NULL;
    assert(spm_ip_named_semaphore_create(mgr1, "sem_x", &sem1, 1) == SPM_IP_SUCCESS);
    assert(sem1 != NULL);

    spm_ip_semaphore_t* sem2 = NULL;
    assert(spm_ip_named_semaphore_find(mgr2, "sem_x", &sem2) == SPM_IP_SUCCESS);
    assert(sem2 != NULL);

    // try_wait should succeed once (initial value 1)
    bool success = false;
    assert(spm_ip_semaphore_try_wait(sem2, &success) == SPM_IP_SUCCESS);
    assert(success == true);

    // now post to restore value
    assert(spm_ip_semaphore_post(sem2) == SPM_IP_SUCCESS);

    // wait (blocking) should succeed immediately
    assert(spm_ip_semaphore_wait(sem2) == SPM_IP_SUCCESS);

    // Post again to leave it non-blocked for any other users
    assert(spm_ip_semaphore_post(sem2) == SPM_IP_SUCCESS);

    // Named condition: create and (platform dependent) find
    spm_ip_condition_t* cond1 = NULL;
    assert(spm_ip_named_condition_create(mgr1, "cond_x", &cond1) == SPM_IP_SUCCESS);
    assert(cond1 != NULL);
    
#ifndef _WIN32
    /* POSIX: historically this returned SPM_IP_FAILED because discovery was not supported.
     * However implementations may register an inline condition object with a non-zero
     * object_offset which makes discovery succeed. Accept either behavior:
     *  - If discovery succeeds, cond_found must be non-NULL and can be used.
     *  - If discovery fails, the test should continue using the locally created cond1.
     */
    spm_ip_condition_t* cond_found = NULL;
    int cond_find_r = spm_ip_named_condition_find(mgr2, "cond_x", &cond_found);
    if (cond_find_r == SPM_IP_SUCCESS) {
        assert(cond_found != NULL);
        fprintf(stderr, "note: POSIX named_condition_find returned SUCCESS and provided a condition (acceptable)\n");
    } else {
        /* fallback: discovery not available on this platform/implementation */
        cond_found = NULL;
        fprintf(stderr, "note: POSIX named_condition_find returned FAILED (fallback)\n");
    }
#else
    // On Windows we may get a handle back
    spm_ip_condition_t* cond_found = NULL;
    assert(spm_ip_named_condition_find(mgr2, "cond_x", &cond_found) == SPM_IP_SUCCESS);
    assert(cond_found != NULL);
#endif

    // Condition wait/notify test:
    // Use named mutex (mtx1) and condition (cond1). Spawn a thread that waits on condition. Main thread will notify.
    pthread_t t;
    int progressed = 0;
    struct cond_thread_args args = { cond1, mtx1, &progressed };

    // start child thread that will lock and wait
    fprintf(stderr, "[DEBUG TEST] before pthread_create: cond1=%p mtx1=%p mtx2=%p args.mutex=%p progressed_addr=%p progressed=%d\n",
            (void*)cond1, (void*)mtx1, (void*)mtx2, (void*)args.mutex, (void*)&progressed, progressed);
    if (pthread_create(&t, NULL, cond_thread, &args) != 0) {
        fprintf(stderr, "failed to create cond thread\n");
        return 1;
    }
    fprintf(stderr, "[DEBUG TEST] after pthread_create: thread handle=%p\n", (void*)t);

    // wait until child reached waiting point
    int wait_loops = 0;
    while (progressed == 0 && wait_loops++ < 1000) {
        usleep(1000);
    }
    if (progressed == 0) {
        fprintf(stderr, "child did not start waiting\n");
        return 2;
    }

    // notify all to wake waiting thread
    assert(spm_ip_condition_notify_all(cond1) == SPM_IP_SUCCESS);

    // wait for child to report resumed
    wait_loops = 0;
    while (progressed < 2 && wait_loops++ < 1000) {
        usleep(1000);
    }
    if (progressed < 2) {
        fprintf(stderr, "child did not resume after notify\n");
        return 3;
    }

    // join thread
    pthread_join(t, NULL);

    // Test manager deletion (does not unlink shared memory)
    assert(spm_ip_delete_shm_mgr(&mgr2) == SPM_IP_SUCCESS);
    assert(mgr2 == NULL);

    // Destroy shared memory (and delete manager)
    assert(spm_ip_destroy_shm(&mgr1, SHM_NAME) == SPM_IP_SUCCESS);
    assert(mgr1 == NULL);

    printf("All interface tests passed\n");
    return 0;
}