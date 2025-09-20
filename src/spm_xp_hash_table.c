/**
 * @file spm_xp_hash_table.c
 * @brief Hash table implementation for shared memory address lookup
 */

#include "spm_xp_hash_table.h"
#include "spm_xp_serialization.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>
#include <time.h>

/* 平台特定的头文件 */
#if defined(SPM_XP_WINDOWS)
#include <windows.h>
#endif

/* 定义超时常量 */
#define SPM_XP_TIMEOUT_INFINITE  0xFFFFFFFF

/* MurmurHash3 哈希函数实现 */
static inline uint32_t murmurhash3_32(const void* key, size_t len, uint32_t seed) {
    const uint8_t* data = (const uint8_t*)key;
    const int nblocks = len / 4;
    
    uint32_t h1 = seed;
    
    const uint32_t c1 = 0xcc9e2d51;
    const uint32_t c2 = 0x1b873593;
    
    /* body */
    const uint32_t* blocks = (const uint32_t*)(data + nblocks * 4);
    
    for (int i = -nblocks; i; i++) {
        uint32_t k1 = blocks[i];
        
        k1 *= c1;
        k1 = (k1 << 15) | (k1 >> (32 - 15));
        k1 *= c2;
        
        h1 ^= k1;
        h1 = (h1 << 13) | (h1 >> (32 - 13));
        h1 = h1 * 5 + 0xe6546b64;
    }
    
    /* tail */
    const uint8_t* tail = (const uint8_t*)(data + nblocks * 4);
    
    uint32_t k1 = 0;
    
    switch (len & 3) {
        case 3:
            k1 ^= tail[2] << 16;
        case 2:
            k1 ^= tail[1] << 8;
        case 1:
            k1 ^= tail[0];
            k1 *= c1;
            k1 = (k1 << 15) | (k1 >> (32 - 15));
            k1 *= c2;
            h1 ^= k1;
    }
    
    /* finalization */
    h1 ^= len;
    h1 ^= h1 >> 16;
    h1 *= 0x85ebca6b;
    h1 ^= h1 >> 13;
    h1 *= 0xc2b2ae35;
    h1 ^= h1 >> 16;
    
    return h1;
}

/* 计算键的哈希值 */
static inline uint32_t spm_xp_hash_compute(const void* key, size_t key_size, uint32_t seed) {
    return murmurhash3_32(key, key_size, seed);
}

/* 原子增加计数器 */
static inline void spm_xp_hash_atomic_increment(volatile uint32_t* counter) {
#if defined(SPM_XP_WINDOWS)
    InterlockedIncrement((volatile LONG*)counter);
#elif defined(SPM_XP_LINUX) || defined(SPM_XP_MACOS)
    __sync_add_and_fetch(counter, 1);
#endif
}

/* 原子减少计数器 */
static inline void spm_xp_hash_atomic_decrement(volatile uint32_t* counter) {
#if defined(SPM_XP_WINDOWS)
    InterlockedDecrement((volatile LONG*)counter);
#elif defined(SPM_XP_LINUX) || defined(SPM_XP_MACOS)
    __sync_sub_and_fetch(counter, 1);
#endif
}

/* 内存屏障 */
static inline void spm_xp_hash_memory_barrier() {
#if defined(SPM_XP_WINDOWS)
    MemoryBarrier();
#elif defined(SPM_XP_LINUX) || defined(SPM_XP_MACOS)
    __sync_synchronize();
#endif
}

/* 计算条目大小 */
static inline size_t spm_xp_hash_entry_size(size_t key_size) {
    /* 条目头部大小 + 键大小 + 对齐到8字节边界 */
    size_t size = sizeof(spm_xp_hash_entry_t) + key_size;
    return (size + 7) & ~7;
}

/* 在桶中插入条目 */
static spm_xp_error_t spm_xp_hash_bucket_insert_entry(
    spm_xp_hash_table_t* table,
    uint32_t bucket_index,
    spm_xp_hash_entry_t* entry
) {
    if (!table || bucket_index >= table->header->bucket_count || !entry) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    spm_xp_hash_bucket_t* bucket = &table->buckets[bucket_index];
    
    /* 将新条目插入到链表头部 */
    entry->next_entry_offset = bucket->first_entry_offset;
    bucket->first_entry_offset = (uint32_t)((uint8_t*)entry - table->entry_area);
    bucket->entry_count++;
    
    return SPM_XP_SUCCESS;
}

/* 在桶中查找条目 */
static spm_xp_hash_entry_t* spm_xp_hash_bucket_find_entry(
    spm_xp_hash_table_t* table,
    uint32_t bucket_index,
    const void* key,
    size_t key_size,
    uint32_t hash_value
) {
    if (!table || bucket_index >= table->header->bucket_count || !key || key_size == 0) {
        return NULL;
    }
    
    spm_xp_hash_bucket_t* bucket = &table->buckets[bucket_index];
    
    /* 遍历桶中的条目链表 */
    uint32_t entry_offset = bucket->first_entry_offset;
    while (entry_offset != 0) {
        if (entry_offset >= table->entry_area_size) {
            return NULL;  /* 无效的偏移量 */
        }
        
        spm_xp_hash_entry_t* entry = (spm_xp_hash_entry_t*)(table->entry_area + entry_offset);
        
        /* 检查哈希值是否匹配 */
        if (entry->hash_value == hash_value) {
            /* 检查键大小是否匹配 */
            if (entry->key_size == key_size) {
                /* 检查键数据是否匹配 */
                if (memcmp(entry->key_data, key, key_size) == 0) {
                    return entry;  /* 找到匹配的条目 */
                }
            }
        }
        
        entry_offset = entry->next_entry_offset;
    }
    
    return NULL;  /* 未找到匹配的条目 */
}

/* 从桶中删除条目 */
static spm_xp_error_t spm_xp_hash_bucket_remove_entry(
    spm_xp_hash_table_t* table,
    uint32_t bucket_index,
    const void* key,
    size_t key_size,
    uint32_t hash_value
) {
    if (!table || bucket_index >= table->header->bucket_count || !key || key_size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    spm_xp_hash_bucket_t* bucket = &table->buckets[bucket_index];
    
    /* 遍历桶中的条目链表 */
    uint32_t prev_entry_offset = 0;
    uint32_t entry_offset = bucket->first_entry_offset;
    
    while (entry_offset != 0) {
        if (entry_offset >= table->entry_area_size) {
            return SPM_XP_HASH_ERROR_CORRUPTED;  /* 无效的偏移量 */
        }
        
        spm_xp_hash_entry_t* entry = (spm_xp_hash_entry_t*)(table->entry_area + entry_offset);
        
        /* 检查哈希值是否匹配 */
        if (entry->hash_value == hash_value) {
            /* 检查键大小是否匹配 */
            if (entry->key_size == key_size) {
                /* 检查键数据是否匹配 */
                if (memcmp(entry->key_data, key, key_size) == 0) {
                    /* 找到匹配的条目，从链表中删除 */
                    if (prev_entry_offset == 0) {
                        /* 删除的是第一个条目 */
                        bucket->first_entry_offset = entry->next_entry_offset;
                    } else {
                        /* 删除的是中间或最后一个条目 */
                        spm_xp_hash_entry_t* prev_entry = (spm_xp_hash_entry_t*)(table->entry_area + prev_entry_offset);
                        prev_entry->next_entry_offset = entry->next_entry_offset;
                    }
                    
                    bucket->entry_count--;
                    return SPM_XP_SUCCESS;
                }
            }
        }
        
        prev_entry_offset = entry_offset;
        entry_offset = entry->next_entry_offset;
    }
    
    return SPM_XP_HASH_ERROR_KEY_NOT_FOUND;  /* 未找到匹配的条目 */
}

/* 分配条目空间 */
static spm_xp_hash_entry_t* spm_xp_hash_allocate_entry(
    spm_xp_hash_table_t* table,
    size_t key_size
) {
    if (!table || key_size == 0 || key_size > SPM_XP_HASH_MAX_KEY_SIZE) {
        return NULL;
    }
    
    size_t entry_size = spm_xp_hash_entry_size(key_size);
    
    /* 检查是否有足够的空间 */
    if (table->entry_area_used + entry_size > table->entry_area_size) {
        return NULL;  /* 空间不足 */
    }
    
    /* 分配条目空间 */
    spm_xp_hash_entry_t* entry = (spm_xp_hash_entry_t*)(table->entry_area + table->entry_area_used);
    table->entry_area_used += entry_size;
    
    return entry;
}

/* 扩容Hash表 */
static spm_xp_error_t spm_xp_hash_resize(spm_xp_hash_table_t* table) {
    if (!table) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查是否允许扩容 */
    if (!(table->header->flags & SPM_XP_HASH_FLAG_ENABLE_RESIZE)) {
        return SPM_XP_HASH_ERROR_LIMIT_EXCEEDED;
    }
    
    /* 计算新的桶数量 */
    uint32_t new_bucket_count = table->header->bucket_count * 2;
    
    /* 检查是否超过最大条目限制 */
    if (new_bucket_count * table->header->load_factor / 100 > table->header->max_entries) {
        return SPM_XP_HASH_ERROR_LIMIT_EXCEEDED;
    }
    
    /* 分配新的桶数组 */
    size_t new_buckets_size = new_bucket_count * sizeof(spm_xp_hash_bucket_t);
    spm_xp_hash_bucket_t* new_buckets = calloc(new_buckets_size, 1);
    if (!new_buckets) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        free(new_buckets);
        return err;
    }
    
    /* 保存旧的桶数组 */
    spm_xp_hash_bucket_t* old_buckets = table->buckets;
    uint32_t old_bucket_count = table->header->bucket_count;
    
    /* 更新Hash表头部 */
    table->buckets = new_buckets;
    table->header->bucket_count = new_bucket_count;
    table->header->resize_count++;
    
    /* 重新哈希所有条目 */
    for (uint32_t i = 0; i < old_bucket_count; i++) {
        uint32_t entry_offset = old_buckets[i].first_entry_offset;
        
        while (entry_offset != 0) {
            if (entry_offset >= table->entry_area_size) {
                /* 无效的偏移量，恢复旧状态并返回错误 */
                table->buckets = old_buckets;
                table->header->bucket_count = old_bucket_count;
                free(new_buckets);
                spm_xp_mutex_unlock(table->mutex);
                return SPM_XP_HASH_ERROR_CORRUPTED;
            }
            
            spm_xp_hash_entry_t* entry = (spm_xp_hash_entry_t*)(table->entry_area + entry_offset);
            uint32_t next_entry_offset = entry->next_entry_offset;
            
            /* 计算新的桶索引 */
            uint32_t new_bucket_index = entry->hash_value % new_bucket_count;
            
            /* 将条目插入到新的桶中 */
            entry->next_entry_offset = 0;  /* 重置下一个条目偏移量 */
            err = spm_xp_hash_bucket_insert_entry(table, new_bucket_index, entry);
            if (err != SPM_XP_SUCCESS) {
                /* 插入失败，恢复旧状态并返回错误 */
                table->buckets = old_buckets;
                table->header->bucket_count = old_bucket_count;
                free(new_buckets);
                spm_xp_mutex_unlock(table->mutex);
                return err;
            }
            
            entry_offset = next_entry_offset;
        }
    }
    
    /* 释放旧的桶数组 */
    free(old_buckets);
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 检查是否需要扩容 */
static spm_xp_error_t spm_xp_hash_check_resize(spm_xp_hash_table_t* table) {
    if (!table) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 计算当前负载因子 */
    uint32_t current_load = (table->header->entry_count * 100) / table->header->bucket_count;
    
    /* 检查是否超过扩容阈值 */
    if (current_load >= table->header->resize_threshold) {
        return spm_xp_hash_resize(table);
    }
    
    return SPM_XP_SUCCESS;
}

/* 创建Hash表 */
spm_xp_error_t spm_xp_hash_table_create(
    spm_xp_hash_table_t** table,
    const char* name,
    spm_xp_memory_manager_t* mem_mgr,
    uint32_t initial_bucket_count,
    uint32_t max_entries,
    uint32_t flags
) {
    if (!table || !name || !mem_mgr) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 设置默认值 */
    if (initial_bucket_count == 0) {
        initial_bucket_count = SPM_XP_HASH_DEFAULT_BUCKET_COUNT;
    }
    
    if (max_entries == 0) {
        max_entries = SPM_XP_HASH_DEFAULT_MAX_ENTRIES;
    }
    
    /* 确保桶数量是2的幂 */
    uint32_t bucket_count = 1;
    while (bucket_count < initial_bucket_count) {
        bucket_count <<= 1;
    }
    
    /* 分配Hash表管理器 */
    spm_xp_hash_table_t* hash_table = calloc(1, sizeof(spm_xp_hash_table_t));
    if (!hash_table) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 计算所需的共享内存大小 */
    size_t header_size = sizeof(spm_xp_hash_table_header_t);
    size_t buckets_size = bucket_count * sizeof(spm_xp_hash_bucket_t);
    size_t entry_area_size = SPM_XP_HASH_DEFAULT_ENTRY_AREA_SIZE;
    size_t total_size = header_size + buckets_size + entry_area_size;
    
    /* 创建共享内存 */
    char shm_name[256];
    snprintf(shm_name, sizeof(shm_name), "%s_hash", name);
    spm_xp_error_t err = spm_xp_shm_create(&hash_table->shm, shm_name, total_size, SPM_XP_FLAG_CREATE_NEW);
    if (err != SPM_XP_SUCCESS) {
        free(hash_table);
        return err;
    }
    
    /* 获取共享内存指针 */
    size_t shm_size = 0;
    void* shm_ptr = spm_xp_shm_get_ptr(hash_table->shm, &shm_size);
    if (!shm_ptr) {
        spm_xp_shm_close(hash_table->shm);
        free(hash_table);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* 初始化Hash表头部 */
    hash_table->header = (spm_xp_hash_table_header_t*)shm_ptr;
    hash_table->header->magic = SPM_XP_HASH_MAGIC;
    hash_table->header->version = SPM_XP_HASH_VERSION;
    hash_table->header->flags = flags;
    hash_table->header->bucket_count = bucket_count;
    hash_table->header->entry_count = 0;
    hash_table->header->max_entries = max_entries;
    hash_table->header->load_factor = SPM_XP_HASH_DEFAULT_LOAD_FACTOR;
    hash_table->header->resize_threshold = SPM_XP_HASH_DEFAULT_LOAD_FACTOR;
    hash_table->header->hash_seed = SPM_XP_HASH_DEFAULT_SEED;
    hash_table->header->total_size = total_size;
    hash_table->header->used_size = header_size + buckets_size;
    hash_table->header->collision_count = 0;
    hash_table->header->resize_count = 0;
    hash_table->header->insert_count = 0;
    hash_table->header->lookup_count = 0;
    hash_table->header->delete_count = 0;
    hash_table->header->padding = 0;
    
    /* 初始化桶数组 */
    hash_table->buckets = (spm_xp_hash_bucket_t*)((uint8_t*)shm_ptr + header_size);
    memset(hash_table->buckets, 0, buckets_size);
    
    /* 初始化条目区域 */
    hash_table->entry_area = (uint8_t*)shm_ptr + header_size + buckets_size;
    hash_table->entry_area_size = entry_area_size;
    hash_table->entry_area_used = 0;
    
    /* 创建互斥锁 */
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "%s_hash_mutex", name);
    err = spm_xp_mutex_create(&hash_table->mutex, mutex_name, true);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_shm_close(hash_table->shm);
        free(hash_table);
        return err;
    }
    
    /* 设置关联的内存管理器 */
    hash_table->mem_mgr = mem_mgr;
    hash_table->initialized = true;
    
    *table = hash_table;
    return SPM_XP_SUCCESS;
}

/* 打开已存在的Hash表 */
spm_xp_error_t spm_xp_hash_table_open(
    spm_xp_hash_table_t** table,
    const char* name,
    spm_xp_memory_manager_t* mem_mgr
) {
    if (!table || !name || !mem_mgr) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 分配Hash表管理器 */
    spm_xp_hash_table_t* hash_table = calloc(1, sizeof(spm_xp_hash_table_t));
    if (!hash_table) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 打开共享内存 */
    char shm_name[256];
    snprintf(shm_name, sizeof(shm_name), "%s_hash", name);
    spm_xp_error_t err = spm_xp_shm_open(&hash_table->shm, shm_name, false);
    if (err != SPM_XP_SUCCESS) {
        free(hash_table);
        return err;
    }
    
    /* 获取共享内存指针 */
    size_t shm_size = 0;
    void* shm_ptr = spm_xp_shm_get_ptr(hash_table->shm, &shm_size);
    if (!shm_ptr) {
        spm_xp_shm_close(hash_table->shm);
        free(hash_table);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    /* 验证Hash表头部 */
    hash_table->header = (spm_xp_hash_table_header_t*)shm_ptr;
    if (hash_table->header->magic != SPM_XP_HASH_MAGIC) {
        spm_xp_shm_close(hash_table->shm);
        free(hash_table);
        return SPM_XP_HASH_ERROR_CORRUPTED;
    }
    
    /* 初始化桶数组 */
    size_t header_size = sizeof(spm_xp_hash_table_header_t);
    size_t buckets_size = hash_table->header->bucket_count * sizeof(spm_xp_hash_bucket_t);
    hash_table->buckets = (spm_xp_hash_bucket_t*)((uint8_t*)shm_ptr + header_size);
    
    /* 初始化条目区域 */
    hash_table->entry_area = (uint8_t*)shm_ptr + header_size + buckets_size;
    hash_table->entry_area_size = shm_size - header_size - buckets_size;
    hash_table->entry_area_used = hash_table->header->used_size - header_size - buckets_size;
    
    /* 打开互斥锁 */
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "%s_hash_mutex", name);
    err = spm_xp_mutex_create(&hash_table->mutex, mutex_name, false);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_shm_close(hash_table->shm);
        free(hash_table);
        return err;
    }
    
    /* 设置关联的内存管理器 */
    hash_table->mem_mgr = mem_mgr;
    hash_table->initialized = true;
    
    *table = hash_table;
    return SPM_XP_SUCCESS;
}

/* 销毁Hash表 */
void spm_xp_hash_table_destroy(spm_xp_hash_table_t* table) {
    if (table) {
        if (table->mutex) {
            spm_xp_mutex_destroy(table->mutex);
        }
        if (table->shm) {
            spm_xp_shm_close(table->shm);
        }
        free(table);
    }
}

/* 初始化Hash表（简化接口） */
spm_xp_error_t spm_xp_hash_table_init(
    spm_xp_hash_table_t** table,
    const char* name,
    spm_xp_memory_manager_t* mem_mgr
) {
    /* 尝试打开已存在的Hash表 */
    spm_xp_error_t err = spm_xp_hash_table_open(table, name, mem_mgr);
    if (err == SPM_XP_SUCCESS) {
        return SPM_XP_SUCCESS;
    }
    
    /* 如果打开失败，创建新的Hash表 */
    return spm_xp_hash_table_create(table, name, mem_mgr, 
                                     SPM_XP_HASH_DEFAULT_BUCKET_COUNT,
                                     SPM_XP_HASH_DEFAULT_MAX_ENTRIES,
                                     SPM_XP_HASH_FLAG_ENABLE_RESIZE | SPM_XP_HASH_FLAG_ENABLE_STATS);
}

/* 插入键值对 */
spm_xp_error_t spm_xp_hash_table_insert(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    uint32_t block_id
) {
    if (!table || !key || key_size == 0 || key_size > SPM_XP_HASH_MAX_KEY_SIZE) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (!table->initialized) {
        return SPM_XP_HASH_ERROR_NOT_INITIALIZED;
    }
    
    /* 检查是否超过最大条目限制 */
    if (table->header->entry_count >= table->header->max_entries) {
        return SPM_XP_HASH_ERROR_LIMIT_EXCEEDED;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 计算哈希值 */
    uint32_t hash_value = spm_xp_hash_compute(key, key_size, table->header->hash_seed);
    
    /* 计算桶索引 */
    uint32_t bucket_index = hash_value % table->header->bucket_count;
    
    /* 检查键是否已存在 */
    spm_xp_hash_entry_t* existing_entry = spm_xp_hash_bucket_find_entry(table, bucket_index, key, key_size, hash_value);
    if (existing_entry) {
        spm_xp_mutex_unlock(table->mutex);
        return SPM_XP_HASH_ERROR_DUPLICATE_KEY;
    }
    
    /* 检查是否需要扩容 */
    err = spm_xp_hash_check_resize(table);
    if (err != SPM_XP_SUCCESS && err != SPM_XP_HASH_ERROR_LIMIT_EXCEEDED) {
        spm_xp_mutex_unlock(table->mutex);
        return err;
    }
    
    /* 重新计算桶索引（因为可能已经扩容） */
    bucket_index = hash_value % table->header->bucket_count;
    
    /* 分配条目空间 */
    spm_xp_hash_entry_t* entry = spm_xp_hash_allocate_entry(table, key_size);
    if (!entry) {
        spm_xp_mutex_unlock(table->mutex);
        return SPM_XP_HASH_ERROR_OUT_OF_MEMORY;
    }
    
    /* 初始化条目 */
    entry->hash_value = hash_value;
    entry->key_size = (uint32_t)key_size;
    entry->block_id = block_id;
    entry->next_entry_offset = 0;
    entry->timestamp = spm_xp_get_timestamp_us();
    memcpy(entry->key_data, key, key_size);
    
    /* 将条目插入到桶中 */
    err = spm_xp_hash_bucket_insert_entry(table, bucket_index, entry);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_mutex_unlock(table->mutex);
        return err;
    }
    
    /* 更新统计信息 */
    table->header->entry_count++;
    table->header->used_size += spm_xp_hash_entry_size(key_size);
    table->header->insert_count++;
    
    /* 如果有冲突，增加冲突计数 */
    if (table->buckets[bucket_index].entry_count > 1) {
        table->header->collision_count++;
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 插入字符串键值对 */
spm_xp_error_t spm_xp_hash_table_insert_str(
    spm_xp_hash_table_t* table,
    const char* key_str,
    uint32_t block_id
) {
    if (!table || !key_str) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    size_t key_size = strlen(key_str);
    if (key_size == 0 || key_size > SPM_XP_HASH_MAX_KEY_SIZE) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    return spm_xp_hash_table_insert(table, key_str, key_size, block_id);
}

/* 插入整数键值对 */
spm_xp_error_t spm_xp_hash_table_insert_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int,
    uint32_t block_id
) {
    if (!table) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 将整数作为键 */
    return spm_xp_hash_table_insert(table, &key_int, sizeof(key_int), block_id);
}

/* 通过键查找内存块ID */
spm_xp_error_t spm_xp_hash_table_lookup(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    uint32_t* block_id
) {
    if (!table || !key || key_size == 0 || key_size > SPM_XP_HASH_MAX_KEY_SIZE || !block_id) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (!table->initialized) {
        return SPM_XP_HASH_ERROR_NOT_INITIALIZED;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 计算哈希值 */
    uint32_t hash_value = spm_xp_hash_compute(key, key_size, table->header->hash_seed);
    
    /* 计算桶索引 */
    uint32_t bucket_index = hash_value % table->header->bucket_count;
    
    /* 在桶中查找条目 */
    spm_xp_hash_entry_t* entry = spm_xp_hash_bucket_find_entry(table, bucket_index, key, key_size, hash_value);
    if (!entry) {
        spm_xp_mutex_unlock(table->mutex);
        return SPM_XP_HASH_ERROR_KEY_NOT_FOUND;
    }
    
    /* 返回块ID */
    *block_id = entry->block_id;
    
    /* 更新统计信息 */
    table->header->lookup_count++;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 通过字符串键查找内存块ID */
spm_xp_error_t spm_xp_hash_table_lookup_str(
    spm_xp_hash_table_t* table,
    const char* key_str,
    uint32_t* block_id
) {
    if (!table || !key_str || !block_id) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    size_t key_size = strlen(key_str);
    if (key_size == 0 || key_size > SPM_XP_HASH_MAX_KEY_SIZE) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    return spm_xp_hash_table_lookup(table, key_str, key_size, block_id);
}

/* 通过整数键查找内存块ID */
spm_xp_error_t spm_xp_hash_table_lookup_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int,
    uint32_t* block_id
) {
    if (!table || !block_id) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 将整数作为键 */
    return spm_xp_hash_table_lookup(table, &key_int, sizeof(key_int), block_id);
}

/* 查找并获取内存块指针 */
spm_xp_error_t spm_xp_hash_table_lookup_and_get_ptr(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    void** ptr,
    size_t* size
) {
    if (!table || !key || key_size == 0 || key_size > SPM_XP_HASH_MAX_KEY_SIZE || !ptr) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 查找块ID */
    uint32_t block_id;
    spm_xp_error_t err = spm_xp_hash_table_lookup(table, key, key_size, &block_id);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 获取内存块指针 */
    return spm_xp_memory_get_ptr(table->mem_mgr, block_id, ptr, size);
}

/* 删除键值对 */
spm_xp_error_t spm_xp_hash_table_remove(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size
) {
    if (!table || !key || key_size == 0 || key_size > SPM_XP_HASH_MAX_KEY_SIZE) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (!table->initialized) {
        return SPM_XP_HASH_ERROR_NOT_INITIALIZED;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 计算哈希值 */
    uint32_t hash_value = spm_xp_hash_compute(key, key_size, table->header->hash_seed);
    
    /* 计算桶索引 */
    uint32_t bucket_index = hash_value % table->header->bucket_count;
    
    /* 从桶中删除条目 */
    err = spm_xp_hash_bucket_remove_entry(table, bucket_index, key, key_size, hash_value);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_mutex_unlock(table->mutex);
        return err;
    }
    
    /* 更新统计信息 */
    table->header->entry_count--;
    table->header->used_size -= spm_xp_hash_entry_size(key_size);
    table->header->delete_count++;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 删除字符串键值对 */
spm_xp_error_t spm_xp_hash_table_remove_str(
    spm_xp_hash_table_t* table,
    const char* key_str
) {
    if (!table || !key_str) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    size_t key_size = strlen(key_str);
    if (key_size == 0 || key_size > SPM_XP_HASH_MAX_KEY_SIZE) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    return spm_xp_hash_table_remove(table, key_str, key_size);
}

/* 删除整数键值对 */
spm_xp_error_t spm_xp_hash_table_remove_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int
) {
    if (!table) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 将整数作为键 */
    return spm_xp_hash_table_remove(table, &key_int, sizeof(key_int));
}

/* 清空Hash表 */
spm_xp_error_t spm_xp_hash_table_clear(spm_xp_hash_table_t* table) {
    if (!table) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (!table->initialized) {
        return SPM_XP_HASH_ERROR_NOT_INITIALIZED;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 清空所有桶 */
    memset(table->buckets, 0, table->header->bucket_count * sizeof(spm_xp_hash_bucket_t));
    
    /* 重置条目区域 */
    table->entry_area_used = 0;
    
    /* 重置统计信息 */
    table->header->entry_count = 0;
    table->header->used_size = sizeof(spm_xp_hash_table_header_t) + 
                               table->header->bucket_count * sizeof(spm_xp_hash_bucket_t);
    table->header->collision_count = 0;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 清理Hash表（简化接口） */
spm_xp_error_t spm_xp_hash_table_cleanup(spm_xp_hash_table_t* table) {
    return spm_xp_hash_table_clear(table);
}

/* 获取Hash表统计信息 */
spm_xp_error_t spm_xp_hash_table_get_stats(
    spm_xp_hash_table_t* table,
    uint32_t* entry_count,
    uint32_t* bucket_count,
    uint32_t* collision_count,
    uint32_t* load_factor
) {
    if (!table) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (!table->initialized) {
        return SPM_XP_HASH_ERROR_NOT_INITIALIZED;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 返回统计信息 */
    if (entry_count) {
        *entry_count = table->header->entry_count;
    }
    
    if (bucket_count) {
        *bucket_count = table->header->bucket_count;
    }
    
    if (collision_count) {
        *collision_count = table->header->collision_count;
    }
    
    if (load_factor) {
        /* 计算当前负载因子（放大100倍） */
        if (table->header->bucket_count > 0) {
            *load_factor = (table->header->entry_count * 100) / table->header->bucket_count;
        } else {
            *load_factor = 0;
        }
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 遍历Hash表中的所有条目 */
spm_xp_error_t spm_xp_hash_table_iterate(
    spm_xp_hash_table_t* table,
    spm_xp_hash_iterate_callback_t callback,
    void* context
) {
    if (!table || !callback) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (!table->initialized) {
        return SPM_XP_HASH_ERROR_NOT_INITIALIZED;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 遍历所有桶 */
    for (uint32_t i = 0; i < table->header->bucket_count; i++) {
        uint32_t entry_offset = table->buckets[i].first_entry_offset;
        
        /* 遍历桶中的所有条目 */
        while (entry_offset != 0) {
            if (entry_offset >= table->entry_area_size) {
                spm_xp_mutex_unlock(table->mutex);
                return SPM_XP_HASH_ERROR_CORRUPTED;
            }
            
            spm_xp_hash_entry_t* entry = (spm_xp_hash_entry_t*)(table->entry_area + entry_offset);
            
            /* 调用回调函数 */
            err = callback(entry->key_data, entry->key_size, entry->block_id, context);
            if (err != SPM_XP_SUCCESS) {
                spm_xp_mutex_unlock(table->mutex);
                return err;
            }
            
            entry_offset = entry->next_entry_offset;
        }
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 批量插入键值对 */
spm_xp_error_t spm_xp_hash_table_batch_insert(
    spm_xp_hash_table_t* table,
    const spm_xp_hash_batch_entry_t* entries,
    uint32_t count
) {
    if (!table || !entries || count == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    if (!table->initialized) {
        return SPM_XP_HASH_ERROR_NOT_INITIALIZED;
    }
    
    /* 检查是否超过最大条目限制 */
    if (table->header->entry_count + count > table->header->max_entries) {
        return SPM_XP_HASH_ERROR_LIMIT_EXCEEDED;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 批量插入条目 */
    for (uint32_t i = 0; i < count; i++) {
        const spm_xp_hash_batch_entry_t* batch_entry = &entries[i];
        
        /* 验证条目 */
        if (!batch_entry->key || batch_entry->key_size == 0 || 
            batch_entry->key_size > SPM_XP_HASH_MAX_KEY_SIZE) {
            spm_xp_mutex_unlock(table->mutex);
            return SPM_XP_ERROR_INVALID_PARAM;
        }
        
        /* 计算哈希值 */
        uint32_t hash_value = spm_xp_hash_compute(batch_entry->key, batch_entry->key_size, 
                                                 table->header->hash_seed);
        
        /* 计算桶索引 */
        uint32_t bucket_index = hash_value % table->header->bucket_count;
        
        /* 检查键是否已存在 */
        spm_xp_hash_entry_t* existing_entry = spm_xp_hash_bucket_find_entry(
            table, bucket_index, batch_entry->key, batch_entry->key_size, hash_value);
        if (existing_entry) {
            spm_xp_mutex_unlock(table->mutex);
            return SPM_XP_HASH_ERROR_DUPLICATE_KEY;
        }
        
        /* 检查是否需要扩容 */
        err = spm_xp_hash_check_resize(table);
        if (err != SPM_XP_SUCCESS && err != SPM_XP_HASH_ERROR_LIMIT_EXCEEDED) {
            spm_xp_mutex_unlock(table->mutex);
            return err;
        }
        
        /* 重新计算桶索引（因为可能已经扩容） */
        bucket_index = hash_value % table->header->bucket_count;
        
        /* 分配条目空间 */
        spm_xp_hash_entry_t* entry = spm_xp_hash_allocate_entry(table, batch_entry->key_size);
        if (!entry) {
            spm_xp_mutex_unlock(table->mutex);
            return SPM_XP_HASH_ERROR_OUT_OF_MEMORY;
        }
        
        /* 初始化条目 */
        entry->hash_value = hash_value;
        entry->key_size = (uint32_t)batch_entry->key_size;
        entry->block_id = batch_entry->block_id;
        entry->next_entry_offset = 0;
        entry->timestamp = spm_xp_get_timestamp_us();
        memcpy(entry->key_data, batch_entry->key, batch_entry->key_size);
        
        /* 将条目插入到桶中 */
        err = spm_xp_hash_bucket_insert_entry(table, bucket_index, entry);
        if (err != SPM_XP_SUCCESS) {
            spm_xp_mutex_unlock(table->mutex);
            return err;
        }
        
        /* 更新统计信息 */
        table->header->entry_count++;
        table->header->used_size += spm_xp_hash_entry_size(batch_entry->key_size);
        table->header->insert_count++;
        
        /* 如果有冲突，增加冲突计数 */
        if (table->buckets[bucket_index].entry_count > 1) {
            table->header->collision_count++;
        }
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}