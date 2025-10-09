/* src/spm_ip_shm_posix.c
 * Auto-generated: POSIX-specific implementation extracted from src/spm_ip_shm.c
 * Original author and copyright preserved.
 */

#include "spm_ip_shm_platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/syscall.h>
#include <linux/futex.h>
#include <sys/types.h>
#include <semaphore.h>
#include <pthread.h>
#include <stdint.h>
#include <inttypes.h>

/* Atomic helpers using C11 atomics */
int atomic_compare_exchange_weak(atomic_uint_t* obj, uint32_t* expected, uint32_t desired) {
    return atomic_compare_exchange_weak_explicit(obj, expected, desired, memory_order_acq_rel, memory_order_relaxed) ? 1 : 0;
}
int atomic_compare_exchange_strong(atomic_uint_t* obj, uint32_t* expected, uint32_t desired) {
    return atomic_compare_exchange_strong_explicit(obj, expected, desired, memory_order_acq_rel, memory_order_relaxed) ? 1 : 0;
}
void atomic_store(atomic_uint_t* obj, uint32_t val) {
    atomic_store_explicit(obj, val, memory_order_release);
}
uint32_t atomic_load(atomic_uint_t* obj) {
    return atomic_load_explicit(obj, memory_order_acquire);
}
uint32_t atomic_fetch_add(atomic_uint_t* obj, uint32_t v) {
    return atomic_fetch_add_explicit(obj, v, memory_order_acq_rel);
}
uint32_t atomic_fetch_sub(atomic_uint_t* obj, uint32_t v) {
    return atomic_fetch_sub_explicit(obj, v, memory_order_acq_rel);
}
uint32_t atomic_exchange(atomic_uint_t* obj, uint32_t v) {
    return atomic_exchange_explicit(obj, v, memory_order_acq_rel);
}

/* Shared memory mapping implementation for POSIX */
int platform_map_create(const char* norm_name, size_t size, void** out_ptr, void** out_handle) {
    if (!norm_name || !out_ptr || !out_handle) return -1;
    int fd = shm_open(norm_name, O_CREAT | O_RDWR | O_EXCL, 0666);
    if (fd == -1) return -1;
    if (ftruncate(fd, (off_t)size) == -1) {
        close(fd);
        shm_unlink(norm_name);
        return -1;
    }
    void* ptr = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        shm_unlink(norm_name);
        return -1;
    }
    *out_ptr = ptr;
    *out_handle = (void*)(intptr_t)fd;
    return 0;
}

int platform_map_open(const char* norm_name, void** out_ptr, size_t* out_size, void** out_handle) {
    if (!norm_name || !out_ptr || !out_size || !out_handle) return -1;
    int fd = shm_open(norm_name, O_RDWR, 0666);
    if (fd == -1) return -1;
    struct stat sb;
    if (fstat(fd, &sb) == -1) { close(fd); return -1; }
    size_t total = (size_t)sb.st_size;
    void* ptr = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) { close(fd); return -1; }
    *out_ptr = ptr;
    *out_size = total;
    *out_handle = (void*)(intptr_t)fd;
    return 0;
}

void platform_map_unmap_close(void* base, size_t size, void* handle) {
    if (base && size > 0) munmap(base, size);
    if (handle) {
        int fd = (int)(intptr_t)handle;
        close(fd);
    }
}

void platform_flush(void* addr, size_t len) {
    if (!addr || len == 0) return;
    /* best-effort msync; ignore errors */
    msync(addr, len, MS_SYNC);
}

/* CPU/full memory barrier to enforce ordering between platform_flush() and atomic stores.
 * Use this on POSIX to ensure store-release semantics across threads/processes as required
 * by the publish sequence (payload -> platform_flush -> platform_memory_barrier -> atomic_store).
 */
#include <stdatomic.h>
void platform_memory_barrier(void) {
    atomic_thread_fence(memory_order_seq_cst);
}

void platform_sleep_ms(int ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000;
    nanosleep(&ts, NULL);
}

uint64_t platform_current_time_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void platform_specific_wait(volatile uint32_t* addr, uint32_t val) {
    if (!addr) return;
    syscall(SYS_futex, (int*)addr, FUTEX_WAIT, val, NULL, NULL, 0);
}

void platform_specific_wake(volatile uint32_t* addr, int count) {
    if (!addr) return;
    syscall(SYS_futex, (int*)addr, FUTEX_WAKE, count, NULL, NULL, 0);
}

/* End of POSIX implementation */