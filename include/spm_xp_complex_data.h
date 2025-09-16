/**
 * @file spm_xp_complex_data.h
 * @brief Cross-platform complex data structures API interface
 */

#ifndef SPM_XP_COMPLEX_DATA_H
#define SPM_XP_COMPLEX_DATA_H

#include "spm_xp_shm.h"
#include "spm_xp_serialization.h"
#include "spm_xp_memory_manager.h"
#include "spm_xp_sync_manager.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* 前向声明 */
typedef struct spm_xp_complex_data_manager spm_xp_complex_data_manager_t;

/* 数据结构类型 */
typedef enum {
    SPM_XP_DS_LIST = 0,             /* 列表 */
    SPM_XP_DS_QUEUE,               /* 队列 */
    SPM_XP_DS_STACK,               /* 栈 */
    SPM_XP_DS_HASH_TABLE,          /* 哈希表 */
    SPM_XP_DS_BINARY_TREE,         /* 二叉树 */
    SPM_XP_DS_GRAPH                /* 图 */
} spm_xp_data_structure_type_t;

/* 数据结构标志 */
typedef enum {
    SPM_XP_DS_FLAG_NONE = 0,
    SPM_XP_DS_FLAG_THREAD_SAFE = 1 << 0,     /* 线程安全 */
    SPM_XP_DS_FLAG_PERSISTENT = 1 << 1,      /* 持久化 */
    SPM_XP_DS_FLAG_ORDERED = 1 << 2,         /* 有序 */
    SPM_XP_DS_FLAG_UNIQUE = 1 << 3,         /* 唯一值 */
    SPM_XP_DS_FLAG_INDEXED = 1 << 4          /* 索引化 */
} spm_xp_data_structure_flags_t;

/* 数据结构统计信息 */
typedef struct {
    uint64_t element_count;     /* 元素数量 */
    uint64_t memory_usage;      /* 内存使用量 */
    uint32_t depth;             /* 深度（树/图） */
    uint32_t width;             /* 宽度（树/图） */
    uint32_t operations_per_sec; /* 每秒操作数 */
    uint32_t avg_access_time;   /* 平均访问时间（微秒） */
} spm_xp_data_structure_stats_t;

/* 数据结构配置 */
typedef struct {
    uint32_t type;              /* 数据结构类型 */
    uint32_t flags;             /* 标志 */
    uint32_t initial_capacity;  /* 初始容量 */
    uint32_t max_capacity;     /* 最大容量 */
    float growth_factor;       /* 增长因子 */
    float load_factor;         /* 负载因子（哈希表） */
    uint32_t max_depth;        /* 最大深度（树） */
    uint32_t max_width;        /* 最大宽度（树/图） */
} spm_xp_data_structure_config_t;

/* 数据结构接口 */
typedef struct spm_xp_data_structure {
    uint32_t id;                /* 数据结构ID */
    uint32_t type;              /* 数据结构类型 */
    uint32_t flags;             /* 标志 */
    uint32_t block_id;          /* 内存块ID */
    uint32_t rwlock_id;         /* 读写锁ID */
    spm_xp_complex_data_manager_t* manager; /* 管理器 */
    void* impl;                 /* 实现特定数据 */
} spm_xp_data_structure_t;

/* 迭代器接口 */
typedef struct spm_xp_iterator {
    spm_xp_data_structure_t* ds;    /* 数据结构 */
    uint32_t type;              /* 迭代器类型 */
    void* state;                /* 迭代器状态 */
    bool has_next;              /* 是否有下一个元素 */
} spm_xp_iterator_t;

/* 创建复杂数据管理器 */
spm_xp_error_t spm_xp_complex_data_manager_create(
    spm_xp_complex_data_manager_t** manager,
    const char* name,
    size_t initial_size,
    size_t max_size,
    uint32_t max_structures,
    uint32_t flags
);

/* 销毁复杂数据管理器 */
void spm_xp_complex_data_manager_destroy(spm_xp_complex_data_manager_t* manager);

/* 创建数据结构 */
spm_xp_error_t spm_xp_data_structure_create(
    spm_xp_complex_data_manager_t* manager,
    const spm_xp_data_structure_config_t* config,
    spm_xp_data_structure_t** structure
);

/* 销毁数据结构 */
spm_xp_error_t spm_xp_data_structure_destroy(spm_xp_data_structure_t* structure);

/* 获取数据结构统计信息 */
spm_xp_error_t spm_xp_data_structure_get_stats(
    spm_xp_data_structure_t* structure,
    spm_xp_data_structure_stats_t* stats
);

/* 获取数据结构配置 */
spm_xp_error_t spm_xp_data_structure_get_config(
    spm_xp_data_structure_t* structure,
    spm_xp_data_structure_config_t* config
);

/* 清空数据结构 */
spm_xp_error_t spm_xp_data_structure_clear(spm_xp_data_structure_t* structure);

/* 检查数据结构是否为空 */
spm_xp_error_t spm_xp_data_structure_is_empty(
    spm_xp_data_structure_t* structure,
    bool* is_empty
);

/* 获取数据结构元素数量 */
spm_xp_error_t spm_xp_data_structure_get_size(
    spm_xp_data_structure_t* structure,
    uint64_t* size
);

/* 创建迭代器 */
spm_xp_error_t spm_xp_iterator_create(
    spm_xp_data_structure_t* structure,
    uint32_t type,
    spm_xp_iterator_t** iterator
);

/* 销毁迭代器 */
void spm_xp_iterator_destroy(spm_xp_iterator_t* iterator);

/* 迭代器是否有下一个元素 */
bool spm_xp_iterator_has_next(spm_xp_iterator_t* iterator);

/* 获取迭代器下一个元素 */
spm_xp_error_t spm_xp_iterator_next(
    spm_xp_iterator_t* iterator,
    void** element,
    size_t* size
);

/* 重置迭代器 */
spm_xp_error_t spm_xp_iterator_reset(spm_xp_iterator_t* iterator);

/* 列表操作 */
spm_xp_error_t spm_xp_list_add(
    spm_xp_data_structure_t* list,
    const void* data,
    size_t size,
    uint32_t index
);

spm_xp_error_t spm_xp_list_remove(
    spm_xp_data_structure_t* list,
    uint32_t index,
    void** data,
    size_t* size
);

spm_xp_error_t spm_xp_list_get(
    spm_xp_data_structure_t* list,
    uint32_t index,
    void** data,
    size_t* size
);

spm_xp_error_t spm_xp_list_set(
    spm_xp_data_structure_t* list,
    uint32_t index,
    const void* data,
    size_t size
);

spm_xp_error_t spm_xp_list_index_of(
    spm_xp_data_structure_t* list,
    const void* data,
    size_t size,
    uint32_t* index
);

/* 队列操作 */
spm_xp_error_t spm_xp_queue_enqueue(
    spm_xp_data_structure_t* queue,
    const void* data,
    size_t size
);

spm_xp_error_t spm_xp_queue_dequeue(
    spm_xp_data_structure_t* queue,
    void** data,
    size_t* size
);

spm_xp_error_t spm_xp_queue_peek(
    spm_xp_data_structure_t* queue,
    void** data,
    size_t* size
);

/* 栈操作 */
spm_xp_error_t spm_xp_stack_push(
    spm_xp_data_structure_t* stack,
    const void* data,
    size_t size
);

spm_xp_error_t spm_xp_stack_pop(
    spm_xp_data_structure_t* stack,
    void** data,
    size_t* size
);

spm_xp_error_t spm_xp_stack_peek(
    spm_xp_data_structure_t* stack,
    void** data,
    size_t* size
);

/* 哈希表操作 */
spm_xp_error_t spm_xp_hash_table_put(
    spm_xp_data_structure_t* hash_table,
    const void* key,
    size_t key_size,
    const void* value,
    size_t value_size
);

spm_xp_error_t spm_xp_hash_table_get(
    spm_xp_data_structure_t* hash_table,
    const void* key,
    size_t key_size,
    void** value,
    size_t* value_size
);

spm_xp_error_t spm_xp_hash_table_remove(
    spm_xp_data_structure_t* hash_table,
    const void* key,
    size_t key_size,
    void** value,
    size_t* value_size
);

spm_xp_error_t spm_xp_hash_table_contains(
    spm_xp_data_structure_t* hash_table,
    const void* key,
    size_t key_size,
    bool* contains
);

/* 二叉树操作 */
spm_xp_error_t spm_xp_binary_tree_insert(
    spm_xp_data_structure_t* tree,
    const void* key,
    size_t key_size,
    const void* value,
    size_t value_size
);

spm_xp_error_t spm_xp_binary_tree_find(
    spm_xp_data_structure_t* tree,
    const void* key,
    size_t key_size,
    void** value,
    size_t* value_size
);

spm_xp_error_t spm_xp_binary_tree_remove(
    spm_xp_data_structure_t* tree,
    const void* key,
    size_t key_size,
    void** value,
    size_t* value_size
);

spm_xp_error_t spm_xp_binary_tree_get_min(
    spm_xp_data_structure_t* tree,
    void** key,
    size_t* key_size,
    void** value,
    size_t* value_size
);

spm_xp_error_t spm_xp_binary_tree_get_max(
    spm_xp_data_structure_t* tree,
    void** key,
    size_t* key_size,
    void** value,
    size_t* value_size
);

/* 图操作 */
spm_xp_error_t spm_xp_graph_add_vertex(
    spm_xp_data_structure_t* graph,
    uint32_t vertex_id,
    const void* data,
    size_t size
);

spm_xp_error_t spm_xp_graph_remove_vertex(
    spm_xp_data_structure_t* graph,
    uint32_t vertex_id,
    void** data,
    size_t* size
);

spm_xp_error_t spm_xp_graph_get_vertex(
    spm_xp_data_structure_t* graph,
    uint32_t vertex_id,
    void** data,
    size_t* size
);

spm_xp_error_t spm_xp_graph_add_edge(
    spm_xp_data_structure_t* graph,
    uint32_t from_vertex,
    uint32_t to_vertex,
    const void* data,
    size_t size
);

spm_xp_error_t spm_xp_graph_remove_edge(
    spm_xp_data_structure_t* graph,
    uint32_t from_vertex,
    uint32_t to_vertex,
    void** data,
    size_t* size
);

spm_xp_error_t spm_xp_graph_get_edge(
    spm_xp_data_structure_t* graph,
    uint32_t from_vertex,
    uint32_t to_vertex,
    void** data,
    size_t* size
);

spm_xp_error_t spm_xp_graph_get_neighbors(
    spm_xp_data_structure_t* graph,
    uint32_t vertex_id,
    uint32_t** neighbors,
    uint32_t* count
);

/* 复杂数据错误码 */
#define SPM_XP_CD_ERROR_INVALID_STRUCTURE   -4000  /* 无效的数据结构 */
#define SPM_XP_CD_ERROR_STRUCTURE_EXISTS     -4001  /* 数据结构已存在 */
#define SPM_XP_CD_ERROR_OUT_OF_STRUCTURES    -4002  /* 数据结构不足 */
#define SPM_XP_CD_ERROR_INVALID_TYPE         -4003  /* 无效的类型 */
#define SPM_XP_CD_ERROR_CAPACITY_EXCEEDED    -4004  /* 容量超出 */
#define SPM_XP_CD_ERROR_ELEMENT_NOT_FOUND    -4005  /* 元素未找到 */
#define SPM_XP_CD_ERROR_DUPLICATE_ELEMENT    -4006  /* 重复元素 */
#define SPM_XP_CD_ERROR_INVALID_INDEX        -4007  /* 无效的索引 */
#define SPM_XP_CD_ERROR_ITERATOR_INVALID     -4008  /* 无效的迭代器 */

#endif /* SPM_XP_COMPLEX_DATA_H */