/* src/spm_ip_shm_win.c
 * Auto-generated: Windows-specific implementation extracted from src/spm_ip_shm.c
 * Original author and copyright preserved.
 *
 * Implements platform mapping, atomic helpers and simple wait/wake for Windows.
 */

#include "spm_ip_shm.h"
#include "spm_ip_shm_platform.h"

#ifdef _WIN32

#include <windows.h>
#include <intrin.h>
#include <stdint.h>

/* Atomic helpers mapped to Interlocked* APIs */
int atomic_compare_exchange_weak(atomic_uint_t* obj, uint32_t* expected, uint32_t desired) {
    LONG orig = InterlockedCompareExchange((volatile LONG*)obj, (LONG)desired, (LONG)(*expected));
    if (orig == (LONG)(*expected)) return 1;
    *expected = (uint32_t)orig;
    return 0;
}
int atomic_compare_exchange_strong(atomic_uint_t* obj, uint32_t* expected, uint32_t desired) {
    return atomic_compare_exchange_weak(obj, expected, desired);
}
void atomic_store(atomic_uint_t* obj, uint32_t val) {
    InterlockedExchange((volatile LONG*)obj, (LONG)val);
}
uint32_t atomic_load(atomic_uint_t* obj) {
    return (uint32_t)InterlockedCompareExchange((volatile LONG*)obj, 0, 0);
}
uint32_t atomic_fetch_add(atomic_uint_t* obj, uint32_t v) {
    return (uint32_t)InterlockedExchangeAdd((volatile LONG*)obj, (LONG)v);
}
uint32_t atomic_fetch_sub(atomic_uint_t* obj, uint32_t v) {
    return (uint32_t)InterlockedExchangeAdd((volatile LONG*)obj, -((LONG)v));
}
uint32_t atomic_exchange(atomic_uint_t* obj, uint32_t v) {
    return (uint32_t)InterlockedExchange((volatile LONG*)obj, (LONG)v);
}

/* Shared memory mapping for Windows */
int platform_map_create(const char* norm_name, size_t size, void** out_ptr, void** out_handle) {
    if (!norm_name || !out_ptr || !out_handle) return -1;
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)size, norm_name);
    if (h == NULL) return -1;
    void* ptr = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, size);
    if (ptr == NULL) { CloseHandle(h); return -1; }
    *out_ptr = ptr;
    *out_handle = (void*)h;
    return 0;
}

int platform_map_open(const char* norm_name, void** out_ptr, size_t* out_size, void** out_handle) {
    if (!norm_name || !out_ptr || !out_size || !out_handle) return -1;
    HANDLE h = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, norm_name);
    if (h == NULL) return -1;
    /* Map first page to read metadata->total_size, then remap full range */
    void* ptr = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, 4096);
    if (!ptr) { CloseHandle(h); return -1; }
    /* Read total size - treat first bytes as header; caller will validate */
    uint64_t total = 0;
    /* defensive: use a byte-pointer cast so pointer arithmetic is well-defined for void* */
    memcpy(&total, (const uint8_t*)ptr + offsetof(struct spm_ip_metadata_header, total_size), sizeof(uint64_t));
    UnmapViewOfFile(ptr);
    if (total == 0) {
        /* Unknown size - fail conservatively */
        CloseHandle(h);
        return -1;
    }
    ptr = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, (SIZE_T)total);
    if (!ptr) { CloseHandle(h); return -1; }
    *out_ptr = ptr;
    *out_size = (size_t)total;
    *out_handle = (void*)h;
    return 0;
}

void platform_map_unmap_close(void* base, size_t size, void* handle) {
    (void)size;
    if (base) UnmapViewOfFile(base);
    if (handle) CloseHandle((HANDLE)handle);
}

void platform_flush(void* addr, size_t len) {
    if (!addr || len == 0) return;
    FlushViewOfFile(addr, (SIZE_T)len);
}

/* CPU/full memory barrier to enforce ordering between platform_flush() and atomic stores.
 * Use this on Windows to ensure store-release semantics across threads/processes as required
 * by the publish sequence (payload -> platform_flush -> platform_memory_barrier -> atomic_store).
 */
void platform_memory_barrier(void) {
    /* MemoryBarrier is provided by Windows API and issues a full barrier. */
    MemoryBarrier();
}

void platform_sleep_ms(int ms) {
    if (ms <= 0) return;
    Sleep((DWORD)ms);
}

uint64_t platform_current_time_ms(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = (((uint64_t)ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return t / 10000;
}

/* Simple wait/wake: polling-based fallback (matches original conservative behavior) */
void platform_specific_wait(volatile uint32_t* addr, uint32_t val) {
    if (!addr) return;
    while (atomic_load((atomic_uint_t*)addr) == val) {
        Sleep(1);
    }
}

void platform_specific_wake(volatile uint32_t* addr, int count) {
    (void)addr; (void)count;
    /* No-op: polling waiters will observe value change */
}

#endif /* _WIN32 */