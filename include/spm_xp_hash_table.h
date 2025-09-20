/**
 * @file spm_xp_hash_table.h
 * @brief Hash table for shared memory address lookup
 */

#ifndef SPM_XP_HASH_TABLE_H
#define SPM_XP_HASH_TABLE_H

#include "spm_xp_shm.h"
#include "spm_xp_memory_manager.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Hash表魔数 */
#define SPM_XP_HASH_MAGIC  0x48415348  /* "HASH" */

/* Hash表版本 */
#define SPM_XP_HASH_VERSION  0x00010000  /* 1.0.0 */

/* 默认初始桶数量 */
#define SPM_XP_HASH_DEFAULT_BUCKET_COUNT  16

/* 默认最大条目数量 */
#define SPM_XP_HASH_DEFAULT_MAX_ENTRIES  1024

/* 默认负载因子（放大100倍） */
#define SPM_XP_HASH_DEFAULT_LOAD_FACTOR  75  /* 0.75 */

/* 默认哈希种子 */
#define SPM_XP_HASH_DEFAULT_SEED  0x12345678

/* 条目区域初始大小 */
#define SPM_XP_HASH_DEFAULT_ENTRY_AREA_SIZE  (64 * 1024)  /* 64KB */

/* 最大键大小 */
#define SPM_XP_HASH_MAX_KEY_SIZE  1024

/* Hash表头部 */
#pragma pack(push, 8)
typedef struct spm_xp_hash_table_header {
    uint32_t magic;               /* 魔数，用于验证 */
    uint32_t version;             /* 版本号 */
    uint32_t flags;               /* 标志位 */
    uint32_t bucket_count;        /* 桶数量 */
    uint32_t entry_count;         /* 条目数量 */
    uint32_t max_entries;         /* 最大条目数量 */
    uint32_t load_factor;         /* 负载因子（放大100倍，如75表示0.75） */
    uint32_t resize_threshold;    /* 扩容阈值 */
    uint32_t hash_seed;           /* 哈希种子 */
    uint64_t total_size;          /* 总大小 */
    uint64_t used_size;           /* 已使用大小 */
    uint32_t collision_count;     /* 冲突次数 */
    uint32_t resize_count;        /* 扩容次数 */
    uint32_t insert_count;        /* 插入次数 */
    uint32_t lookup_count;        /* 查找次数 */
    uint32_t delete_count;        /* 删除次数 */
    uint32_t padding;             /* 填充，对齐到64字节边界 */
} spm_xp_hash_table_header_t;
#pragma pack(pop)

/* Hash表桶 */
typedef struct spm_xp_hash_bucket {
    uint32_t entry_count;         /* 桶中条目数量 */
    uint32_t first_entry_offset;  /* 第一个条目的偏移量 */
} spm_xp_hash_bucket_t;

/* Hash表条目 */
typedef struct spm_xp_hash_entry {
    uint32_t hash_value;          /* 哈希值 */
    uint32_t key_size;            /* 键大小 */
    uint32_t block_id;            /* 关联的内存块ID */
    uint32_t next_entry_offset;   /* 下一个条目的偏移量（用于链地址法） */
    uint64_t timestamp;           /* 时间戳 */
    uint8_t key_data[];           /* 键数据（变长） */
} spm_xp_hash_entry_t;

/* Hash表管理器 */
typedef struct spm_xp_hash_table {
    spm_xp_shm_handle_t* shm;        /* 共享内存句柄 */
    spm_xp_hash_table_header_t* header; /* Hash表头部 */
    spm_xp_hash_bucket_t* buckets;     /* 桶数组 */
    uint8_t* entry_area;               /* 条目存储区域 */
    size_t entry_area_size;            /* 条目区域大小 */
    size_t entry_area_used;            /* 条目区域已使用大小 */
    spm_xp_mutex_t* mutex;             /* 互斥锁 */
    spm_xp_memory_manager_t* mem_mgr;  /* 关联的内存管理器 */
    bool initialized;                  /* 是否已初始化 */
} spm_xp_hash_table_t;

/* 遍历回调函数类型 */
typedef spm_xp_error_t (*spm_xp_hash_iterate_callback_t)(
    const void* key,
    size_t key_size,
    uint32_t block_id,
    void* context
);

/* 批量条目结构 */
typedef struct spm_xp_hash_batch_entry {
    const void* key;
    size_t key_size;
    uint32_t block_id;
} spm_xp_hash_batch_entry_t;

/* Hash表标志位 */
#define SPM_XP_HASH_FLAG_NONE          0x00    /* 无标志 */
#define SPM_XP_HASH_FLAG_ENABLE_RESIZE 0x01    /* 启用自动扩容 */
#define SPM_XP_HASH_FLAG_ENABLE_STATS  0x02    /* 启用统计信息 */

/* 创建Hash表 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_create(
    spm_xp_hash_table_t** table,
    const char* name,
    spm_xp_memory_manager_t* mem_mgr,
    uint32_t initial_bucket_count,
    uint32_t max_entries,
    uint32_t flags
);

/* 打开已存在的Hash表 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_open(
    spm_xp_hash_table_t** table,
    const char* name,
    spm_xp_memory_manager_t* mem_mgr
);

/* 销毁Hash表 */
SPM_XP_API void spm_xp_hash_table_destroy(spm_xp_hash_table_t* table);

/* 初始化Hash表（简化接口） */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_init(
    spm_xp_hash_table_t** table,
    const char* name,
    spm_xp_memory_manager_t* mem_mgr
);

/* 插入键值对 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_insert(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    uint32_t block_id
);

/* 插入字符串键值对 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_insert_str(
    spm_xp_hash_table_t* table,
    const char* key_str,
    uint32_t block_id
);

/* 插入整数键值对 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_insert_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int,
    uint32_t block_id
);

/* 通过键查找内存块ID */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_lookup(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    uint32_t* block_id
);

/* 通过字符串键查找内存块ID */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_lookup_str(
    spm_xp_hash_table_t* table,
    const char* key_str,
    uint32_t* block_id
);

/* 通过整数键查找内存块ID */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_lookup_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int,
    uint32_t* block_id
);

/* 查找并获取内存块指针 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_lookup_and_get_ptr(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    void** ptr,
    size_t* size
);

/* 删除键值对 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_remove(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size
);

/* 删除字符串键值对 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_remove_str(
    spm_xp_hash_table_t* table,
    const char* key_str
);

/* 删除整数键值对 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_remove_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int
);

/* 清空Hash表 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_clear(spm_xp_hash_table_t* table);

/* 清理Hash表（简化接口） */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_cleanup(spm_xp_hash_table_t* table);

/* 获取Hash表统计信息 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_get_stats(
    spm_xp_hash_table_t* table,
    uint32_t* entry_count,
    uint32_t* bucket_count,
    uint32_t* collision_count,
    uint32_t* load_factor
);

/* 遍历Hash表中的所有条目 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_iterate(
    spm_xp_hash_table_t* table,
    spm_xp_hash_iterate_callback_t callback,
    void* context
);

/* 批量插入键值对 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_batch_insert(
    spm_xp_hash_table_t* table,
    const spm_xp_hash_batch_entry_t* entries,
    uint32_t count
);

/* Hash表错误码 */
#define SPM_XP_HASH_ERROR_INVALID_KEY     -4000  /* 无效的键 */
#define SPM_XP_HASH_ERROR_KEY_NOT_FOUND    -4001  /* 键未找到 */
#define SPM_XP_HASH_ERROR_DUPLICATE_KEY   -4002  /* 重复的键 */
#define SPM_XP_HASH_ERROR_OUT_OF_ENTRIES   -4003  /* 条目不足 */
#define SPM_XP_HASH_ERROR_OUT_OF_MEMORY   -4004  /* 内存不足 */
#define SPM_XP_HASH_ERROR_TABLE_FULL      -4005  /* Hash表已满 */
#define SPM_XP_HASH_ERROR_RESIZE_FAILED   -4006  /* 扩容失败 */
#define SPM_XP_HASH_ERROR_CORRUPTED       -4007  /* Hash表损坏 */
#define SPM_XP_HASH_ERROR_LIMIT_EXCEEDED  -4008  /* 限制超出 */
#define SPM_XP_HASH_ERROR_NOT_INITIALIZED  -4009  /* 未初始化 */

#ifdef __cplusplus
}
#endif

#endif /* SPM_XP_HASH_TABLE_H */