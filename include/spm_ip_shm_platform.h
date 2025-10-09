#ifndef SPM_IP_SHM_PLATFORM_H
#define SPM_IP_SHM_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
#include <windows.h>
typedef volatile LONG atomic_uint_t;
#else
#include <stdatomic.h>
typedef atomic_uint atomic_uint_t;
#endif

/* Forward declaration of metadata header (full definition in include/spm_ip_shm.h) */
struct spm_ip_metadata_header;

/* Platform-specific atomic helpers (prefixed spm_ip_) */
int spm_ip_atomic_compare_exchange_weak(atomic_uint_t* obj, uint32_t* expected, uint32_t desired);
int spm_ip_atomic_compare_exchange_strong(atomic_uint_t* obj, uint32_t* expected, uint32_t desired);
void spm_ip_atomic_store(atomic_uint_t* obj, uint32_t val);
uint32_t spm_ip_atomic_load(atomic_uint_t* obj);
uint32_t spm_ip_atomic_fetch_add(atomic_uint_t* obj, uint32_t v);
uint32_t spm_ip_atomic_fetch_sub(atomic_uint_t* obj, uint32_t v);
uint32_t spm_ip_atomic_exchange(atomic_uint_t* obj, uint32_t v);

/* CPU memory barrier helper.
 * Use this to enforce ordering between platform_flush (which makes bytes visible
 * to other mappers) and the atomic publish (atomic_store) so that writers ensure
 * payload -> flush -> memory_barrier -> atomic_store semantics across platforms.
 */
void platform_memory_barrier(void);
 
/* Compatibility macros mapping common atomic names to platform helpers */
#define atomic_compare_exchange_weak   spm_ip_atomic_compare_exchange_weak
#define atomic_compare_exchange_strong spm_ip_atomic_compare_exchange_strong
#define atomic_store                   spm_ip_atomic_store
#define atomic_load                    spm_ip_atomic_load
#define atomic_fetch_add               spm_ip_atomic_fetch_add
#define atomic_fetch_sub               spm_ip_atomic_fetch_sub
#define atomic_exchange                spm_ip_atomic_exchange

/* Shared memory / mapping abstractions */
int platform_map_create(const char* norm_name, size_t size, void** out_ptr, void** out_handle);
int platform_map_open(const char* norm_name, void** out_ptr, size_t* out_size, void** out_handle);
void platform_map_unmap_close(void* base, size_t size, void* handle);
void platform_flush(void* addr, size_t len);
void platform_sleep_ms(int ms);
uint64_t platform_current_time_ms(void);

/* Lightweight wait/wake primitives */
void platform_specific_wait(volatile uint32_t* addr, uint32_t val);
void platform_specific_wake(volatile uint32_t* addr, int count);

#ifdef __cplusplus
}
#endif

#endif /* SPM_IP_SHM_PLATFORM_H */