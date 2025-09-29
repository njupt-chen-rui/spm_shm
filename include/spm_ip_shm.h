#ifndef SPM_IP_SHM_H
#define SPM_IP_SHM_H

#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 导出/导入宏定义 */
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

/* 错误码枚举类型 */
typedef enum { SPM_IP_SUCCESS = 0, SPM_IP_FAILED = -1 } spm_ip_error_t;

/* 不透明管理器和同步类型定义 */
typedef struct spm_ip_shm_mgr spm_ip_shm_mgr_t;        /* 共享内存管理器类型 (不透明) */
typedef size_t spm_ip_shm_offset_t;                    /* 共享内存偏移量类型 */
typedef struct spm_ip_mutex spm_ip_mutex_t;            /* 互斥量类型 */
typedef struct spm_ip_semaphore spm_ip_semaphore_t;    /* 信号量类型 */
typedef struct spm_ip_condition spm_ip_condition_t;    /* 条件变量类型 */

/* 运行时优化相关常量（仅用于可选初始化/测试）
 * - 这些定义仅用于运行时加速（分离空闲链表、预分配池和细粒度锁）。
 * - 它们不改变共享内存在持久化元数据中的布局，保持与现有 API 的兼容性。
 */
#define SPM_IP_POOL_COMMON_COUNT 4
#define SPM_IP_POOL_COMMON_SIZES_INITIALIZER {16, 32, 64, 128}

/* 运行时初始化/销毁接口（可选）
 * 说明：
 * - spm_ip_shm_init_runtime: 初始化进程内的加速结构（分离空闲链表、预分配池、细粒度锁）。
 *   该函数为进程本地runtime结构分配内存，并基于共享内存元数据重建free-list缓存。
 * - spm_ip_shm_teardown_runtime: 清理由 init 创建的进程内资源（释放 wrappers、锁等）。
 *
 * 这些函数为可选接口：spm_ip_create_shm / spm_ip_open_shm 的实现可以在内部调用它们，
 * 也可以留给上层调用者根据需要显式调用。它们不会改变任何持久化元数据布局。
 */
SPM_IP_API spm_ip_error_t spm_ip_shm_init_runtime(spm_ip_shm_mgr_t* shm_mgr);
SPM_IP_API spm_ip_error_t spm_ip_shm_teardown_runtime(spm_ip_shm_mgr_t* shm_mgr);

/* 共享内存生命周期管理 */
/* 创建共享内存
 * 参数：
 *   shm_mgr - 输出参数，指向创建的共享内存管理器指针
 *   name - 共享内存名称
 *   size - 共享内存大小
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_create_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name, size_t size);

/* 打开已存在的共享内存
 * 参数：
 *   shm_mgr - 输出参数，指向打开的共享内存管理器指针
 *   name - 共享内存名称
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_open_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name);

/* 删除共享内存管理器，不删除共享内存，只释放管理器资源
 * 参数：
 *   shm_mgr - 指向共享内存管理器指针的指针
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_delete_shm_mgr(spm_ip_shm_mgr_t** shm_mgr);

/* 销毁共享内存并释放管理器资源
 * 参数：
 *   shm_mgr - 指向共享内存管理器指针的指针
 *   name - 共享内存名称
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_destroy_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name);

/* 查询接口 */
/* 获取共享内存总大小
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 * 返回值：
 *   共享内存总大小，如果管理器无效则返回 0
 */
SPM_IP_API size_t spm_ip_get_shm_size(spm_ip_shm_mgr_t* shm_mgr);

/* 获取共享内存空闲大小
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 * 返回值：
 *   共享内存空闲大小，如果管理器无效则返回 0
 */
SPM_IP_API size_t spm_ip_get_shm_free_size(spm_ip_shm_mgr_t* shm_mgr);

/* 命名分配/查找接口
   注意：在 C 语言中使用 void** 作为输出地址参数（不支持 C++ 引用） */
/* 命名分配共享内存
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 分配的名称
 *   size - 分配的大小
 *   address - 输出参数，指向分配的地址
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_shm_named_allocate(spm_ip_shm_mgr_t* shm_mgr, const char* name, const size_t size, void** address);

/* 根据名称查找地址
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 查找的名称
 *   address - 输出参数，指向找到的地址
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_find_address_by_name(spm_ip_shm_mgr_t* shm_mgr, const char* name, void** address);

/* 释放命名分配的内存
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 要释放的分配名称
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_shm_named_deallocate(spm_ip_shm_mgr_t* shm_mgr, const char* name);

/* 通用分配接口 */
/* 分配共享内存
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   size - 分配的大小
 *   address - 输出参数，指向分配的地址
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_shm_allocate(spm_ip_shm_mgr_t* shm_mgr, const size_t size, void** address);

/* 释放共享内存
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   address - 要释放的地址
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_shm_deallocate(spm_ip_shm_mgr_t* shm_mgr, void* address);

/* 地址/偏移量转换接口 */
/* 根据偏移量获取地址
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   offset - 偏移量
 *   address - 输出参数，指向转换后的地址
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_get_address_from_offset(spm_ip_shm_mgr_t* shm_mgr, const spm_ip_shm_offset_t offset, void** address);

/* 根据地址获取偏移量
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   address - 地址
 *   offset - 输出参数，指向转换后的偏移量
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_get_offset_from_address(spm_ip_shm_mgr_t* shm_mgr, const void* address, spm_ip_shm_offset_t* offset);

/* 获取元数据头部大小（字节）
 * 返回位于数据区域起始位置的共享元数据头部的大小。
 * 这允许调用者正确计算可用数据区域大小和回退偏移量。
 * 返回值：
 *   元数据头部大小（字节）
 */
SPM_IP_API size_t spm_ip_get_metadata_size(void);

/* 互斥量接口 */
/* 创建命名互斥量
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 互斥量名称
 *   mutex - 输出参数，指向创建的互斥量
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_mutex_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex);
/* 销毁命名互斥量
 * 说明：
 *   - 如果互斥量为内联存储在共享内存中（创建者使用内联后端），
 *     本函数将尽力销毁其内部状态并释放该内存（调用 spm_ip_shm_deallocate）。
 *   - 如果互斥量为操作系统命名对象（注册表中 object_offset == 0），
 *     在支持的平台上会尝试关闭/解除命名对象（best-effort），并从同步注册表中移除该条目。
 *   - 调用方必须保证没有其他线程或进程仍在使用该互斥量，否则销毁可能会失败。
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_mutex_destroy(spm_ip_shm_mgr_t* shm_mgr, const char* name);

/* 查找命名互斥量
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 互斥量名称
 *   mutex - 输出参数，指向找到的互斥量
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_mutex_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex);

/* 锁定互斥量
 * 参数：
 *   mutex - 互斥量指针
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_mutex_lock(spm_ip_mutex_t* mutex);

/* 解锁互斥量
 * 参数：
 *   mutex - 互斥量指针
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_mutex_unlock(spm_ip_mutex_t* mutex);

/* 信号量接口 */
/* 创建命名信号量
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 信号量名称
 *   semaphore - 输出参数，指向创建的信号量
 *   init_val - 信号量初始值
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore, int init_val);
/* 销毁命名信号量
 * 说明：
 *   - 如果信号量为内联存储在共享内存中（spm_ip_semaphore->sem_ptr == NULL），
 *     将调用 sem_destroy 并释放共享内存。
 *   - 如果信号量为操作系统命名信号量（注册表中 object_offset == 0），
 *     在 POSIX 平台上会尝试 sem_unlink；在 Windows 上会尝试打开并关闭相应句柄（best-effort）。
 *   - 本函数会从同步注册表中移除该名称的条目（在全局锁保护下更新元数据校验和）。
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_destroy(spm_ip_shm_mgr_t* shm_mgr, const char* name);

/* 查找命名信号量
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 信号量名称
 *   semaphore - 输出参数，指向找到的信号量
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore);

/* 信号量 post 操作（增加信号量值）
 * 参数：
 *   semaphore - 信号量指针
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_semaphore_post(spm_ip_semaphore_t* semaphore);

/* 信号量 wait 操作（等待信号量值大于零）
 * 参数：
 *   semaphore - 信号量指针
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_semaphore_wait(spm_ip_semaphore_t* semaphore);

/* 信号量 try wait 操作（尝试等待信号量，不阻塞）
 * 参数：
 *   semaphore - 信号量指针
 *   success - 输出参数，指示是否成功获取信号量
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_semaphore_try_wait(spm_ip_semaphore_t* semaphore, bool* success);

/* 条件变量/事件接口 */
/* 创建命名条件变量
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 条件变量名称
 *   condition - 输出参数，指向创建的条件变量
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_condition_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition);
/* 销毁命名条件变量/事件
 * 说明：
 *   - 如果条件变量为内联存储在共享内存中，将销毁 pthread_cond/pthread_mutex（或相应平台资源）
 *     并释放该对象占用的共享内存。
 *   - 如果为操作系统命名的事件/条件（注册表中 object_offset == 0），在支持的平台上会尝试关闭/解除命名对象（best-effort）。
 *   - 调用后注册表中对应名称将被移除（或标记为无效）。
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_condition_destroy(spm_ip_shm_mgr_t* shm_mgr, const char* name);

/* 查找命名条件变量
 * 参数：
 *   shm_mgr - 共享内存管理器指针
 *   name - 条件变量名称
 *   condition - 输出参数，指向找到的条件变量
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_named_condition_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition);

/* 通知所有等待条件变量的线程
 * 参数：
 *   condition - 条件变量指针
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_condition_notify_all(spm_ip_condition_t* condition);

/* 等待条件变量
 * 参数：
 *   condition - 条件变量指针
 *   mutex - 关联的互斥量指针
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
SPM_IP_API spm_ip_error_t spm_ip_condition_wait(spm_ip_condition_t* condition, spm_ip_mutex_t* mutex);

#ifdef __cplusplus
}
#endif

#endif /* SPM_IP_SHM_H */
