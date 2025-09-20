/**
 * @file spm_xp_memory_manager.h
 * @brief Cross-platform shared memory manager interface
 */

#ifndef SPM_XP_MEMORY_MANAGER_H
#define SPM_XP_MEMORY_MANAGER_H

#include "spm_xp_shm.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* 内存块头部 */
typedef struct spm_xp_memory_block {
    uint32_t magic;              /* 魔数 */
    uint32_t flags;              /* 标志位 */
    uint64_t size;               /* 块大小 */
    uint64_t used;               /* 已使用大小 */
    volatile uint64_t write_pos; /* 写入位置 */
    volatile uint64_t read_pos;  /* 读取位置 */
    uint32_t ref_count;          /* 引用计数 */
    uint64_t data_offset;        /* 偏移：数据区相对于 shared-memory 基址的偏移 */
    uint32_t padding;            /* 填充（保持对齐） */
} spm_xp_memory_block_t;

/* 内存管理器 */
typedef struct spm_xp_memory_manager {
    spm_xp_shm_handle_t* shm;        /* 共享内存句柄 */
    spm_xp_memory_block_t* blocks;   /* 内存块数组 */
    uint32_t block_count;        /* 块数量 */
    uint32_t max_blocks;         /* 最大块数量 */
    size_t initial_size;         /* 初始大小 */
    size_t max_size;             /* 最大大小 */
    double growth_factor;        /* 增长因子 */
    spm_xp_mutex_t* mutex;           /* 互斥锁 */
} spm_xp_memory_manager_t;

/* 内存块标志位 */
#define SPM_XP_MEM_FLAG_USED         0x01    /* 块已使用 */
#define SPM_XP_MEM_FLAG_LOCKED       0x02    /* 块已锁定 */
#define SPM_XP_MEM_FLAG_EXPANDABLE   0x04    /* 块可扩展 */

/* 创建内存管理器 */
SPM_XP_API spm_xp_error_t spm_xp_memory_manager_create(
    spm_xp_memory_manager_t** manager,
    const char* name,
    size_t initial_size,
    size_t max_size,
    uint32_t flags
);

/* 销毁内存管理器 */
SPM_XP_API void spm_xp_memory_manager_destroy(spm_xp_memory_manager_t* manager);

/* 分配内存块 */
SPM_XP_API spm_xp_error_t spm_xp_memory_allocate(
    spm_xp_memory_manager_t* manager,
    size_t size,
    void** ptr,
    uint32_t* block_id
);

/* 扩展内存块 */
SPM_XP_API spm_xp_error_t spm_xp_memory_expand(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    size_t new_size
);

/* 释放内存块 */
SPM_XP_API spm_xp_error_t spm_xp_memory_free(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id
);

/* 获取内存块指针 */
SPM_XP_API spm_xp_error_t spm_xp_memory_get_ptr(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    void** ptr,
    size_t* size
);

/* 锁定内存块 */
SPM_XP_API spm_xp_error_t spm_xp_memory_lock(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id
);

/* 解锁内存块 */
SPM_XP_API spm_xp_error_t spm_xp_memory_unlock(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id
);

/* 增加引用计数 */
SPM_XP_API spm_xp_error_t spm_xp_memory_add_ref(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id
);

/* 减少引用计数 */
SPM_XP_API spm_xp_error_t spm_xp_memory_release_ref(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    uint32_t* ref_count
);

/* 获取内存统计信息 */
SPM_XP_API spm_xp_error_t spm_xp_memory_get_stats(
    spm_xp_memory_manager_t* manager,
    size_t* total_size,
    size_t* used_size,
    uint32_t* block_count,
    uint32_t* free_count
);

/* 获取内存块信息 */
SPM_XP_API spm_xp_error_t spm_xp_memory_get_block_info(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    size_t* size,
    size_t* used,
    uint32_t* ref_count,
    uint32_t* flags
);

/* 内存管理器错误码 */
#define SPM_XP_MEM_ERROR_INVALID_BLOCK    -2000  /* 无效的内存块 */
#define SPM_XP_MEM_ERROR_OUT_OF_BLOCKS     -2001  /* 内存块不足 */
#define SPM_XP_MEM_ERROR_CANNOT_EXPAND    -2002  /* 无法扩展内存块 */
#define SPM_XP_MEM_ERROR_BLOCK_LOCKED     -2003  /* 内存块已锁定 */
#define SPM_XP_MEM_ERROR_BLOCK_IN_USE     -2004  /* 内存块正在使用 */
#define SPM_XP_MEM_ERROR_SIZE_EXCEEDED    -2005  /* 大小超出限制 */
#define SPM_XP_MEM_ERROR_ALREADY_EXISTS   -2006  /* 内存块已存在 */

#endif /* SPM_XP_MEMORY_MANAGER_H */