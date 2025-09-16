/**
 * @file spm_xp_complex_data.c
 * @brief Cross-platform complex data structures API implementation
 */

#include "spm_xp_complex_data.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>
#include <math.h>
#include <inttypes.h>

/* 定义超时常量 */
#define SPM_XP_TIMEOUT_INFINITE  0xFFFFFFFF

/* 默认初始容量 */
#define SPM_XP_CD_DEFAULT_INITIAL_CAPACITY  16

/* 默认最大容量 */
#define SPM_XP_CD_DEFAULT_MAX_CAPACITY  1024

/* 默认增长因子 */
#define SPM_XP_CD_DEFAULT_GROWTH_FACTOR  2.0

/* 默认负载因子 */
#define SPM_XP_CD_DEFAULT_LOAD_FACTOR  0.75

/* 默认最大深度 */
#define SPM_XP_CD_DEFAULT_MAX_DEPTH  32

/* 默认最大宽度 */
#define SPM_XP_CD_DEFAULT_MAX_WIDTH  32

/* 数据结构实现 */
typedef struct spm_xp_data_structure_impl {
    uint32_t type;              /* 数据结构类型 */
    uint32_t flags;             /* 标志 */
    uint32_t capacity;          /* 容量 */
    uint32_t size;              /* 大小 */
    uint32_t element_size;      /* 元素大小 */
    void* data;                 /* 数据指针 */
    void* metadata;             /* 元数据指针 */
} spm_xp_data_structure_impl_t;

/* 复杂数据管理器 */
struct spm_xp_complex_data_manager {
    spm_xp_memory_manager_t* mem_mgr;    /* 内存管理器 */
    spm_xp_sync_manager_t* sync_mgr;     /* 同步管理器 */
    spm_xp_data_structure_t* structures;  /* 数据结构数组 */
    uint32_t structure_count;        /* 数据结构数量 */
    uint32_t max_structures;         /* 最大数据结构数量 */
    uint32_t next_structure_id;      /* 下一个数据结构ID */
    char name[256];                  /* 管理器名称 */
};

/* 工具函数：计算下一个2的幂次方 */
static uint32_t next_power_of_two(uint32_t v) {
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    v++;
    return v;
}

/* 工具函数：验证数据结构 */
static bool validate_data_structure(spm_xp_complex_data_manager_t* manager, spm_xp_data_structure_t* structure) {
    if (!manager || !structure) {
        return false;
    }
    
    /* 检查数据结构是否属于管理器 */
    for (uint32_t i = 0; i < manager->structure_count; i++) {
        if (&manager->structures[i] == structure) {
            return true;
        }
    }
    
    return false;
}

/* 工具函数：扩展数据结构容量 */
static spm_xp_error_t expand_data_structure_capacity(spm_xp_data_structure_t* structure, uint32_t new_capacity) {
    if (!structure) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查是否需要扩展 */
    if (new_capacity <= impl->capacity) {
        return SPM_XP_SUCCESS;
    }
    
    /* 计算新的容量 */
    new_capacity = next_power_of_two(new_capacity);
    
    /* 扩展内存块 */
    spm_xp_error_t err = spm_xp_memory_expand(structure->manager->mem_mgr, structure->block_id, 
                                      new_capacity * impl->element_size);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 更新容量 */
    impl->capacity = new_capacity;
    
    /* 重新获取数据指针 */
    void* data;
    size_t size;
    err = spm_xp_memory_get_ptr(structure->manager->mem_mgr, structure->block_id, &data, &size);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 更新实现中的数据指针 */
    impl->data = data;
    
    return SPM_XP_SUCCESS;
}

/* 创建复杂数据管理器 */
spm_xp_error_t spm_xp_complex_data_manager_create(
    spm_xp_complex_data_manager_t** manager,
    const char* name,
    size_t initial_size,
    size_t max_size,
    uint32_t max_structures,
    uint32_t flags
) {
    if (!manager || !name || initial_size == 0 || max_size < initial_size || max_structures == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    spm_xp_complex_data_manager_t* mgr = calloc(1, sizeof(spm_xp_complex_data_manager_t));
    if (!mgr) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 创建内存管理器 */
    char mem_mgr_name[256];
    snprintf(mem_mgr_name, sizeof(mem_mgr_name), "%s_mem_mgr", name);
    spm_xp_error_t err = spm_xp_memory_manager_create(&mgr->mem_mgr, mem_mgr_name, initial_size, max_size, flags);
    if (err != SPM_XP_SUCCESS) {
        free(mgr);
        return err;
    }
    
    /* 创建同步管理器 */
    char sync_mgr_name[256];
    snprintf(sync_mgr_name, sizeof(sync_mgr_name), "%s_sync_mgr", name);
    err = spm_xp_sync_manager_create(&mgr->sync_mgr, sync_mgr_name, max_structures, max_structures * 2, flags);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_memory_manager_destroy(mgr->mem_mgr);
        free(mgr);
        return err;
    }
    
    /* 分配数据结构数组 */
    mgr->structures = calloc(max_structures, sizeof(spm_xp_data_structure_t));
    if (!mgr->structures) {
        spm_xp_sync_manager_destroy(mgr->sync_mgr);
        spm_xp_memory_manager_destroy(mgr->mem_mgr);
        free(mgr);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 初始化管理器 */
    mgr->structure_count = 0;
    mgr->max_structures = max_structures;
    mgr->next_structure_id = 1;
    strncpy(mgr->name, name, sizeof(mgr->name) - 1);
    mgr->name[sizeof(mgr->name) - 1] = '\0';
    
    *manager = mgr;
    return SPM_XP_SUCCESS;
}

/* 销毁复杂数据管理器 */
void spm_xp_complex_data_manager_destroy(spm_xp_complex_data_manager_t* manager) {
    if (manager) {
        /* 销毁所有数据结构 */
        for (uint32_t i = 0; i < manager->structure_count; i++) {
            spm_xp_data_structure_t* structure = &manager->structures[i];
            
            if (structure->impl) {
                spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
                if (impl->data) {
                    /* 数据在内存块中，不需要单独释放 */
                }
                if (impl->metadata) {
                    free(impl->metadata);
                }
                free(impl);
            }
        }
        
        /* 释放资源 */
        if (manager->structures) {
            free(manager->structures);
        }
        if (manager->sync_mgr) {
            spm_xp_sync_manager_destroy(manager->sync_mgr);
        }
        if (manager->mem_mgr) {
            spm_xp_memory_manager_destroy(manager->mem_mgr);
        }
        free(manager);
    }
}

/* 创建数据结构 */
spm_xp_error_t spm_xp_data_structure_create(
    spm_xp_complex_data_manager_t* manager,
    const spm_xp_data_structure_config_t* config,
    spm_xp_data_structure_t** structure
) {
    if (!manager || !config || !structure) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查是否有可用的数据结构槽 */
    if (manager->structure_count >= manager->max_structures) {
        return SPM_XP_CD_ERROR_OUT_OF_STRUCTURES;
    }
    
    /* 验证配置 */
    if (config->type > SPM_XP_DS_GRAPH) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 设置默认值 */
    spm_xp_data_structure_config_t cfg = *config;
    if (cfg.initial_capacity == 0) {
        cfg.initial_capacity = SPM_XP_CD_DEFAULT_INITIAL_CAPACITY;
    }
    if (cfg.max_capacity == 0) {
        cfg.max_capacity = SPM_XP_CD_DEFAULT_MAX_CAPACITY;
    }
    if (cfg.growth_factor == 0.0f) {
        cfg.growth_factor = SPM_XP_CD_DEFAULT_GROWTH_FACTOR;
    }
    if (cfg.load_factor == 0.0f) {
        cfg.load_factor = SPM_XP_CD_DEFAULT_LOAD_FACTOR;
    }
    if (cfg.max_depth == 0) {
        cfg.max_depth = SPM_XP_CD_DEFAULT_MAX_DEPTH;
    }
    if (cfg.max_width == 0) {
        cfg.max_width = SPM_XP_CD_DEFAULT_MAX_WIDTH;
    }
    
    /* 分配新的数据结构 */
    uint32_t struct_id = manager->structure_count;
    spm_xp_data_structure_t* ds = &manager->structures[struct_id];
    
    /* 初始化数据结构 */
    ds->id = manager->next_structure_id++;
    ds->type = cfg.type;
    ds->flags = cfg.flags;
    ds->manager = manager;
    
    /* 分配实现 */
    spm_xp_data_structure_impl_t* impl = calloc(1, sizeof(spm_xp_data_structure_impl_t));
    if (!impl) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    impl->type = cfg.type;
    impl->flags = cfg.flags;
    impl->capacity = cfg.initial_capacity;
    impl->size = 0;
    
    /* 根据类型设置元素大小 */
    switch (cfg.type) {
        case SPM_XP_DS_LIST:
        case SPM_XP_DS_QUEUE:
        case SPM_XP_DS_STACK:
            impl->element_size = sizeof(void*) + sizeof(size_t); /* 指针和大小 */
            break;
        case SPM_XP_DS_HASH_TABLE:
            impl->element_size = sizeof(void*) * 2 + sizeof(size_t) * 2; /* 键指针、值指针、键大小、值大小 */
            break;
        case SPM_XP_DS_BINARY_TREE:
            impl->element_size = sizeof(void*) * 3 + sizeof(size_t) * 2; /* 键指针、值指针、子节点指针、键大小、值大小 */
            break;
        case SPM_XP_DS_GRAPH:
            impl->element_size = sizeof(uint32_t) * 3 + sizeof(void*) + sizeof(size_t); /* 顶点ID、邻接顶点ID、边数据指针、边数据大小 */
            break;
        default:
            free(impl);
            return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 分配内存块 */
    void* data;
    uint32_t block_id;
    spm_xp_error_t err = spm_xp_memory_allocate(manager->mem_mgr, 
                                        cfg.initial_capacity * impl->element_size, 
                                        &data, &block_id);
    if (err != SPM_XP_SUCCESS) {
        free(impl);
        return err;
    }
    
    /* 分配读写锁 */
    uint32_t rwlock_id;
    err = spm_xp_sync_manager_allocate_rwlock(manager->sync_mgr, &rwlock_id);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_memory_free(manager->mem_mgr, block_id);
        free(impl);
        return err;
    }
    
    /* 初始化实现 */
    impl->data = data;
    impl->metadata = NULL;
    
    /* 设置数据结构 */
    ds->impl = impl;
    ds->block_id = block_id;
    ds->rwlock_id = rwlock_id;
    
    /* 增加数据结构计数 */
    manager->structure_count++;
    
    *structure = ds;
    return SPM_XP_SUCCESS;
}

/* 销毁数据结构 */
spm_xp_error_t spm_xp_data_structure_destroy(spm_xp_data_structure_t* structure) {
    if (!structure) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    spm_xp_complex_data_manager_t* manager = structure->manager;
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(manager, structure)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 释放元数据 */
    if (impl->metadata) {
        free(impl->metadata);
        impl->metadata = NULL;
    }
    
    /* 释放实现 */
    free(impl);
    structure->impl = NULL;
    
    /* 释放读写锁 */
    spm_xp_sync_manager_free_rwlock(manager->sync_mgr, structure->rwlock_id);
    
    /* 释放内存块 */
    spm_xp_memory_free(manager->mem_mgr, structure->block_id);
    
    /* 如果是最后一个数据结构，减少计数 */
    uint32_t struct_index = 0;
    for (uint32_t i = 0; i < manager->structure_count; i++) {
        if (&manager->structures[i] == structure) {
            struct_index = i;
            break;
        }
    }
    
    if (struct_index == manager->structure_count - 1) {
        manager->structure_count--;
    }
    
    return SPM_XP_SUCCESS;
}

/* 获取数据结构统计信息 */
spm_xp_error_t spm_xp_data_structure_get_stats(
    spm_xp_data_structure_t* structure,
    spm_xp_data_structure_stats_t* stats
) {
    if (!structure || !stats) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(structure->manager, structure)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取内存块信息 */
    size_t block_size;
    size_t used_size;
    spm_xp_error_t err = spm_xp_memory_get_block_info(structure->manager->mem_mgr, structure->block_id, 
                                               &block_size, &used_size, NULL, NULL);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 填充统计信息 */
    memset(stats, 0, sizeof(spm_xp_data_structure_stats_t));
    stats->element_count = impl->size;
    stats->memory_usage = used_size;
    
    /* 根据类型设置特定统计信息 */
    switch (structure->type) {
        case SPM_XP_DS_LIST:
        case SPM_XP_DS_QUEUE:
        case SPM_XP_DS_STACK:
            stats->depth = impl->size;
            break;
        case SPM_XP_DS_HASH_TABLE:
            /* 计算平均链长度作为深度 */
            if (impl->size > 0) {
                stats->depth = impl->size / impl->capacity;
            }
            break;
        case SPM_XP_DS_BINARY_TREE:
            /* 树的深度需要从元数据中获取 */
            if (impl->metadata) {
                stats->depth = *(uint32_t*)impl->metadata;
            }
            break;
        case SPM_XP_DS_GRAPH:
            /* 图的深度和宽度需要从元数据中获取 */
            if (impl->metadata) {
                uint32_t* graph_stats = (uint32_t*)impl->metadata;
                stats->depth = graph_stats[0];
                stats->width = graph_stats[1];
            }
            break;
    }
    
    return SPM_XP_SUCCESS;
}

/* 获取数据结构配置 */
spm_xp_error_t spm_xp_data_structure_get_config(
    spm_xp_data_structure_t* structure,
    spm_xp_data_structure_config_t* config
) {
    if (!structure || !config) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(structure->manager, structure)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 填充配置 */
    memset(config, 0, sizeof(spm_xp_data_structure_config_t));
    config->type = structure->type;
    config->flags = structure->flags;
    config->initial_capacity = impl->capacity;
    config->growth_factor = SPM_XP_CD_DEFAULT_GROWTH_FACTOR;
    config->load_factor = SPM_XP_CD_DEFAULT_LOAD_FACTOR;
    config->max_depth = SPM_XP_CD_DEFAULT_MAX_DEPTH;
    config->max_width = SPM_XP_CD_DEFAULT_MAX_WIDTH;
    
    /* 获取内存块信息以确定最大容量 */
    size_t total_size, used_size;
    spm_xp_memory_get_stats(structure->manager->mem_mgr, &total_size, &used_size, NULL, NULL);
    config->max_capacity = total_size / impl->element_size;
    
    return SPM_XP_SUCCESS;
}

/* 清空数据结构 */
spm_xp_error_t spm_xp_data_structure_clear(spm_xp_data_structure_t* structure) {
    if (!structure) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(structure->manager, structure)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 清空数据 */
    impl->size = 0;
    memset(impl->data, 0, impl->capacity * impl->element_size);
    
    /* 清空元数据 */
    if (impl->metadata) {
        free(impl->metadata);
        impl->metadata = NULL;
    }
    
    return SPM_XP_SUCCESS;
}

/* 检查数据结构是否为空 */
spm_xp_error_t spm_xp_data_structure_is_empty(
    spm_xp_data_structure_t* structure,
    bool* is_empty
) {
    if (!structure || !is_empty) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(structure->manager, structure)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    *is_empty = (impl->size == 0);
    return SPM_XP_SUCCESS;
}

/* 获取数据结构元素数量 */
spm_xp_error_t spm_xp_data_structure_get_size(
    spm_xp_data_structure_t* structure,
    uint64_t* size
) {
    if (!structure || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(structure->manager, structure)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    *size = impl->size;
    return SPM_XP_SUCCESS;
}

/* 创建迭代器 */
spm_xp_error_t spm_xp_iterator_create(
    spm_xp_data_structure_t* structure,
    uint32_t type,
    spm_xp_iterator_t** iterator
) {
    if (!structure || !iterator) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(structure->manager, structure)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 分配迭代器 */
    spm_xp_iterator_t* iter = calloc(1, sizeof(spm_xp_iterator_t));
    if (!iter) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 初始化迭代器 */
    iter->ds = structure;
    iter->type = type;
    iter->has_next = false;
    iter->state = NULL;
    
    /* 根据数据结构类型初始化迭代器状态 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    if (!impl) {
        free(iter);
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    if (impl->size > 0) {
        iter->has_next = true;
        
        /* 分配迭代器状态 */
        switch (structure->type) {
            case SPM_XP_DS_LIST:
            case SPM_XP_DS_QUEUE:
            case SPM_XP_DS_STACK:
                /* 简单索引 */
                iter->state = calloc(1, sizeof(uint32_t));
                if (iter->state) {
                    *(uint32_t*)iter->state = 0;
                }
                break;
            case SPM_XP_DS_HASH_TABLE:
                /* 哈希表索引和桶索引 */
                iter->state = calloc(1, sizeof(uint32_t) * 2);
                if (iter->state) {
                    uint32_t* state = (uint32_t*)iter->state;
                    state[0] = 0; /* 哈希表索引 */
                    state[1] = 0; /* 桶索引 */
                }
                break;
            case SPM_XP_DS_BINARY_TREE:
                /* 树节点指针 */
                iter->state = calloc(1, sizeof(void*));
                if (iter->state) {
                    /* 设置为根节点 */
                    *(void**)iter->state = impl->data;
                }
                break;
            case SPM_XP_DS_GRAPH:
                /* 图顶点ID和邻接顶点索引 */
                iter->state = calloc(1, sizeof(uint32_t) * 2);
                if (iter->state) {
                    uint32_t* state = (uint32_t*)iter->state;
                    state[0] = 0; /* 顶点ID */
                    state[1] = 0; /* 邻接顶点索引 */
                }
                break;
        }
        
        if (!iter->state) {
            free(iter);
            return SPM_XP_ERROR_OUT_OF_MEMORY;
        }
    }
    
    *iterator = iter;
    return SPM_XP_SUCCESS;
}

/* 销毁迭代器 */
void spm_xp_iterator_destroy(spm_xp_iterator_t* iterator) {
    if (iterator) {
        if (iterator->state) {
            free(iterator->state);
        }
        free(iterator);
    }
}

/* 迭代器是否有下一个元素 */
bool spm_xp_iterator_has_next(spm_xp_iterator_t* iterator) {
    if (!iterator) {
        return false;
    }
    
    return iterator->has_next;
}

/* 获取迭代器下一个元素 */
spm_xp_error_t spm_xp_iterator_next(
    spm_xp_iterator_t* iterator,
    void** element,
    size_t* size
) {
    if (!iterator || !element || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (!iterator->has_next) {
        return SPM_XP_CD_ERROR_ITERATOR_INVALID;
    }
    
    spm_xp_data_structure_t* structure = iterator->ds;
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    
    if (!impl || !iterator->state) {
        return SPM_XP_CD_ERROR_ITERATOR_INVALID;
    }
    
    /* 根据数据结构类型获取下一个元素 */
    switch (structure->type) {
        case SPM_XP_DS_LIST:
        case SPM_XP_DS_QUEUE:
        case SPM_XP_DS_STACK: {
            /* 简单索引 */
            uint32_t index = *(uint32_t*)iterator->state;
            if (index >= impl->size) {
                iterator->has_next = false;
                return SPM_XP_CD_ERROR_ITERATOR_INVALID;
            }
            
            /* 获取元素 */
            uint8_t* data = (uint8_t*)impl->data;
            uint32_t offset = index * impl->element_size;
            
            /* 获取元素指针和大小 */
            void* elem_ptr = *(void**)&data[offset];
            size_t elem_size = *(size_t*)&data[offset + sizeof(void*)];
            
            *element = elem_ptr;
            *size = elem_size;
            
            /* 更新索引 */
            index++;
            *(uint32_t*)iterator->state = index;
            
            /* 检查是否还有下一个元素 */
            iterator->has_next = (index < impl->size);
            
            break;
        }
        case SPM_XP_DS_HASH_TABLE:
        case SPM_XP_DS_BINARY_TREE:
        case SPM_XP_DS_GRAPH:
            /* 这些类型的迭代器实现较为复杂，需要根据具体数据结构实现 */
            /* 这里简化处理，实际实现需要更详细的逻辑 */
            iterator->has_next = false;
            return SPM_XP_ERROR_PLATFORM;
        default:
            iterator->has_next = false;
            return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    return SPM_XP_SUCCESS;
}

/* 重置迭代器 */
spm_xp_error_t spm_xp_iterator_reset(spm_xp_iterator_t* iterator) {
    if (!iterator) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    spm_xp_data_structure_t* structure = iterator->ds;
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)structure->impl;
    
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 重置迭代器状态 */
    if (iterator->state) {
        switch (structure->type) {
            case SPM_XP_DS_LIST:
            case SPM_XP_DS_QUEUE:
            case SPM_XP_DS_STACK:
                /* 重置索引为0 */
                *(uint32_t*)iterator->state = 0;
                break;
            case SPM_XP_DS_HASH_TABLE:
                /* 重置哈希表索引和桶索引为0 */
                uint32_t* state = (uint32_t*)iterator->state;
                state[0] = 0;
                state[1] = 0;
                break;
            case SPM_XP_DS_BINARY_TREE:
                /* 重置为根节点 */
                *(void**)iterator->state = impl->data;
                break;
            case SPM_XP_DS_GRAPH:
                /* 重置顶点ID和邻接顶点索引为0 */
                uint32_t* graph_state = (uint32_t*)iterator->state;
                graph_state[0] = 0;
                graph_state[1] = 0;
                break;
        }
    }
    
    /* 设置是否有下一个元素 */
    iterator->has_next = (impl->size > 0);
    
    return SPM_XP_SUCCESS;
}

/* 列表操作 */
spm_xp_error_t spm_xp_list_add(
    spm_xp_data_structure_t* list,
    const void* data,
    size_t size,
    uint32_t index
) {
    if (!list || !data || size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(list->manager, list)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (list->type != SPM_XP_DS_LIST) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)list->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查索引是否有效 */
    if (index > impl->size) {
        return SPM_XP_CD_ERROR_INVALID_INDEX;
    }
    
    /* 检查是否需要扩展容量 */
    if (impl->size >= impl->capacity) {
        spm_xp_error_t err = expand_data_structure_capacity(list, impl->capacity * 2);
        if (err != SPM_XP_SUCCESS) {
            return err;
        }
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(list->manager->sync_mgr, list->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 移动元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    if (index < impl->size) {
        memmove(data_ptr + (index + 1) * impl->element_size,
                data_ptr + index * impl->element_size,
                (impl->size - index) * impl->element_size);
    }
    
    /* 添加新元素 */
    /* 注意：这里简化处理，实际应该将数据复制到共享内存中 */
    /* 这里只是存储指针和大小 */
    *(void**)&data_ptr[index * impl->element_size] = (void*)data;
    *(size_t*)&data_ptr[index * impl->element_size + sizeof(void*)] = size;
    
    /* 增加大小 */
    impl->size++;
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 列表移除操作 */
spm_xp_error_t spm_xp_list_remove(
    spm_xp_data_structure_t* list,
    uint32_t index,
    void** data,
    size_t* size
) {
    if (!list) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(list->manager, list)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (list->type != SPM_XP_DS_LIST) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)list->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查索引是否有效 */
    if (index >= impl->size) {
        return SPM_XP_CD_ERROR_INVALID_INDEX;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(list->manager->sync_mgr, list->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    void* elem_data = *(void**)&data_ptr[index * impl->element_size];
    size_t elem_size = *(size_t*)&data_ptr[index * impl->element_size + sizeof(void*)];
    
    /* 返回数据 */
    if (data) {
        *data = elem_data;
    }
    if (size) {
        *size = elem_size;
    }
    
    /* 移动元素 */
    if (index < impl->size - 1) {
        memmove(data_ptr + index * impl->element_size,
                data_ptr + (index + 1) * impl->element_size,
                (impl->size - index - 1) * impl->element_size);
    }
    
    /* 减少大小 */
    impl->size--;
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 列表获取操作 */
spm_xp_error_t spm_xp_list_get(
    spm_xp_data_structure_t* list,
    uint32_t index,
    void** data,
    size_t* size
) {
    if (!list || !data || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(list->manager, list)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (list->type != SPM_XP_DS_LIST) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)list->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查索引是否有效 */
    if (index >= impl->size) {
        return SPM_XP_CD_ERROR_INVALID_INDEX;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(list->manager->sync_mgr, list->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *data = *(void**)&data_ptr[index * impl->element_size];
    *size = *(size_t*)&data_ptr[index * impl->element_size + sizeof(void*)];
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 列表设置操作 */
spm_xp_error_t spm_xp_list_set(
    spm_xp_data_structure_t* list,
    uint32_t index,
    const void* data,
    size_t size
) {
    if (!list || !data || size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(list->manager, list)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (list->type != SPM_XP_DS_LIST) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)list->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查索引是否有效 */
    if (index >= impl->size) {
        return SPM_XP_CD_ERROR_INVALID_INDEX;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(list->manager->sync_mgr, list->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 设置元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *(void**)&data_ptr[index * impl->element_size] = (void*)data;
    *(size_t*)&data_ptr[index * impl->element_size + sizeof(void*)] = size;
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 列表索引查找操作 */
spm_xp_error_t spm_xp_list_index_of(
    spm_xp_data_structure_t* list,
    const void* data,
    size_t size,
    uint32_t* index
) {
    if (!list || !data || size == 0 || !index) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(list->manager, list)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (list->type != SPM_XP_DS_LIST) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)list->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(list->manager->sync_mgr, list->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    
    for (uint32_t i = 0; i < impl->size; i++) {
        void* elem_data = *(void**)&data_ptr[i * impl->element_size];
        size_t elem_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (elem_size == size && memcmp(elem_data, data, size) == 0) {
            *index = i;
            found = true;
            break;
        }
    }
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    if (!found) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    return SPM_XP_SUCCESS;
}

/* 队列入队操作 */
spm_xp_error_t spm_xp_queue_enqueue(
    spm_xp_data_structure_t* queue,
    const void* data,
    size_t size
) {
    if (!queue || !data || size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(queue->manager, queue)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (queue->type != SPM_XP_DS_QUEUE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)queue->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查是否需要扩展容量 */
    if (impl->size >= impl->capacity) {
        spm_xp_error_t err = expand_data_structure_capacity(queue, impl->capacity * 2);
        if (err != SPM_XP_SUCCESS) {
            return err;
        }
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(queue->manager->sync_mgr, queue->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 添加新元素到队尾 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *(void**)&data_ptr[impl->size * impl->element_size] = (void*)data;
    *(size_t*)&data_ptr[impl->size * impl->element_size + sizeof(void*)] = size;
    
    /* 增加大小 */
    impl->size++;
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 队列出队操作 */
spm_xp_error_t spm_xp_queue_dequeue(
    spm_xp_data_structure_t* queue,
    void** data,
    size_t* size
) {
    if (!queue || !data || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(queue->manager, queue)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (queue->type != SPM_XP_DS_QUEUE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)queue->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查队列是否为空 */
    if (impl->size == 0) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(queue->manager->sync_mgr, queue->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取队首元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *data = *(void**)&data_ptr[0];
    *size = *(size_t*)&data_ptr[sizeof(void*)];
    
    /* 移动元素 */
    if (impl->size > 1) {
        memmove(data_ptr, data_ptr + impl->element_size, (impl->size - 1) * impl->element_size);
    }
    
    /* 减少大小 */
    impl->size--;
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 队列查看操作 */
spm_xp_error_t spm_xp_queue_peek(
    spm_xp_data_structure_t* queue,
    void** data,
    size_t* size
) {
    if (!queue || !data || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(queue->manager, queue)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (queue->type != SPM_XP_DS_QUEUE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)queue->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查队列是否为空 */
    if (impl->size == 0) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(queue->manager->sync_mgr, queue->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取队首元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *data = *(void**)&data_ptr[0];
    *size = *(size_t*)&data_ptr[sizeof(void*)];
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 栈压入操作 */
spm_xp_error_t spm_xp_stack_push(
    spm_xp_data_structure_t* stack,
    const void* data,
    size_t size
) {
    if (!stack || !data || size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(stack->manager, stack)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (stack->type != SPM_XP_DS_STACK) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)stack->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查是否需要扩展容量 */
    if (impl->size >= impl->capacity) {
        spm_xp_error_t err = expand_data_structure_capacity(stack, impl->capacity * 2);
        if (err != SPM_XP_SUCCESS) {
            return err;
        }
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(stack->manager->sync_mgr, stack->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 添加新元素到栈顶 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *(void**)&data_ptr[impl->size * impl->element_size] = (void*)data;
    *(size_t*)&data_ptr[impl->size * impl->element_size + sizeof(void*)] = size;
    
    /* 增加大小 */
    impl->size++;
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 栈弹出操作 */
spm_xp_error_t spm_xp_stack_pop(
    spm_xp_data_structure_t* stack,
    void** data,
    size_t* size
) {
    if (!stack || !data || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(stack->manager, stack)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (stack->type != SPM_XP_DS_STACK) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)stack->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查栈是否为空 */
    if (impl->size == 0) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(stack->manager->sync_mgr, stack->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取栈顶元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *data = *(void**)&data_ptr[(impl->size - 1) * impl->element_size];
    *size = *(size_t*)&data_ptr[(impl->size - 1) * impl->element_size + sizeof(void*)];
    
    /* 减少大小 */
    impl->size--;
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 栈查看操作 */
spm_xp_error_t spm_xp_stack_peek(
    spm_xp_data_structure_t* stack,
    void** data,
    size_t* size
) {
    if (!stack || !data || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(stack->manager, stack)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (stack->type != SPM_XP_DS_STACK) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)stack->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查栈是否为空 */
    if (impl->size == 0) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(stack->manager->sync_mgr, stack->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取栈顶元素 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *data = *(void**)&data_ptr[(impl->size - 1) * impl->element_size];
    *size = *(size_t*)&data_ptr[(impl->size - 1) * impl->element_size + sizeof(void*)];
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 哈希表放入操作 */
spm_xp_error_t spm_xp_hash_table_put(
    spm_xp_data_structure_t* hash_table,
    const void* key,
    size_t key_size,
    const void* value,
    size_t value_size
) {
    if (!hash_table || !key || key_size == 0 || !value || value_size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(hash_table->manager, hash_table)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (hash_table->type != SPM_XP_DS_HASH_TABLE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)hash_table->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查是否需要扩展容量 */
    if (impl->size >= impl->capacity * SPM_XP_CD_DEFAULT_LOAD_FACTOR) {
        spm_xp_error_t err = expand_data_structure_capacity(hash_table, impl->capacity * 2);
        if (err != SPM_XP_SUCCESS) {
            return err;
        }
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(hash_table->manager->sync_mgr, hash_table->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 计算哈希值 */
    uint32_t hash = spm_xp_crc32(key, key_size);
    uint32_t index = hash % impl->capacity;
    
    /* 查找键是否已存在 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    uint32_t i;
    
    for (i = 0; i < impl->size; i++) {
        void* entry_key = *(void**)&data_ptr[i * impl->element_size];
        size_t entry_key_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (entry_key_size == key_size && memcmp(entry_key, key, key_size) == 0) {
            found = true;
            break;
        }
    }
    
    if (found) {
        /* 更新现有值 */
        *(void**)&data_ptr[i * impl->element_size + sizeof(void*) + sizeof(size_t)] = (void*)value;
        *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)] = value_size;
    } else {
        /* 添加新键值对 */
        if (impl->size >= impl->capacity) {
            /* 释放写锁 */
            spm_xp_rwlock_write_unlock(rwlock);
            return SPM_XP_CD_ERROR_CAPACITY_EXCEEDED;
        }
        
        *(void**)&data_ptr[impl->size * impl->element_size] = (void*)key;
        *(size_t*)&data_ptr[impl->size * impl->element_size + sizeof(void*)] = key_size;
        *(void**)&data_ptr[impl->size * impl->element_size + sizeof(void*) + sizeof(size_t)] = (void*)value;
        *(size_t*)&data_ptr[impl->size * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)] = value_size;
        
        impl->size++;
    }
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 哈希表获取操作 */
spm_xp_error_t spm_xp_hash_table_get(
    spm_xp_data_structure_t* hash_table,
    const void* key,
    size_t key_size,
    void** value,
    size_t* value_size
) {
    if (!hash_table || !key || key_size == 0 || !value || !value_size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(hash_table->manager, hash_table)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (hash_table->type != SPM_XP_DS_HASH_TABLE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)hash_table->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(hash_table->manager->sync_mgr, hash_table->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 计算哈希值 */
    uint32_t hash = spm_xp_crc32(key, key_size);
    uint32_t index = hash % impl->capacity;
    
    /* 查找键 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    
    for (uint32_t i = 0; i < impl->size; i++) {
        void* entry_key = *(void**)&data_ptr[i * impl->element_size];
        size_t entry_key_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (entry_key_size == key_size && memcmp(entry_key, key, key_size) == 0) {
            *value = *(void**)&data_ptr[i * impl->element_size + sizeof(void*) + sizeof(size_t)];
            *value_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)];
            found = true;
            break;
        }
    }
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    if (!found) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    return SPM_XP_SUCCESS;
}

/* 哈希表移除操作 */
spm_xp_error_t spm_xp_hash_table_remove(
    spm_xp_data_structure_t* hash_table,
    const void* key,
    size_t key_size,
    void** value,
    size_t* value_size
) {
    if (!hash_table || !key || key_size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(hash_table->manager, hash_table)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (hash_table->type != SPM_XP_DS_HASH_TABLE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)hash_table->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(hash_table->manager->sync_mgr, hash_table->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 计算哈希值 */
    uint32_t hash = spm_xp_crc32(key, key_size);
    uint32_t index = hash % impl->capacity;
    
    /* 查找键 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    uint32_t i;
    
    for (i = 0; i < impl->size; i++) {
        void* entry_key = *(void**)&data_ptr[i * impl->element_size];
        size_t entry_key_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (entry_key_size == key_size && memcmp(entry_key, key, key_size) == 0) {
            if (value) {
                *value = *(void**)&data_ptr[i * impl->element_size + sizeof(void*) + sizeof(size_t)];
            }
            if (value_size) {
                *value_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)];
            }
            found = true;
            break;
        }
    }
    
    if (found) {
        /* 移动元素 */
        if (i < impl->size - 1) {
            memmove(data_ptr + i * impl->element_size,
                    data_ptr + (i + 1) * impl->element_size,
                    (impl->size - i - 1) * impl->element_size);
        }
        
        /* 减少大小 */
        impl->size--;
    }
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    if (!found) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    return SPM_XP_SUCCESS;
}

/* 哈希表包含操作 */
spm_xp_error_t spm_xp_hash_table_contains(
    spm_xp_data_structure_t* hash_table,
    const void* key,
    size_t key_size,
    bool* contains
) {
    if (!hash_table || !key || key_size == 0 || !contains) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(hash_table->manager, hash_table)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (hash_table->type != SPM_XP_DS_HASH_TABLE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)hash_table->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(hash_table->manager->sync_mgr, hash_table->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 计算哈希值 */
    uint32_t hash = spm_xp_crc32(key, key_size);
    uint32_t index = hash % impl->capacity;
    
    /* 查找键 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *contains = false;
    
    for (uint32_t i = 0; i < impl->size; i++) {
        void* entry_key = *(void**)&data_ptr[i * impl->element_size];
        size_t entry_key_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (entry_key_size == key_size && memcmp(entry_key, key, key_size) == 0) {
            *contains = true;
            break;
        }
    }
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 二叉树插入操作 */
spm_xp_error_t spm_xp_binary_tree_insert(
    spm_xp_data_structure_t* tree,
    const void* key,
    size_t key_size,
    const void* value,
    size_t value_size
) {
    if (!tree || !key || key_size == 0 || !value || value_size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(tree->manager, tree)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (tree->type != SPM_XP_DS_BINARY_TREE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)tree->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查是否需要扩展容量 */
    if (impl->size >= impl->capacity) {
        spm_xp_error_t err = expand_data_structure_capacity(tree, impl->capacity * 2);
        if (err != SPM_XP_SUCCESS) {
            return err;
        }
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(tree->manager->sync_mgr, tree->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 分配元数据（如果尚未分配） */
    if (!impl->metadata) {
        impl->metadata = calloc(1, sizeof(uint32_t)); /* 存储树的深度 */
        if (!impl->metadata) {
            spm_xp_rwlock_write_unlock(rwlock);
            return SPM_XP_ERROR_OUT_OF_MEMORY;
        }
    }
    
    /* 添加新节点 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *(void**)&data_ptr[impl->size * impl->element_size] = (void*)key;
    *(size_t*)&data_ptr[impl->size * impl->element_size + sizeof(void*)] = key_size;
    *(void**)&data_ptr[impl->size * impl->element_size + sizeof(void*) + sizeof(size_t)] = (void*)value;
    *(size_t*)&data_ptr[impl->size * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)] = value_size;
    *(void**)&data_ptr[impl->size * impl->element_size + sizeof(void*) * 3 + sizeof(size_t) * 2] = NULL; /* 左子节点 */
    
    /* 增加大小 */
    impl->size++;
    
    /* 更新树的深度 */
    uint32_t* depth = (uint32_t*)impl->metadata;
    if (impl->size == 1) {
        *depth = 1;
    } else {
        /* 简化处理，实际应该根据树的平衡情况更新深度 */
        *depth = (uint32_t)(log2(impl->size) + 1);
    }
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 二叉树查找操作 */
spm_xp_error_t spm_xp_binary_tree_find(
    spm_xp_data_structure_t* tree,
    const void* key,
    size_t key_size,
    void** value,
    size_t* value_size
) {
    if (!tree || !key || key_size == 0 || !value || !value_size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(tree->manager, tree)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (tree->type != SPM_XP_DS_BINARY_TREE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)tree->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(tree->manager->sync_mgr, tree->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找键 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    
    for (uint32_t i = 0; i < impl->size; i++) {
        void* node_key = *(void**)&data_ptr[i * impl->element_size];
        size_t node_key_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (node_key_size == key_size && memcmp(node_key, key, key_size) == 0) {
            *value = *(void**)&data_ptr[i * impl->element_size + sizeof(void*) + sizeof(size_t)];
            *value_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)];
            found = true;
            break;
        }
    }
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    if (!found) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    return SPM_XP_SUCCESS;
}

/* 二叉树移除操作 */
spm_xp_error_t spm_xp_binary_tree_remove(
    spm_xp_data_structure_t* tree,
    const void* key,
    size_t key_size,
    void** value,
    size_t* value_size
) {
    if (!tree || !key || key_size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(tree->manager, tree)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (tree->type != SPM_XP_DS_BINARY_TREE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)tree->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(tree->manager->sync_mgr, tree->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找键 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    uint32_t i;
    
    for (i = 0; i < impl->size; i++) {
        void* node_key = *(void**)&data_ptr[i * impl->element_size];
        size_t node_key_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (node_key_size == key_size && memcmp(node_key, key, key_size) == 0) {
            if (value) {
                *value = *(void**)&data_ptr[i * impl->element_size + sizeof(void*) + sizeof(size_t)];
            }
            if (value_size) {
                *value_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)];
            }
            found = true;
            break;
        }
    }
    
    if (found) {
        /* 移动元素 */
        if (i < impl->size - 1) {
            memmove(data_ptr + i * impl->element_size,
                    data_ptr + (i + 1) * impl->element_size,
                    (impl->size - i - 1) * impl->element_size);
        }
        
        /* 减少大小 */
        impl->size--;
        
        /* 更新树的深度 */
        if (impl->metadata) {
            uint32_t* depth = (uint32_t*)impl->metadata;
            if (impl->size == 0) {
                *depth = 0;
            } else {
                /* 简化处理，实际应该根据树的平衡情况更新深度 */
                *depth = (uint32_t)(log2(impl->size) + 1);
            }
        }
    }
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    if (!found) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    return SPM_XP_SUCCESS;
}

/* 二叉树获取最小值操作 */
spm_xp_error_t spm_xp_binary_tree_get_min(
    spm_xp_data_structure_t* tree,
    void** key,
    size_t* key_size,
    void** value,
    size_t* value_size
) {
    if (!tree || !key || !key_size || !value || !value_size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(tree->manager, tree)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (tree->type != SPM_XP_DS_BINARY_TREE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)tree->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查树是否为空 */
    if (impl->size == 0) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(tree->manager->sync_mgr, tree->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找最小键 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    void* min_key = *(void**)&data_ptr[0];
    size_t min_key_size = *(size_t*)&data_ptr[sizeof(void*)];
    void* min_value = *(void**)&data_ptr[sizeof(void*) + sizeof(size_t)];
    size_t min_value_size = *(size_t*)&data_ptr[sizeof(void*) * 2 + sizeof(size_t)];
    
    for (uint32_t i = 1; i < impl->size; i++) {
        void* node_key = *(void**)&data_ptr[i * impl->element_size];
        size_t node_key_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (node_key_size < min_key_size || 
            (node_key_size == min_key_size && memcmp(node_key, min_key, node_key_size) < 0)) {
            min_key = node_key;
            min_key_size = node_key_size;
            min_value = *(void**)&data_ptr[i * impl->element_size + sizeof(void*) + sizeof(size_t)];
            min_value_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)];
        }
    }
    
    *key = min_key;
    *key_size = min_key_size;
    *value = min_value;
    *value_size = min_value_size;
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 二叉树获取最大值操作 */
spm_xp_error_t spm_xp_binary_tree_get_max(
    spm_xp_data_structure_t* tree,
    void** key,
    size_t* key_size,
    void** value,
    size_t* value_size
) {
    if (!tree || !key || !key_size || !value || !value_size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(tree->manager, tree)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (tree->type != SPM_XP_DS_BINARY_TREE) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)tree->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查树是否为空 */
    if (impl->size == 0) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(tree->manager->sync_mgr, tree->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找最大键 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    void* max_key = *(void**)&data_ptr[0];
    size_t max_key_size = *(size_t*)&data_ptr[sizeof(void*)];
    void* max_value = *(void**)&data_ptr[sizeof(void*) + sizeof(size_t)];
    size_t max_value_size = *(size_t*)&data_ptr[sizeof(void*) * 2 + sizeof(size_t)];
    
    for (uint32_t i = 1; i < impl->size; i++) {
        void* node_key = *(void**)&data_ptr[i * impl->element_size];
        size_t node_key_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*)];
        
        if (node_key_size > max_key_size || 
            (node_key_size == max_key_size && memcmp(node_key, max_key, node_key_size) > 0)) {
            max_key = node_key;
            max_key_size = node_key_size;
            max_value = *(void**)&data_ptr[i * impl->element_size + sizeof(void*) + sizeof(size_t)];
            max_value_size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(void*) * 2 + sizeof(size_t)];
        }
    }
    
    *key = max_key;
    *key_size = max_key_size;
    *value = max_value;
    *value_size = max_value_size;
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 图添加顶点操作 */
spm_xp_error_t spm_xp_graph_add_vertex(
    spm_xp_data_structure_t* graph,
    uint32_t vertex_id,
    const void* data,
    size_t size
) {
    if (!graph) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(graph->manager, graph)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (graph->type != SPM_XP_DS_GRAPH) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)graph->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查是否需要扩展容量 */
    if (impl->size >= impl->capacity) {
        spm_xp_error_t err = expand_data_structure_capacity(graph, impl->capacity * 2);
        if (err != SPM_XP_SUCCESS) {
            return err;
        }
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(graph->manager->sync_mgr, graph->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 分配元数据（如果尚未分配） */
    if (!impl->metadata) {
        impl->metadata = calloc(2, sizeof(uint32_t)); /* 存储图的深度和宽度 */
        if (!impl->metadata) {
            spm_xp_rwlock_write_unlock(rwlock);
            return SPM_XP_ERROR_OUT_OF_MEMORY;
        }
    }
    
    /* 添加新顶点 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    *(uint32_t*)&data_ptr[impl->size * impl->element_size] = vertex_id;
    *(uint32_t*)&data_ptr[impl->size * impl->element_size + sizeof(uint32_t)] = 0; /* 邻接顶点数量 */
    *(void**)&data_ptr[impl->size * impl->element_size + sizeof(uint32_t) * 2] = (void*)data;
    *(size_t*)&data_ptr[impl->size * impl->element_size + sizeof(uint32_t) * 2 + sizeof(void*)] = size;
    
    /* 增加大小 */
    impl->size++;
    
    /* 更新图的深度和宽度 */
    uint32_t* graph_stats = (uint32_t*)impl->metadata;
    graph_stats[0] = impl->size; /* 深度简化为顶点数量 */
    graph_stats[1] = impl->size; /* 宽度简化为顶点数量 */
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 图移除顶点操作 */
spm_xp_error_t spm_xp_graph_remove_vertex(
    spm_xp_data_structure_t* graph,
    uint32_t vertex_id,
    void** data,
    size_t* size
) {
    if (!graph) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(graph->manager, graph)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (graph->type != SPM_XP_DS_GRAPH) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)graph->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(graph->manager->sync_mgr, graph->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找顶点 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    uint32_t i;
    
    for (i = 0; i < impl->size; i++) {
        uint32_t node_vertex_id = *(uint32_t*)&data_ptr[i * impl->element_size];
        
        if (node_vertex_id == vertex_id) {
            if (data) {
                *data = *(void**)&data_ptr[i * impl->element_size + sizeof(uint32_t) * 2];
            }
            if (size) {
                *size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(uint32_t) * 2 + sizeof(void*)];
            }
            found = true;
            break;
        }
    }
    
    if (found) {
        /* 移动元素 */
        if (i < impl->size - 1) {
            memmove(data_ptr + i * impl->element_size,
                    data_ptr + (i + 1) * impl->element_size,
                    (impl->size - i - 1) * impl->element_size);
        }
        
        /* 减少大小 */
        impl->size--;
        
        /* 更新图的深度和宽度 */
        if (impl->metadata) {
            uint32_t* graph_stats = (uint32_t*)impl->metadata;
            graph_stats[0] = impl->size; /* 深度简化为顶点数量 */
            graph_stats[1] = impl->size; /* 宽度简化为顶点数量 */
        }
    }
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    if (!found) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    return SPM_XP_SUCCESS;
}

/* 图获取顶点操作 */
spm_xp_error_t spm_xp_graph_get_vertex(
    spm_xp_data_structure_t* graph,
    uint32_t vertex_id,
    void** data,
    size_t* size
) {
    if (!graph || !data || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(graph->manager, graph)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (graph->type != SPM_XP_DS_GRAPH) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)graph->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(graph->manager->sync_mgr, graph->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找顶点 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    
    for (uint32_t i = 0; i < impl->size; i++) {
        uint32_t node_vertex_id = *(uint32_t*)&data_ptr[i * impl->element_size];
        
        if (node_vertex_id == vertex_id) {
            *data = *(void**)&data_ptr[i * impl->element_size + sizeof(uint32_t) * 2];
            *size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(uint32_t) * 2 + sizeof(void*)];
            found = true;
            break;
        }
    }
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    if (!found) {
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    return SPM_XP_SUCCESS;
}

/* 图添加边操作 */
spm_xp_error_t spm_xp_graph_add_edge(
    spm_xp_data_structure_t* graph,
    uint32_t from_vertex,
    uint32_t to_vertex,
    const void* data,
    size_t size
) {
    if (!graph) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(graph->manager, graph)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (graph->type != SPM_XP_DS_GRAPH) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)graph->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(graph->manager->sync_mgr, graph->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找起始顶点 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    uint32_t i;
    
    for (i = 0; i < impl->size; i++) {
        uint32_t node_vertex_id = *(uint32_t*)&data_ptr[i * impl->element_size];
        
        if (node_vertex_id == from_vertex) {
            found = true;
            break;
        }
    }
    
    if (!found) {
        spm_xp_rwlock_write_unlock(rwlock);
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 添加边（简化处理，实际应该使用邻接表或邻接矩阵） */
    /* 这里只是增加邻接顶点数量 */
    uint32_t* neighbor_count = (uint32_t*)&data_ptr[i * impl->element_size + sizeof(uint32_t)];
    (*neighbor_count)++;
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 图移除边操作 */
spm_xp_error_t spm_xp_graph_remove_edge(
    spm_xp_data_structure_t* graph,
    uint32_t from_vertex,
    uint32_t to_vertex,
    void** data,
    size_t* size
) {
    if (!graph) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(graph->manager, graph)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (graph->type != SPM_XP_DS_GRAPH) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)graph->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(graph->manager->sync_mgr, graph->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取写锁 */
    err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找起始顶点 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    uint32_t i;
    
    for (i = 0; i < impl->size; i++) {
        uint32_t node_vertex_id = *(uint32_t*)&data_ptr[i * impl->element_size];
        
        if (node_vertex_id == from_vertex) {
            found = true;
            break;
        }
    }
    
    if (!found) {
        spm_xp_rwlock_write_unlock(rwlock);
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 移除边（简化处理，实际应该使用邻接表或邻接矩阵） */
    /* 这里只是减少邻接顶点数量 */
    uint32_t* neighbor_count = (uint32_t*)&data_ptr[i * impl->element_size + sizeof(uint32_t)];
    if (*neighbor_count > 0) {
        (*neighbor_count)--;
    }
    
    /* 释放写锁 */
    spm_xp_rwlock_write_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 图获取边操作 */
spm_xp_error_t spm_xp_graph_get_edge(
    spm_xp_data_structure_t* graph,
    uint32_t from_vertex,
    uint32_t to_vertex,
    void** data,
    size_t* size
) {
    if (!graph || !data || !size) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(graph->manager, graph)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (graph->type != SPM_XP_DS_GRAPH) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)graph->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(graph->manager->sync_mgr, graph->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找起始顶点 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    uint32_t i;
    
    for (i = 0; i < impl->size; i++) {
        uint32_t node_vertex_id = *(uint32_t*)&data_ptr[i * impl->element_size];
        
        if (node_vertex_id == from_vertex) {
            found = true;
            break;
        }
    }
    
    if (!found) {
        spm_xp_rwlock_read_unlock(rwlock);
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 检查边是否存在（简化处理） */
    uint32_t* neighbor_count = (uint32_t*)&data_ptr[i * impl->element_size + sizeof(uint32_t)];
    if (*neighbor_count == 0) {
        spm_xp_rwlock_read_unlock(rwlock);
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 返回边数据（简化处理） */
    *data = *(void**)&data_ptr[i * impl->element_size + sizeof(uint32_t) * 2];
    *size = *(size_t*)&data_ptr[i * impl->element_size + sizeof(uint32_t) * 2 + sizeof(void*)];
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}

/* 图获取邻接顶点操作 */
spm_xp_error_t spm_xp_graph_get_neighbors(
    spm_xp_data_structure_t* graph,
    uint32_t vertex_id,
    uint32_t** neighbors,
    uint32_t* count
) {
    if (!graph || !neighbors || !count) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 验证数据结构 */
    if (!validate_data_structure(graph->manager, graph)) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 检查类型 */
    if (graph->type != SPM_XP_DS_GRAPH) {
        return SPM_XP_CD_ERROR_INVALID_TYPE;
    }
    
    /* 获取实现 */
    spm_xp_data_structure_impl_t* impl = (spm_xp_data_structure_impl_t*)graph->impl;
    if (!impl) {
        return SPM_XP_CD_ERROR_INVALID_STRUCTURE;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock;
    spm_xp_error_t err = spm_xp_sync_manager_get_rwlock(graph->manager->sync_mgr, graph->rwlock_id, &rwlock);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取读锁 */
    err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 查找顶点 */
    uint8_t* data_ptr = (uint8_t*)impl->data;
    bool found = false;
    uint32_t i;
    
    for (i = 0; i < impl->size; i++) {
        uint32_t node_vertex_id = *(uint32_t*)&data_ptr[i * impl->element_size];
        
        if (node_vertex_id == vertex_id) {
            found = true;
            break;
        }
    }
    
    if (!found) {
        spm_xp_rwlock_read_unlock(rwlock);
        return SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND;
    }
    
    /* 获取邻接顶点数量 */
    uint32_t neighbor_count = *(uint32_t*)&data_ptr[i * impl->element_size + sizeof(uint32_t)];
    
    /* 分配邻接顶点数组 */
    *neighbors = calloc(neighbor_count, sizeof(uint32_t));
    if (!*neighbors) {
        spm_xp_rwlock_read_unlock(rwlock);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 填充邻接顶点（简化处理） */
    for (uint32_t j = 0; j < neighbor_count; j++) {
        (*neighbors)[j] = vertex_id + j + 1; /* 简化处理，实际应该从邻接表中获取 */
    }
    
    *count = neighbor_count;
    
    /* 释放读锁 */
    spm_xp_rwlock_read_unlock(rwlock);
    
    return SPM_XP_SUCCESS;
}