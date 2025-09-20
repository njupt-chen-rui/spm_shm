/**
 * @file spm_xp_memory_manager.c
 * @brief Cross-platform shared memory manager implementation
 */

#include "spm_xp_memory_manager.h"
#include "spm_xp_serialization.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>

/* 定义超时常量 */
#define SPM_XP_TIMEOUT_INFINITE  0xFFFFFFFF

/* 内存块魔数 */
#define SPM_XP_MEM_MAGIC  0x4D454D00  /* "MEM\0" */

/* 内存块头部大小 */
#define SPM_XP_MEM_BLOCK_HEADER_SIZE  (sizeof(spm_xp_memory_block_t))

/* 初始内存块数量 */
#define SPM_XP_MEM_INITIAL_BLOCKS  4

/* 最大内存块数量 */
#define SPM_XP_MEM_MAX_BLOCKS  64

/* 默认增长因子 */
#define SPM_XP_MEM_DEFAULT_GROWTH_FACTOR  2.0

/* 内存管理器头部 */
typedef struct spm_xp_memory_manager_header {
    uint32_t magic;               /* 魔数 */
    uint32_t version;             /* 版本号 */
    uint32_t flags;               /* 标志位 */
    uint32_t block_count;         /* 内存块数量 */
    uint32_t max_blocks;          /* 最大内存块数量 */
    size_t total_size;            /* 总大小 */
    size_t used_size;             /* 已使用大小 */
    size_t initial_size;          /* 初始大小 */
    size_t max_size;              /* 最大大小 */
    double growth_factor;         /* 增长因子 */
    uint64_t last_expand_time;    /* 最后扩展时间 */
    uint32_t expand_count;        /* 扩展次数 */
    uint32_t alloc_count;         /* 分配次数 */
    uint32_t free_count;          /* 释放次数 */
} spm_xp_memory_manager_header_t;

/* 工具函数：验证内存块 */
static bool validate_memory_block(spm_xp_memory_manager_t* manager, uint32_t block_id) {
    /* 检查管理器指针是否有效 */
    if (!manager) {
        return false;
    }
    
    /* 转换为内部块ID */
    if (block_id == 0) {
        return false;
    }
    uint32_t internal_id = block_id - 1;
    
    /* 检查内部块ID是否在有效范围内 */
    if (internal_id >= manager->max_blocks) {
        return false;
    }
    
    /* 检查内部块ID是否已分配 */
    if (internal_id >= manager->block_count) {
        return false;
    }
    
    /* 检查blocks指针是否有效 */
    if (!manager->blocks) {
        return false;
    }
    
    /* 获取内存块指针 */
    spm_xp_memory_block_t* block = &manager->blocks[internal_id];
    
    /* 检查魔数是否正确 */
    if (block->magic != SPM_XP_MEM_MAGIC) {
        return false;
    }
    
    /* 检查块是否被使用 */
    if (!(block->flags & SPM_XP_MEM_FLAG_USED)) {
        return false;
    }
    
    /* 检查块大小是否有效 */
    if (block->size == 0) {
        return false;
    }
    
    /* 检查已使用大小是否不超过块大小 */
    if (block->used > block->size) {
        return false;
    }
    
    /* 检查读写位置是否有效 */
    if (block->write_pos > block->size || block->read_pos > block->size) {
        return false;
    }
    
    /* 检查引用计数是否在合理范围内 */
    if (block->ref_count > 0xFFFF) {  /* 设置一个合理的上限 */
        return false;
    }
    
    /* 检查标志位是否有效 */
    if (block->flags & ~(SPM_XP_MEM_FLAG_USED | SPM_XP_MEM_FLAG_LOCKED | SPM_XP_MEM_FLAG_EXPANDABLE)) {
        return false;
    }
    
    return true;
}

/* 工具函数：查找空闲内存块 */
static spm_xp_error_t find_free_block(spm_xp_memory_manager_t* manager, size_t size, uint32_t* block_id) {
    if (!manager || !block_id) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 首先尝试查找足够大的空闲块 */
    for (uint32_t i = 0; i < manager->block_count; i++) {
        spm_xp_memory_block_t* block = &manager->blocks[i];
        
        if ((block->flags & SPM_XP_MEM_FLAG_USED) == 0 &&
            block->size >= size) {
            *block_id = i;
            return SPM_XP_SUCCESS;
        }
    }
    
    /* 如果没有找到，创建新的内存块 */
    if (manager->block_count < manager->max_blocks) {
        /* 检查是否超过最大大小限制 */
        if (size > manager->max_size / 4) {  /* 限制单个块不超过最大大小的25% */
            return SPM_XP_MEM_ERROR_SIZE_EXCEEDED;
        }
        
        uint32_t new_block_id = manager->block_count;
        
        /* 检查blocks指针是否有效 */
        if (!manager->blocks) {
            return SPM_XP_ERROR_NOT_INITIALIZED;
        }
        
        spm_xp_memory_block_t* new_block = &manager->blocks[new_block_id];
        
        /* 初始化新块 */
        new_block->magic = SPM_XP_MEM_MAGIC;
        new_block->flags = 0;
        new_block->size = size;
        new_block->used = 0;
        new_block->write_pos = 0;
        new_block->read_pos = 0;
        new_block->ref_count = 0;
        new_block->padding = 0;
        
        /* 更新块计数 */
        manager->block_count++;
        
        /* 更新共享内存头部 */
        size_t shm_size = 0;
        uint8_t* shm_ptr = (uint8_t*)spm_xp_shm_get_ptr(manager->shm, &shm_size);
        if (shm_ptr) {
            spm_xp_memory_manager_header_t* header = (spm_xp_memory_manager_header_t*)shm_ptr;
            header->block_count = manager->block_count;
        }
        
        *block_id = new_block_id;
        return SPM_XP_SUCCESS;
    }
    
    return SPM_XP_MEM_ERROR_OUT_OF_BLOCKS;
}

/* 创建内存管理器 */
spm_xp_error_t spm_xp_memory_manager_create(
    spm_xp_memory_manager_t** manager,
    const char* name,
    size_t initial_size,
    size_t max_size,
    uint32_t flags
) {
    if (!manager || !name || initial_size == 0 || max_size < initial_size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 计算所需的初始共享内存大小，确保足够容纳管理器头部和所有可能的内存块 */
    size_t required_shm_size = sizeof(spm_xp_memory_manager_header_t) +
                              (SPM_XP_MEM_MAX_BLOCKS * sizeof(spm_xp_memory_block_t));
    
    /* 确保初始大小至少满足最小需求 */
    if (initial_size < required_shm_size) {
        initial_size = required_shm_size;
    }
    
    /* 确保最大大小至少满足最小需求 */
    if (max_size < required_shm_size) {
        max_size = required_shm_size;
    }
    
    spm_xp_memory_manager_t* mgr = calloc(1, sizeof(spm_xp_memory_manager_t));
    if (!mgr) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 创建共享内存 */
    spm_xp_error_t err = spm_xp_shm_create(&mgr->shm, name, initial_size, SPM_XP_FLAG_CREATE_NEW);
    if (err != SPM_XP_SUCCESS) {
        free(mgr);
        return err;
    }
    
    /* 获取共享内存指针 */
    size_t shm_size = 0;
    void* shm_ptr = spm_xp_shm_get_ptr(mgr->shm, &shm_size);
    if (!shm_ptr) {
        spm_xp_shm_close(mgr->shm);
        free(mgr);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* 验证共享内存大小是否足够 */
    if (shm_size < required_shm_size) {
        spm_xp_shm_close(mgr->shm);
        free(mgr);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 初始化管理器头部 */
    spm_xp_memory_manager_header_t* header = (spm_xp_memory_manager_header_t*)shm_ptr;
    header->magic = 0x4D4D4700;  /* "MMG\0" */
    header->version = 1;
    header->flags = flags;
    header->block_count = 0;
    header->max_blocks = SPM_XP_MEM_MAX_BLOCKS;
    header->total_size = shm_size;  /* 使用实际共享内存大小 */
    header->used_size = 0;  /* 初始已使用大小为0，不计算头部大小 */
    header->initial_size = initial_size;
    header->max_size = max_size;
    header->growth_factor = SPM_XP_MEM_DEFAULT_GROWTH_FACTOR;
    header->last_expand_time = 0;
    header->expand_count = 0;
    header->alloc_count = 0;
    header->free_count = 0;
    
    /* 初始化管理器 */
    mgr->blocks = (spm_xp_memory_block_t*)((uint8_t*)shm_ptr + sizeof(spm_xp_memory_manager_header_t));
    mgr->block_count = 0;
    mgr->max_blocks = SPM_XP_MEM_MAX_BLOCKS;
    mgr->initial_size = initial_size;
    mgr->max_size = max_size;
    mgr->growth_factor = SPM_XP_MEM_DEFAULT_GROWTH_FACTOR;
    
    /* 初始化所有可能的内存块 */
    memset(mgr->blocks, 0, SPM_XP_MEM_MAX_BLOCKS * sizeof(spm_xp_memory_block_t));
    
    /* blocks指针已通过memset初始化，无需额外验证 */
    
    /* 创建互斥锁 */
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "%s_mgr_mutex", name);
    err = spm_xp_mutex_create(&mgr->mutex, mutex_name, true);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_shm_close(mgr->shm);
        free(mgr);
        return err;
    }
    
    *manager = mgr;
    return SPM_XP_SUCCESS;
}

/* 销毁内存管理器 */
void spm_xp_memory_manager_destroy(spm_xp_memory_manager_t* manager) {
    if (manager) {
        if (manager->mutex) {
            spm_xp_mutex_destroy(manager->mutex);
        }
        if (manager->shm) {
            spm_xp_shm_close(manager->shm);
        }
        free(manager);
    }
}

/* 分配内存块
 * 新实现：将块的 data 区放入 memory-manager 的 shared-memory data 区（位于 mgr->shm 的 data area 内，
 * memory manager header 和 blocks 数组在该 data area 的起始处）。不再使用 malloc。
 */
spm_xp_error_t spm_xp_memory_allocate(
    spm_xp_memory_manager_t* manager,
    size_t size,
    void** ptr,
    uint32_t* block_id
) {
    if (!manager || !ptr || !block_id || size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }

    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }

    /* 查找或创建空闲块 */
    uint32_t internal_id;
    err = find_free_block(manager, size, &internal_id);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_mutex_unlock(manager->mutex);
        return err;
    }

    /* 获取内存块并标记为已使用 */
    spm_xp_memory_block_t* block = &manager->blocks[internal_id];

    /* 确保所有字段都正确初始化 */
    if (block->magic != SPM_XP_MEM_MAGIC) {
        block->magic = SPM_XP_MEM_MAGIC;
    }
    block->flags |= SPM_XP_MEM_FLAG_USED;
    block->used = 0;
    block->write_pos = 0;
    block->read_pos = 0;
    block->ref_count = 0;
    block->padding = 0;
    block->size = size;

    /* 获取 memory-manager 在 shared-memory data area 的指针（注意：spm_xp_shm_get_ptr 返回的是 data_area） */
    size_t shm_size = 0;
    uint8_t* shm_ptr = (uint8_t*)spm_xp_shm_get_ptr(manager->shm, &shm_size);
    if (!shm_ptr) {
        /* 无法获取 shared memory 指针 */
        /* 回退：标记块为未使用并返回错误 */
        block->flags &= ~SPM_XP_MEM_FLAG_USED;
        spm_xp_mutex_unlock(manager->mutex);
        return SPM_XP_ERROR_PLATFORM;
    }

    /* memory-manager header 位于 shm_ptr 开头 */
    spm_xp_memory_manager_header_t* header = (spm_xp_memory_manager_header_t*)shm_ptr;

    /* 计算 blocks 数组后面的数据区基址（相对于 shm_ptr） */
    size_t blocks_array_size = SPM_XP_MEM_MAX_BLOCKS * sizeof(spm_xp_memory_block_t);
    uint8_t* data_area_base = shm_ptr + sizeof(spm_xp_memory_manager_header_t) + blocks_array_size;

    /* 可用数据区大小（相对于 data_area_base） */
    size_t data_area_capacity = 0;
    if (shm_size > (sizeof(spm_xp_memory_manager_header_t) + blocks_array_size)) {
        data_area_capacity = shm_size - (sizeof(spm_xp_memory_manager_header_t) + blocks_array_size);
    } else {
        data_area_capacity = 0;
    }

    /* 检查是否有足够空间放入该块 */
    if (header->used_size + size > data_area_capacity) {
        /* 不足：撤销分配标记并返回错误 */
        block->flags &= ~SPM_XP_MEM_FLAG_USED;
        spm_xp_mutex_unlock(manager->mutex);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }

    /* 分配：在 data area 上顺序划分 */
    uint64_t alloc_offset = (uint64_t)header->used_size; /* 相对于 data_area_base 的偏移 */
    block->data_offset = alloc_offset;
    void* data_ptr = (void*)(data_area_base + alloc_offset);

    /* 清零初始化 */
    memset(data_ptr, 0, size);

    /* 更新 header 使用统计 */
    header->used_size += size;
    header->alloc_count++;

    /* 返回结果 */
    *ptr = data_ptr;
    *block_id = internal_id + 1; /* 1-based */

    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);

    return SPM_XP_SUCCESS;
}

/* 扩展内存块 */
spm_xp_error_t spm_xp_memory_expand(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    size_t new_size
) {
    if (!manager || new_size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 转换为内部块ID */
    if (block_id == 0) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    uint32_t internal_id = block_id - 1;
    
    /* 验证块ID */
    if (internal_id >= manager->block_count) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    spm_xp_memory_block_t* block = &manager->blocks[internal_id];
    
    /* 检查块是否已锁定 */
    if (block->flags & SPM_XP_MEM_FLAG_LOCKED) {
        spm_xp_mutex_unlock(manager->mutex);
        return SPM_XP_MEM_ERROR_BLOCK_LOCKED;
    }
    
    /* 计算需要增加的大小 */
    size_t current_size = block->size;
    if (new_size <= current_size) {
        /* 新大小不大于当前大小，不需要扩展 */
        spm_xp_mutex_unlock(manager->mutex);
        return SPM_XP_SUCCESS;
    }
    
    /* 检查是否超过最大大小 */
    if (new_size > manager->max_size / 4) {
        spm_xp_mutex_unlock(manager->mutex);
        return SPM_XP_MEM_ERROR_CANNOT_EXPAND;
    }
    
    /* 直接更新块大小（简化实现） */
    size_t additional_size = new_size - current_size;
    block->size = new_size;
    /* 保持已使用大小不变，因为扩展后实际使用的数据量没有改变 */
    /* block->used 保持不变 */
    
    /* 更新统计信息 */
    size_t shm_size = 0;
    uint8_t* shm_ptr = (uint8_t*)spm_xp_shm_get_ptr(manager->shm, &shm_size);
    if (shm_ptr) {
        spm_xp_memory_manager_header_t* header = (spm_xp_memory_manager_header_t*)shm_ptr;
        if (header && header->magic == 0x4D4D4700) {  /* "MMG\0" */
            /* 注意：used_size 不在这里增加，因为 block->used 保持不变，
             * 实际使用的大小将在数据写入时通过其他函数更新 */
            header->expand_count++;
        }
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 释放内存块 */
spm_xp_error_t spm_xp_memory_free(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id
) {
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }

    /* 转换为内部块ID */
    if (block_id == 0) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    uint32_t internal_id = block_id - 1;

    /* 验证块ID */
    if (internal_id >= manager->block_count) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }

    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }

    spm_xp_memory_block_t* block = &manager->blocks[internal_id];

    /* 检查块是否已锁定 */
    if (block->flags & SPM_XP_MEM_FLAG_LOCKED) {
        spm_xp_mutex_unlock(manager->mutex);
        return SPM_XP_MEM_ERROR_BLOCK_LOCKED;
    }

    /* 标记块为未使用并清理元数据 */
    block->flags &= ~SPM_XP_MEM_FLAG_USED;
    size_t freed_size = (size_t)block->size;  /* 释放分配的整个块 */
    block->used = 0;
    block->write_pos = 0;
    block->read_pos = 0;
    block->ref_count = 0;
    block->data_offset = 0;
    block->size = 0;
    block->magic = 0;

    /* 更新统计信息 */
    size_t shm_size = 0;
    uint8_t* shm_ptr = (uint8_t*)spm_xp_shm_get_ptr(manager->shm, &shm_size);
    if (shm_ptr) {
        spm_xp_memory_manager_header_t* header = (spm_xp_memory_manager_header_t*)shm_ptr;
        if (header && header->magic == 0x4D4D4700) {  /* "MMG\0" */
            /* 检查used_size是否会下溢 */
            if (header->used_size >= freed_size) {
                header->used_size -= freed_size;
            } else {
                header->used_size = 0;
            }
            header->free_count++;
        }
    }

    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);

    return SPM_XP_SUCCESS;
}

/* 获取内存块指针
 * 新实现：返回共享内存内的数据指针（data area 位于 spm_xp_shm 的 data_area 开始处，
 * memory-manager 内部 header + blocks 位于 data_area 的起始处，因此真实数据位于其后）
 */
spm_xp_error_t spm_xp_memory_get_ptr(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    void** ptr,
    size_t* size
) {
    if (!manager || !ptr) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }

    /* 转换为内部块ID */
    if (block_id == 0) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    uint32_t internal_id = block_id - 1;

    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }

    /* 获取 shared memory data area pointer（shm_ptr 指向 memory-manager header） */
    size_t shm_size = 0;
    uint8_t* shm_ptr = (uint8_t*)spm_xp_shm_get_ptr(manager->shm, &shm_size);
    if (!shm_ptr) {
        return SPM_XP_ERROR_PLATFORM;
    }

    /* data area base 在 memory-manager header 和 blocks 数组之后（相对于 shm_ptr） */
    size_t blocks_array_size = SPM_XP_MEM_MAX_BLOCKS * sizeof(spm_xp_memory_block_t);
    uint8_t* data_area_base = shm_ptr + sizeof(spm_xp_memory_manager_header_t) + blocks_array_size;

    spm_xp_memory_block_t* block = &manager->blocks[internal_id];

    /* 计算指针并返回 */
    *ptr = (void*)(data_area_base + block->data_offset);
    if (size) {
        *size = (size_t)block->size;
    }

    return SPM_XP_SUCCESS;
}

/* 锁定内存块 */
spm_xp_error_t spm_xp_memory_lock(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id
) {
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 转换为内部块ID */
    if (block_id == 0) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    uint32_t internal_id = block_id - 1;
    
    /* 验证块ID */
    if (internal_id >= manager->block_count) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 标记块为已锁定 */
    manager->blocks[internal_id].flags |= SPM_XP_MEM_FLAG_LOCKED;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 解锁内存块 */
spm_xp_error_t spm_xp_memory_unlock(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id
) {
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 转换为内部块ID */
    if (block_id == 0) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    uint32_t internal_id = block_id - 1;
    
    /* 验证块ID */
    if (internal_id >= manager->block_count) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 标记块为未锁定 */
    manager->blocks[internal_id].flags &= ~SPM_XP_MEM_FLAG_LOCKED;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 增加引用计数 */
spm_xp_error_t spm_xp_memory_add_ref(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id
) {
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 转换为内部块ID */
    if (block_id == 0) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    uint32_t internal_id = block_id - 1;
    
    /* 验证块ID */
    if (internal_id >= manager->block_count) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 增加引用计数 */
    manager->blocks[internal_id].ref_count++;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 减少引用计数 */
spm_xp_error_t spm_xp_memory_release_ref(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    uint32_t* ref_count
) {
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 转换为内部块ID */
    if (block_id == 0) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    uint32_t internal_id = block_id - 1;
    
    /* 验证块ID */
    if (internal_id >= manager->block_count) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 减少引用计数 */
    if (manager->blocks[internal_id].ref_count > 0) {
        manager->blocks[internal_id].ref_count--;
    }
    
    /* 返回引用计数 */
    if (ref_count) {
        *ref_count = manager->blocks[internal_id].ref_count;
    }

    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 获取内存统计信息 */
spm_xp_error_t spm_xp_memory_get_stats(
    spm_xp_memory_manager_t* manager,
    size_t* total_size,
    size_t* used_size,
    uint32_t* block_count,
    uint32_t* free_count
) {
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取共享内存指针 */
    size_t shm_size = 0;
    uint8_t* shm_ptr = (uint8_t*)spm_xp_shm_get_ptr(manager->shm, &shm_size);
    if (!shm_ptr) {
        spm_xp_mutex_unlock(manager->mutex);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* 获取头部信息 */
    spm_xp_memory_manager_header_t* header = (spm_xp_memory_manager_header_t*)shm_ptr;
    
    /* 返回统计信息 */
    if (total_size) {
        *total_size = header->total_size;
    }
    
    if (used_size) {
        *used_size = header->used_size;
    }
    
    if (block_count) {
        /* 计算实际被使用的块数 */
        uint32_t used_blocks = 0;
        for (uint32_t i = 0; i < manager->block_count; i++) {
            /* 检查索引是否有效 */
            if (i >= manager->max_blocks) {
                spm_xp_mutex_unlock(manager->mutex);
                return SPM_XP_ERROR_CORRUPTED;
            }
            if (manager->blocks[i].flags & SPM_XP_MEM_FLAG_USED) {
                used_blocks++;
            }
        }
        *block_count = used_blocks;
    }
    
    if (free_count) {
        uint32_t free = 0;
        for (uint32_t i = 0; i < manager->block_count; i++) {
            /* 检查索引是否有效 */
            if (i >= manager->max_blocks) {
                spm_xp_mutex_unlock(manager->mutex);
                return SPM_XP_ERROR_CORRUPTED;
            }
            if ((manager->blocks[i].flags & SPM_XP_MEM_FLAG_USED) == 0) {
                free++;
            }
        }
        *free_count = free;
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 获取内存块信息 */
spm_xp_error_t spm_xp_memory_get_block_info(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    size_t* size,
    size_t* used,
    uint32_t* ref_count,
    uint32_t* flags
) {
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 转换为内部块ID */
    if (block_id == 0) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    uint32_t internal_id = block_id - 1;
    
    /* 验证块ID */
    if (internal_id >= manager->block_count) {
        return SPM_XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    spm_xp_memory_block_t* block = &manager->blocks[internal_id];
    
    /* 返回块信息 */
    if (size) {
        *size = block->size;
    }
    
    if (used) {
        *used = block->used;
    }
    
    if (ref_count) {
        *ref_count = block->ref_count;
    }
    
    if (flags) {
        *flags = block->flags;
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(manager->mutex);
    
    return SPM_XP_SUCCESS;
}
