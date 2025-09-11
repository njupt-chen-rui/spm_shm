/**
 * @file xp_memory_manager.c
 * @brief Cross-platform shared memory manager implementation
 */

#include "xp_memory_manager.h"
#include "xp_serialization.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>

/* 定义超时常量 */
#define XP_TIMEOUT_INFINITE  0xFFFFFFFF

/* 内存块魔数 */
#define XP_MEM_MAGIC  0x4D454D00  /* "MEM\0" */

/* 内存块头部大小 */
#define XP_MEM_BLOCK_HEADER_SIZE  (sizeof(xp_memory_block_t))

/* 初始内存块数量 */
#define XP_MEM_INITIAL_BLOCKS  4

/* 最大内存块数量 */
#define XP_MEM_MAX_BLOCKS  64

/* 默认增长因子 */
#define XP_MEM_DEFAULT_GROWTH_FACTOR  2.0

/* 内存管理器头部 */
typedef struct xp_memory_manager_header {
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
} xp_memory_manager_header_t;

/* 工具函数：计算下一个2的幂次方 */
static size_t next_power_of_two(size_t size) {
    if (size == 0) {
        return 1;
    }
    
    size_t power = 1;
    while (power < size) {
        power <<= 1;
    }
    
    return power;
}

/* 工具函数：验证内存块 */
static bool validate_memory_block(xp_memory_manager_t* manager, uint32_t block_id) {
    if (!manager || block_id >= manager->block_count) {
        return false;
    }
    
    xp_memory_block_t* block = &manager->blocks[block_id];
    return block->magic == XP_MEM_MAGIC;
}

/* 工具函数：查找空闲内存块 */
static xp_error_t find_free_block(xp_memory_manager_t* manager, size_t size, uint32_t* block_id) {
    if (!manager || !block_id) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 首先尝试查找足够大的空闲块 */
    for (uint32_t i = 0; i < manager->block_count; i++) {
        xp_memory_block_t* block = &manager->blocks[i];
        
        if ((block->flags & XP_MEM_FLAG_USED) == 0 && 
            block->size >= size) {
            *block_id = i;
            return XP_SUCCESS;
        }
    }
    
    /* 如果没有找到，尝试扩展共享内存 */
    if (manager->block_count < manager->max_blocks) {
        /* 计算新的大小 */
        size_t current_total_size = 0;
        xp_shm_get_size(manager->shm, &current_total_size);
        
        size_t new_total_size = (size_t)(current_total_size * manager->growth_factor);
        size_t required_size = current_total_size + size + XP_MEM_BLOCK_HEADER_SIZE;
        
        if (new_total_size < required_size) {
            new_total_size = next_power_of_two(required_size);
        }
        
        if (new_total_size > manager->max_size) {
            return XP_MEM_ERROR_SIZE_EXCEEDED;
        }
        
        /* 扩展共享内存 */
        xp_error_t err = xp_shm_expand(manager->shm, new_total_size);
        if (err != XP_SUCCESS) {
            return err;
        }
        
        /* 更新管理器头部 */
        xp_memory_manager_header_t* header = (xp_memory_manager_header_t*)xp_shm_get_ptr(manager->shm, NULL);
        if (header) {
            header->total_size = new_total_size;
            header->last_expand_time = xp_get_timestamp_us();
            header->expand_count++;
        }
        
        /* 添加新的内存块 */
        uint32_t new_block_id = manager->block_count;
        xp_memory_block_t* new_block = &manager->blocks[new_block_id];
        
        /* 计算新块的位置 */
        size_t offset = 0;
        for (uint32_t i = 0; i < new_block_id; i++) {
            offset += manager->blocks[i].size;
        }
        
        /* 初始化新块 */
        new_block->magic = XP_MEM_MAGIC;
        new_block->flags = 0;
        new_block->size = size + XP_MEM_BLOCK_HEADER_SIZE;
        new_block->used = 0;
        new_block->write_pos = 0;
        new_block->read_pos = 0;
        new_block->ref_count = 0;
        new_block->padding = 0;
        
        /* 更新块计数 */
        manager->block_count++;
        
        /* 更新头部 */
        if (header) {
            header->block_count = manager->block_count;
        }
        
        *block_id = new_block_id;
        return XP_SUCCESS;
    }
    
    return XP_MEM_ERROR_OUT_OF_BLOCKS;
}

/* 创建内存管理器 */
xp_error_t xp_memory_manager_create(
    xp_memory_manager_t** manager,
    const char* name,
    size_t initial_size,
    size_t max_size,
    uint32_t flags
) {
    if (!manager || !name || initial_size == 0 || max_size < initial_size) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    xp_memory_manager_t* mgr = calloc(1, sizeof(xp_memory_manager_t));
    if (!mgr) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 创建共享内存 */
    xp_error_t err = xp_shm_create(&mgr->shm, name, initial_size, XP_FLAG_CREATE_NEW);
    if (err != XP_SUCCESS) {
        free(mgr);
        return err;
    }
    
    /* 获取共享内存指针 */
    void* shm_ptr = xp_shm_get_ptr(mgr->shm, NULL);
    if (!shm_ptr) {
        xp_shm_close(mgr->shm);
        free(mgr);
        return XP_ERROR_PLATFORM;
    }
    
    /* 初始化管理器头部 */
    xp_memory_manager_header_t* header = (xp_memory_manager_header_t*)shm_ptr;
    header->magic = 0x4D4D4700;  /* "MMG\0" */
    header->version = 1;
    header->flags = flags;
    header->block_count = 0;
    header->max_blocks = XP_MEM_MAX_BLOCKS;
    header->total_size = initial_size;
    header->used_size = sizeof(xp_memory_manager_header_t);
    header->initial_size = initial_size;
    header->max_size = max_size;
    header->growth_factor = XP_MEM_DEFAULT_GROWTH_FACTOR;
    header->last_expand_time = 0;
    header->expand_count = 0;
    header->alloc_count = 0;
    header->free_count = 0;
    
    /* 初始化管理器 */
    mgr->blocks = (xp_memory_block_t*)((uint8_t*)shm_ptr + sizeof(xp_memory_manager_header_t));
    mgr->block_count = 0;
    mgr->max_blocks = XP_MEM_MAX_BLOCKS;
    mgr->initial_size = initial_size;
    mgr->max_size = max_size;
    mgr->growth_factor = XP_MEM_DEFAULT_GROWTH_FACTOR;
    
    /* 创建互斥锁 */
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "%s_mutex", name);
    err = xp_mutex_create(&mgr->mutex, mutex_name, true);
    if (err != XP_SUCCESS) {
        xp_shm_close(mgr->shm);
        free(mgr);
        return err;
    }
    
    *manager = mgr;
    return XP_SUCCESS;
}

/* 销毁内存管理器 */
void xp_memory_manager_destroy(xp_memory_manager_t* manager) {
    if (manager) {
        if (manager->mutex) {
            xp_mutex_destroy(manager->mutex);
        }
        if (manager->shm) {
            xp_shm_close(manager->shm);
        }
        free(manager);
    }
}

/* 分配内存块 */
xp_error_t xp_memory_allocate(
    xp_memory_manager_t* manager,
    size_t size,
    void** ptr,
    uint32_t* block_id
) {
    if (!manager || !ptr || !block_id || size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 查找空闲块 */
    uint32_t id;
    err = find_free_block(manager, size, &id);
    if (err != XP_SUCCESS) {
        xp_mutex_unlock(manager->mutex);
        return err;
    }
    
    /* 标记块为已使用 */
    xp_memory_block_t* block = &manager->blocks[id];
    block->flags |= XP_MEM_FLAG_USED;
    block->used = size;
    block->write_pos = 0;
    block->read_pos = 0;
    block->ref_count = 1;
    
    /* 计算块数据指针 */
    uint8_t* shm_ptr = (uint8_t*)xp_shm_get_ptr(manager->shm, NULL);
    if (!shm_ptr) {
        xp_mutex_unlock(manager->mutex);
        return XP_ERROR_PLATFORM;
    }
    
    /* 计算块数据偏移 */
    size_t offset = sizeof(xp_memory_manager_header_t);
    for (uint32_t i = 0; i < id; i++) {
        offset += manager->blocks[i].size;
    }
    offset += XP_MEM_BLOCK_HEADER_SIZE;
    
    *ptr = shm_ptr + offset;
    *block_id = id;
    
    /* 更新统计信息 */
    xp_memory_manager_header_t* header = (xp_memory_manager_header_t*)shm_ptr;
    header->used_size += size;
    header->alloc_count++;
    
    /* 释放互斥锁 */
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}

/* 扩展内存块 */
xp_error_t xp_memory_expand(
    xp_memory_manager_t* manager,
    uint32_t block_id,
    size_t new_size
) {
    if (!manager || new_size == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    xp_memory_block_t* block = &manager->blocks[block_id];
    
    /* 检查块是否可扩展 */
    if ((block->flags & XP_MEM_FLAG_EXPANDABLE) == 0) {
        xp_mutex_unlock(manager->mutex);
        return XP_MEM_ERROR_CANNOT_EXPAND;
    }
    
    /* 检查块是否已锁定 */
    if (block->flags & XP_MEM_FLAG_LOCKED) {
        xp_mutex_unlock(manager->mutex);
        return XP_MEM_ERROR_BLOCK_LOCKED;
    }
    
    /* 计算需要增加的大小 */
    size_t current_size = block->size;
    size_t additional_size = new_size - current_size;
    
    if (additional_size <= 0) {
        /* 新大小不大于当前大小，不需要扩展 */
        xp_mutex_unlock(manager->mutex);
        return XP_SUCCESS;
    }
    
    /* 检查是否是最后一个块 */
    if (block_id != manager->block_count - 1) {
        /* 不是最后一个块，不能扩展 */
        xp_mutex_unlock(manager->mutex);
        return XP_MEM_ERROR_CANNOT_EXPAND;
    }
    
    /* 计算新的总大小 */
    size_t current_total_size = 0;
    err = xp_shm_get_size(manager->shm, &current_total_size);
    if (err != XP_SUCCESS) {
        xp_mutex_unlock(manager->mutex);
        return err;
    }
    
    size_t new_total_size = current_total_size + additional_size;
    
    /* 检查是否超过最大大小 */
    if (new_total_size > manager->max_size) {
        xp_mutex_unlock(manager->mutex);
        return XP_MEM_ERROR_SIZE_EXCEEDED;
    }
    
    /* 扩展共享内存 */
    err = xp_shm_expand(manager->shm, new_total_size);
    if (err != XP_SUCCESS) {
        xp_mutex_unlock(manager->mutex);
        return err;
    }
    
    /* 更新块大小 */
    block->size = new_size;
    
    /* 更新统计信息 */
    uint8_t* shm_ptr = (uint8_t*)xp_shm_get_ptr(manager->shm, NULL);
    if (shm_ptr) {
        xp_memory_manager_header_t* header = (xp_memory_manager_header_t*)shm_ptr;
        header->total_size = new_total_size;
        header->used_size += additional_size;
        header->last_expand_time = xp_get_timestamp_us();
        header->expand_count++;
    }
    
    /* 释放互斥锁 */
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}

/* 释放内存块 */
xp_error_t xp_memory_free(
    xp_memory_manager_t* manager,
    uint32_t block_id
) {
    if (!manager) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    xp_memory_block_t* block = &manager->blocks[block_id];
    
    /* 检查块是否已锁定 */
    if (block->flags & XP_MEM_FLAG_LOCKED) {
        xp_mutex_unlock(manager->mutex);
        return XP_MEM_ERROR_BLOCK_LOCKED;
    }
    
    /* 检查引用计数 */
    if (block->ref_count > 1) {
        xp_mutex_unlock(manager->mutex);
        return XP_MEM_ERROR_BLOCK_IN_USE;
    }
    
    /* 标记块为未使用 */
    block->flags &= ~XP_MEM_FLAG_USED;
    block->used = 0;
    block->write_pos = 0;
    block->read_pos = 0;
    block->ref_count = 0;
    
    /* 更新统计信息 */
    uint8_t* shm_ptr = (uint8_t*)xp_shm_get_ptr(manager->shm, NULL);
    if (shm_ptr) {
        xp_memory_manager_header_t* header = (xp_memory_manager_header_t*)shm_ptr;
        header->used_size -= block->size;
        header->free_count++;
    }
    
    /* 释放互斥锁 */
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}

/* 获取内存块指针 */
xp_error_t xp_memory_get_ptr(
    xp_memory_manager_t* manager,
    uint32_t block_id,
    void** ptr,
    size_t* size
) {
    if (!manager || !ptr) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 计算块数据指针 */
    uint8_t* shm_ptr = (uint8_t*)xp_shm_get_ptr(manager->shm, NULL);
    if (!shm_ptr) {
        return XP_ERROR_PLATFORM;
    }
    
    /* 计算块数据偏移 */
    size_t offset = sizeof(xp_memory_manager_header_t);
    for (uint32_t i = 0; i < block_id; i++) {
        offset += manager->blocks[i].size;
    }
    offset += XP_MEM_BLOCK_HEADER_SIZE;
    
    *ptr = shm_ptr + offset;
    
    if (size) {
        *size = manager->blocks[block_id].used;
    }
    
    return XP_SUCCESS;
}

/* 锁定内存块 */
xp_error_t xp_memory_lock(
    xp_memory_manager_t* manager,
    uint32_t block_id
) {
    if (!manager) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 标记块为已锁定 */
    manager->blocks[block_id].flags |= XP_MEM_FLAG_LOCKED;
    
    /* 释放互斥锁 */
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}

/* 解锁内存块 */
xp_error_t xp_memory_unlock(
    xp_memory_manager_t* manager,
    uint32_t block_id
) {
    if (!manager) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 标记块为未锁定 */
    manager->blocks[block_id].flags &= ~XP_MEM_FLAG_LOCKED;
    
    /* 释放互斥锁 */
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}

/* 增加引用计数 */
xp_error_t xp_memory_add_ref(
    xp_memory_manager_t* manager,
    uint32_t block_id
) {
    if (!manager) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 增加引用计数 */
    manager->blocks[block_id].ref_count++;
    
    /* 释放互斥锁 */
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}

/* 减少引用计数 */
xp_error_t xp_memory_release_ref(
    xp_memory_manager_t* manager,
    uint32_t block_id,
    uint32_t* ref_count
) {
    if (!manager) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 减少引用计数 */
    if (manager->blocks[block_id].ref_count > 0) {
        manager->blocks[block_id].ref_count--;
    }
    
    /* 返回引用计数 */
    if (ref_count) {
        *ref_count = manager->blocks[block_id].ref_count;
    }
    
    /* 释放互斥锁 */
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}

/* 获取内存统计信息 */
xp_error_t xp_memory_get_stats(
    xp_memory_manager_t* manager,
    size_t* total_size,
    size_t* used_size,
    uint32_t* block_count,
    uint32_t* free_count
) {
    if (!manager) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 获取共享内存指针 */
    uint8_t* shm_ptr = (uint8_t*)xp_shm_get_ptr(manager->shm, NULL);
    if (!shm_ptr) {
        xp_mutex_unlock(manager->mutex);
        return XP_ERROR_PLATFORM;
    }
    
    /* 获取头部信息 */
    xp_memory_manager_header_t* header = (xp_memory_manager_header_t*)shm_ptr;
    
    /* 返回统计信息 */
    if (total_size) {
        *total_size = header->total_size;
    }
    
    if (used_size) {
        *used_size = header->used_size;
    }
    
    if (block_count) {
        *block_count = header->block_count;
    }
    
    if (free_count) {
        uint32_t free = 0;
        for (uint32_t i = 0; i < manager->block_count; i++) {
            if ((manager->blocks[i].flags & XP_MEM_FLAG_USED) == 0) {
                free++;
            }
        }
        *free_count = free;
    }
    
    /* 释放互斥锁 */
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}

/* 获取内存块信息 */
xp_error_t xp_memory_get_block_info(
    xp_memory_manager_t* manager,
    uint32_t block_id,
    size_t* size,
    size_t* used,
    uint32_t* ref_count,
    uint32_t* flags
) {
    if (!manager) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证内存块 */
    if (!validate_memory_block(manager, block_id)) {
        return XP_MEM_ERROR_INVALID_BLOCK;
    }
    
    /* 获取互斥锁 */
    xp_error_t err = xp_mutex_lock(manager->mutex, XP_TIMEOUT_INFINITE);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    xp_memory_block_t* block = &manager->blocks[block_id];
    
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
    xp_mutex_unlock(manager->mutex);
    
    return XP_SUCCESS;
}