#ifndef SPM_IP_SHM_H
#define SPM_IP_SHM_H

#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Export/import macro */
#ifndef SPM_IP_API
  #if defined(_WIN32) || defined(_WIN64)
    #ifdef SPM_XP_SHM_EXPORTS
      #define SPM_IP_API __declspec(dllexport)
    #else
      #define SPM_IP_API __declspec(dllimport)
    #endif
  #else
    #define SPM_IP_API
  #endif
#endif

typedef enum { SPM_IP_SUCCESS = 0, SPM_IP_FAILED = -1 } spm_ip_error_t;

/* Opaque manager and sync types */
typedef struct spm_ip_shm_mgr spm_ip_shm_mgr_t;
typedef size_t spm_ip_shm_offset_t;
typedef struct spm_ip_mutex spm_ip_mutex_t;
typedef struct spm_ip_semaphore spm_ip_semaphore_t;
typedef struct spm_ip_condition spm_ip_condition_t;

/* Shared memory lifecycle */
SPM_IP_API spm_ip_error_t spm_ip_create_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name, size_t size);
SPM_IP_API spm_ip_error_t spm_ip_open_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name);
/* 不删除共享内存，只释放管理器资源 */
SPM_IP_API spm_ip_error_t spm_ip_delete_shm_mgr(spm_ip_shm_mgr_t** shm_mgr);
/* 删除共享内存并释放管理器资源 */
SPM_IP_API spm_ip_error_t spm_ip_destroy_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name);

/* Query */
SPM_IP_API size_t spm_ip_get_shm_size(spm_ip_shm_mgr_t* shm_mgr);
SPM_IP_API size_t spm_ip_get_shm_free_size(spm_ip_shm_mgr_t* shm_mgr);

/* Named allocation / lookup
   Note: use void** for out-address parameters in C (no C++ references) */
SPM_IP_API spm_ip_error_t spm_ip_shm_named_allocate(spm_ip_shm_mgr_t* shm_mgr, const char* name, const size_t size, void** address);
SPM_IP_API spm_ip_error_t spm_ip_find_address_by_name(spm_ip_shm_mgr_t* shm_mgr, const char* name, void** address);
SPM_IP_API spm_ip_error_t spm_ip_shm_named_deallocate(spm_ip_shm_mgr_t* shm_mgr, const char* name);

/* Generic allocation */
SPM_IP_API spm_ip_error_t spm_ip_shm_allocate(spm_ip_shm_mgr_t* shm_mgr, const size_t size, void** address);
SPM_IP_API spm_ip_error_t spm_ip_shm_deallocate(spm_ip_shm_mgr_t* shm_mgr, void* address);

/* Address/offset conversion */
SPM_IP_API spm_ip_error_t spm_ip_get_address_from_offset(spm_ip_shm_mgr_t* shm_mgr, const spm_ip_shm_offset_t offset, void** address);
SPM_IP_API spm_ip_error_t spm_ip_get_offset_from_address(spm_ip_shm_mgr_t* shm_mgr, const void* address, spm_ip_shm_offset_t* offset);
/* Return the size (in bytes) of the shared metadata header placed at the start of the data area.
 * This allows callers to compute available data-region sizes and fallback offsets correctly.
 */
SPM_IP_API size_t spm_ip_get_metadata_size(void);

/* Mutex */
SPM_IP_API spm_ip_error_t spm_ip_named_mutex_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex);
SPM_IP_API spm_ip_error_t spm_ip_named_mutex_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex);
SPM_IP_API spm_ip_error_t spm_ip_mutex_lock(spm_ip_mutex_t* mutex);
SPM_IP_API spm_ip_error_t spm_ip_mutex_unlock(spm_ip_mutex_t* mutex);

/* Semaphore */
SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore, int init_val);
SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore);
SPM_IP_API spm_ip_error_t spm_ip_semaphore_post(spm_ip_semaphore_t* semaphore);
SPM_IP_API spm_ip_error_t spm_ip_semaphore_wait(spm_ip_semaphore_t* semaphore);
SPM_IP_API spm_ip_error_t spm_ip_semaphore_try_wait(spm_ip_semaphore_t* semaphore, bool* success);

/* Condition variable / event */
SPM_IP_API spm_ip_error_t spm_ip_named_condition_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition);
SPM_IP_API spm_ip_error_t spm_ip_named_condition_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition);
SPM_IP_API spm_ip_error_t spm_ip_condition_notify_all(spm_ip_condition_t* condition);
SPM_IP_API spm_ip_error_t spm_ip_condition_wait(spm_ip_condition_t* condition, spm_ip_mutex_t* mutex);

#ifdef __cplusplus
}
#endif

#endif /* SPM_IP_SHM_H */
