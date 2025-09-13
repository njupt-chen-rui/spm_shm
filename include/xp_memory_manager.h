/**
 * @file xp_memory_manager.h
 * @brief Cross-platform shared memory manager interface
 */

#ifndef XP_MEMORY_MANAGER_H
#define XP_MEMORY_MANAGER_H

#include "xplatform_shm.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* 内存块头部 */
typedef struct xp_memory_block {
    uint32_t magic;              /* 魔数 */
    uint32_t flags;              /* 标志位 */
    uint64_t size;               /* 块大小 */
    uint64_t used;               /* 已使用大小 */
    volatile uint64_t write_pos; /* 写入位置 */
    volatile uint64_t read_pos;  /* 读取位置 */
    uint32_t ref_count;          /* 引用计数 */
    uint32_t padding;            /* 填充 */
} xp_memory_block_t;

/* 内存管理器 */
typedef struct xp_memory_manager {
    xp_shm_handle_t* shm;        /* 共享内存句柄 */
    xp_memory_block_t* blocks;   /* 内存块数组 */
    uint32_t block_count;        /* 块数量 */
    uint32_t max_blocks;         /* 最大块数量 */
    size_t initial_size;         /* 初始大小 */
    size_t max_size;             /* 最大大小 */
    double growth_factor;        /* 增长因子 */
    xp_mutex_t* mutex;           /* 互斥锁 */
} xp_memory_manager_t;

/* 内存块标志位 */
#define XP_MEM_FLAG_USED         0x01    /* 块已使用 */
#define XP_MEM_FLAG_LOCKED       0x02    /* 块已锁定 */
#define XP_MEM_FLAG_EXPANDABLE   0x04    /* 块可扩展 */

/* 创建内存管理器 */
XP_API xp_error_t xp_memory_manager_create(
    xp_memory_manager_t** manager,
    const char* name,
    size_t initial_size,
    size_t max_size,
    uint32_t flags
);

/* 销毁内存管理器 */
XP_API void xp_memory_manager_destroy(xp_memory_manager_t* manager);

/* 分配内存块 */
XP_API xp_error_t xp_memory_allocate(
    xp_memory_manager_t* manager,
    size_t size,
    void** ptr,
    uint32_t* block_id
);

/* 扩展内存块 */
XP_API xp_error_t xp_memory_expand(
    xp_memory_manager_t* manager,
    uint32_t block_id,
    size_t new_size
);

/* 释放内存块 */
XP_API xp_error_t xp_memory_free(
    xp_memory_manager_t* manager,
    uint32_t block_id
);

/* 获取内存块指针 */
XP_API xp_error_t xp_memory_get_ptr(
    xp_memory_manager_t* manager,
    uint32_t block_id,
    void** ptr,
    size_t* size
);

/* 锁定内存块 */
XP_API xp_error_t xp_memory_lock(
    xp_memory_manager_t* manager,
    uint32_t block_id
);

/* 解锁内存块 */
XP_API xp_error_t xp_memory_unlock(
    xp_memory_manager_t* manager,
    uint32_t block_id
);

/* 增加引用计数 */
XP_API xp_error_t xp_memory_add_ref(
    xp_memory_manager_t* manager,
    uint32_t block_id
);

/* 减少引用计数 */
XP_API xp_error_t xp_memory_release_ref(
    xp_memory_manager_t* manager,
    uint32_t block_id,
    uint32_t* ref_count
);

/* 获取内存统计信息 */
XP_API xp_error_t xp_memory_get_stats(
    xp_memory_manager_t* manager,
    size_t* total_size,
    size_t* used_size,
    uint32_t* block_count,
    uint32_t* free_count
);

/* 获取内存块信息 */
XP_API xp_error_t xp_memory_get_block_info(
    xp_memory_manager_t* manager,
    uint32_t block_id,
    size_t* size,
    size_t* used,
    uint32_t* ref_count,
    uint32_t* flags
);

/* 内存管理器错误码 */
#define XP_MEM_ERROR_INVALID_BLOCK    -2000  /* 无效的内存块 */
#define XP_MEM_ERROR_OUT_OF_BLOCKS     -2001  /* 内存块不足 */
#define XP_MEM_ERROR_CANNOT_EXPAND    -2002  /* 无法扩展内存块 */
#define XP_MEM_ERROR_BLOCK_LOCKED     -2003  /* 内存块已锁定 */
#define XP_MEM_ERROR_BLOCK_IN_USE     -2004  /* 内存块正在使用 */
#define XP_MEM_ERROR_SIZE_EXCEEDED    -2005  /* 大小超出限制 */
#define XP_MEM_ERROR_ALREADY_EXISTS   -2006  /* 内存块已存在 */

#endif /* XP_MEMORY_MANAGER_H */