# 共享内存项目基于Hash的地址查找接口设计

## 1. 概述

本文档为共享内存项目设计基于hash的地址查找接口。当前内存管理器使用线性分配方式，通过内存块ID进行管理和查找。为了提高查找效率，特别是在大量结构体存储和访问的场景下，我们需要引入hash表结构来支持快速地址查找。

## 2. 现有系统分析

### 2.1 现有内存管理器架构

当前内存管理器采用线性分配方式，主要组件包括：

- **内存管理器头部** (`spm_xp_memory_manager_header_t`)：存储全局元数据
- **内存块数组** (`spm_xp_memory_block_t[]`)：存储所有内存块的元数据
- **内存块** (`spm_xp_memory_block_t`)：每个块的元数据，包括大小、使用状态、读写位置等
- **互斥锁** (`spm_xp_mutex_t`)：保证线程安全

### 2.2 现有分配方式

当前系统通过以下方式进行内存分配和管理：

1. 创建内存管理器时初始化固定数量的内存块
2. 分配时线性查找空闲块
3. 通过块ID（从1开始）来引用和访问内存块
4. 扩展时增加新的内存块

### 2.3 现有方式的局限性

- 查找效率低：线性查找空闲块的时间复杂度为O(n)
- 无法快速定位特定结构体：只能通过块ID访问，无法通过内容特征快速定位
- 扩展性有限：最大块数量固定（64个）

## 3. Hash表数据结构设计

### 3.1 设计目标

- **高效查找**：提供O(1)平均时间复杂度的查找操作
- **线程安全**：支持多进程并发访问
- **内存高效**：控制内存使用，避免无限增长
- **兼容性**：与现有线性分配方式共存
- **跨平台**：支持Windows和POSIX系统

### 3.2 Hash表结构

#### 3.2.1 主结构

```c
/* Hash表头部 */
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
} spm_xp_hash_table_t;
```

#### 3.2.2 内存布局

Hash表在共享内存中的布局如下：

```
+--------------------------+
|  Hash表头部              |
+--------------------------+
|  桶数组                  |
+--------------------------+
|  条目存储区域            |
|  (动态增长的链表)        |
+--------------------------+
```

### 3.3 哈希函数设计

#### 3.3.1 哈希函数选择

我们将使用MurmurHash3算法作为主要哈希函数，原因如下：

- **分布均匀**：提供良好的哈希分布，减少冲突
- **计算高效**：计算速度快，适合高性能场景
- **跨平台**：在不同平台上产生相同的结果
- **可配置种子**：支持种子参数，增强安全性

#### 3.3.2 哈希计算接口

```c
/**
 * @brief 计算键的哈希值
 * 
 * @param key 键数据指针
 * @param key_size 键大小
 * @param seed 哈希种子
 * @return uint32_t 哈希值
 */
static inline uint32_t spm_xp_hash_compute(const void* key, size_t key_size, uint32_t seed) {
    /* MurmurHash3实现 */
    /* ... */
}
```

### 3.4 冲突解决策略

#### 3.4.1 链地址法

我们将采用链地址法解决哈希冲突：

- 每个桶维护一个条目链表
- 新条目插入到链表头部（提高插入性能）
- 查找时遍历链表直到找到匹配的条目

#### 3.4.2 链表管理

```c
/**
 * @brief 在桶中插入条目
 * 
 * @param table Hash表
 * @param bucket_index 桶索引
 * @param entry 要插入的条目
 * @return spm_xp_error_t 错误码
 */
static spm_xp_error_t spm_xp_hash_bucket_insert_entry(
    spm_xp_hash_table_t* table,
    uint32_t bucket_index,
    spm_xp_hash_entry_t* entry
);

/**
 * @brief 在桶中查找条目
 * 
 * @param table Hash表
 * @param bucket_index 桶索引
 * @param key 键数据
 * @param key_size 键大小
 * @param hash_value 哈希值
 * @return spm_xp_hash_entry_t* 找到的条目，或NULL
 */
static spm_xp_hash_entry_t* spm_xp_hash_bucket_find_entry(
    spm_xp_hash_table_t* table,
    uint32_t bucket_index,
    const void* key,
    size_t key_size,
    uint32_t hash_value
);
```

## 4. Hash查找接口函数设计

### 4.1 初始化Hash表

```c
/**
 * @brief 创建Hash表
 * 
 * @param table Hash表指针（输出）
 * @param name Hash表名称
 * @param mem_mgr 关联的内存管理器
 * @param initial_bucket_count 初始桶数量
 * @param max_entries 最大条目数量
 * @param flags 创建标志
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_create(
    spm_xp_hash_table_t** table,
    const char* name,
    spm_xp_memory_manager_t* mem_mgr,
    uint32_t initial_bucket_count,
    uint32_t max_entries,
    uint32_t flags
);

/**
 * @brief 打开已存在的Hash表
 * 
 * @param table Hash表指针（输出）
 * @param name Hash表名称
 * @param mem_mgr 关联的内存管理器
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_table_open(
    spm_xp_hash_table_t** table,
    const char* name,
    spm_xp_memory_manager_t* mem_mgr
);

/**
 * @brief 销毁Hash表
 * 
 * @param table Hash表
 */
SPM_XP_API void spm_xp_hash_table_destroy(spm_xp_hash_table_t* table);
```

### 4.2 插入操作

```c
/**
 * @brief 插入键值对
 * 
 * @param table Hash表
 * @param key 键数据
 * @param key_size 键大小
 * @param block_id 关联的内存块ID
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_insert(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    uint32_t block_id
);

/**
 * @brief 插入字符串键值对
 * 
 * @param table Hash表
 * @param key_str 字符串键
 * @param block_id 关联的内存块ID
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_insert_str(
    spm_xp_hash_table_t* table,
    const char* key_str,
    uint32_t block_id
);

/**
 * @brief 插入整数键值对
 * 
 * @param table Hash表
 * @param key_int 整数键
 * @param block_id 关联的内存块ID
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_insert_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int,
    uint32_t block_id
);
```

### 4.3 查找操作

```c
/**
 * @brief 通过键查找内存块ID
 * 
 * @param table Hash表
 * @param key 键数据
 * @param key_size 键大小
 * @param block_id 内存块ID（输出）
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_lookup(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    uint32_t* block_id
);

/**
 * @brief 通过字符串键查找内存块ID
 * 
 * @param table Hash表
 * @param key_str 字符串键
 * @param block_id 内存块ID（输出）
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_lookup_str(
    spm_xp_hash_table_t* table,
    const char* key_str,
    uint32_t* block_id
);

/**
 * @brief 通过整数键查找内存块ID
 * 
 * @param table Hash表
 * @param key_int 整数键
 * @param block_id 内存块ID（输出）
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_lookup_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int,
    uint32_t* block_id
);

/**
 * @brief 查找并获取内存块指针
 * 
 * @param table Hash表
 * @param key 键数据
 * @param key_size 键大小
 * @param ptr 内存块指针（输出）
 * @param size 内存块大小（输出）
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_lookup_and_get_ptr(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    void** ptr,
    size_t* size
);
```

### 4.4 删除操作

```c
/**
 * @brief 删除键值对
 * 
 * @param table Hash表
 * @param key 键数据
 * @param key_size 键大小
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_delete(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size
);

/**
 * @brief 删除字符串键值对
 * 
 * @param table Hash表
 * @param key_str 字符串键
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_delete_str(
    spm_xp_hash_table_t* table,
    const char* key_str
);

/**
 * @brief 删除整数键值对
 * 
 * @param table Hash表
 * @param key_int 整数键
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_delete_int(
    spm_xp_hash_table_t* table,
    uint64_t key_int
);
```

### 4.5 清理和统计操作

```c
/**
 * @brief 清空Hash表
 * 
 * @param table Hash表
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_clear(spm_xp_hash_table_t* table);

/**
 * @brief 获取Hash表统计信息
 * 
 * @param table Hash表
 * @param entry_count 条目数量（输出）
 * @param bucket_count 桶数量（输出）
 * @param collision_count 冲突次数（输出）
 * @param load_factor 负载因子（输出，放大100倍）
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_get_stats(
    spm_xp_hash_table_t* table,
    uint32_t* entry_count,
    uint32_t* bucket_count,
    uint32_t* collision_count,
    uint32_t* load_factor
);

/**
 * @brief 遍历Hash表中的所有条目
 * 
 * @param table Hash表
 * @param callback 回调函数
 * @param context 用户上下文
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_iterate(
    spm_xp_hash_table_t* table,
    spm_xp_hash_iterate_callback_t callback,
    void* context
);

/* 遍历回调函数类型 */
typedef spm_xp_error_t (*spm_xp_hash_iterate_callback_t)(
    const void* key,
    size_t key_size,
    uint32_t block_id,
    void* context
);
```

## 5. 线程安全策略

### 5.1 锁机制

#### 5.1.1 全局锁

Hash表使用单个互斥锁保护所有操作：

```c
typedef struct spm_xp_hash_table {
    /* ... 其他字段 ... */
    spm_xp_mutex_t* mutex;             /* 互斥锁 */
    /* ... 其他字段 ... */
} spm_xp_hash_table_t;
```

#### 5.1.2 锁获取策略

- **细粒度锁定**：每个操作在开始时获取锁，结束时释放锁
- **锁顺序**：避免死锁，始终按相同顺序获取多个锁
- **锁超时**：支持超时机制，避免无限等待

#### 5.1.3 锁使用示例

```c
spm_xp_error_t spm_xp_hash_insert(
    spm_xp_hash_table_t* table,
    const void* key,
    size_t key_size,
    uint32_t block_id
) {
    /* 参数验证 */
    if (!table || !key || key_size == 0) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(table->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 执行插入操作 */
    /* ... */
    
    /* 释放锁 */
    spm_xp_mutex_unlock(table->mutex);
    
    return SPM_XP_SUCCESS;
}
```

### 5.2 原子操作

对于统计信息的更新，使用原子操作减少锁竞争：

```c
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
```

### 5.3 内存屏障

确保多线程环境下的内存可见性：

```c
/* 内存屏障 */
static inline void spm_xp_hash_memory_barrier() {
#if defined(SPM_XP_WINDOWS)
    MemoryBarrier();
#elif defined(SPM_XP_LINUX) || defined(SPM_XP_MACOS)
    __sync_synchronize();
#endif
}
```

## 6. 内存管理策略

### 6.1 动态扩容

#### 6.1.1 扩容触发条件

当以下条件满足时触发扩容：

- 条目数量超过桶数量与负载因子的乘积
- 条目区域使用空间超过阈值

#### 6.1.2 扩容过程

1. 计算新的桶数量（通常是当前数量的2倍）
2. 分配新的共享内存区域
3. 重新计算所有条目的哈希值并插入到新桶中
4. 释放旧的内存区域
5. 更新Hash表头部信息

#### 6.1.3 扩容代码框架

```c
/**
 * @brief 扩容Hash表
 * 
 * @param table Hash表
 * @return spm_xp_error_t 错误码
 */
static spm_xp_error_t spm_xp_hash_resize(spm_xp_hash_table_t* table) {
    /* 计算新的桶数量 */
    uint32_t new_bucket_count = table->header->bucket_count * 2;
    
    /* 分配新的共享内存区域 */
    /* ... */
    
    /* 重新哈希所有条目 */
    /* ... */
    
    /* 更新头部信息 */
    table->header->bucket_count = new_bucket_count;
    table->header->resize_count++;
    
    return SPM_XP_SUCCESS;
}
```

### 6.2 内存回收

#### 6.2.1 条目回收

当删除条目时，标记为已删除但不立即释放内存，而是：

1. 维护一个空闲条目链表
2. 当插入新条目时，优先使用空闲条目
3. 定期清理长时间未使用的空闲条目

#### 6.2.2 垃圾回收

实现引用计数机制，当内存块不再被任何条目引用时，可以释放：

```c
/* 增加内存块引用计数 */
static spm_xp_error_t spm_xp_hash_add_block_ref(
    spm_xp_hash_table_t* table,
    uint32_t block_id
);

/* 减少内存块引用计数 */
static spm_xp_error_t spm_xp_hash_release_block_ref(
    spm_xp_hash_table_t* table,
    uint32_t block_id
);
```

### 6.3 内存限制

#### 6.3.1 最大条目限制

通过配置参数限制最大条目数量，防止无限增长：

```c
typedef struct spm_xp_hash_table_header {
    /* ... 其他字段 ... */
    uint32_t max_entries;         /* 最大条目数量 */
    /* ... 其他字段 ... */
} spm_xp_hash_table_header_t;
```

#### 6.3.2 内存使用监控

定期检查内存使用情况，当接近限制时采取相应措施：

```c
/**
 * @brief 检查内存使用情况
 * 
 * @param table Hash表
 * @return spm_xp_error_t 错误码
 */
static spm_xp_error_t spm_xp_hash_check_memory_usage(spm_xp_hash_table_t* table) {
    /* 检查条目数量是否接近最大值 */
    if (table->header->entry_count >= table->header->max_entries * 0.9) {
        /* 接近限制，可以采取清理措施 */
        return SPM_XP_HASH_ERROR_LIMIT_EXCEEDED;
    }
    
    /* 检查内存使用情况 */
    if (table->entry_area_used >= table->entry_area_size * 0.9) {
        /* 接近内存限制，考虑扩容或清理 */
        return spm_xp_hash_resize(table);
    }
    
    return SPM_XP_SUCCESS;
}
```

## 7. 与现有系统的兼容性方案

### 7.1 共存策略

Hash表与现有的线性分配方式共存，提供两种访问方式：

1. **通过块ID访问**：使用现有的内存管理器接口
2. **通过键访问**：使用新的Hash表接口

### 7.2 集成方式

#### 7.2.1 扩展现有内存管理器

在现有内存管理器中添加Hash表支持：

```c
typedef struct spm_xp_memory_manager {
    spm_xp_shm_handle_t* shm;        /* 共享内存句柄 */
    spm_xp_memory_block_t* blocks;   /* 内存块数组 */
    uint32_t block_count;        /* 块数量 */
    uint32_t max_blocks;         /* 最大块数量 */
    size_t initial_size;         /* 初始大小 */
    size_t max_size;             /* 最大大小 */
    double growth_factor;        /* 增长因子 */
    spm_xp_mutex_t* mutex;           /* 互斥锁 */
    
    /* 新增：Hash表支持 */
    spm_xp_hash_table_t* hash_table;  /* Hash表（可选） */
    bool hash_table_enabled;      /* Hash表是否启用 */
} spm_xp_memory_manager_t;
```

#### 7.2.2 统一接口

提供统一的接口，支持两种访问方式：

```c
/**
 * @brief 通过键分配内存块
 * 
 * @param manager 内存管理器
 * @param key 键数据
 * @param key_size 键大小
 * @param size 内存块大小
 * @param ptr 内存块指针（输出）
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_memory_allocate_by_key(
    spm_xp_memory_manager_t* manager,
    const void* key,
    size_t key_size,
    size_t size,
    void** ptr
);

/**
 * @brief 通过键获取内存块
 * 
 * @param manager 内存管理器
 * @param key 键数据
 * @param key_size 键大小
 * @param ptr 内存块指针（输出）
 * @param size 内存块大小（输出）
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_memory_get_by_key(
    spm_xp_memory_manager_t* manager,
    const void* key,
    size_t key_size,
    void** ptr,
    size_t* size
);
```

### 7.3 迁移策略

#### 7.3.1 渐进式迁移

支持渐进式迁移，从现有系统平滑过渡到新系统：

1. 初始阶段：Hash表作为可选功能
2. 过渡阶段：两种方式并存
3. 最终阶段：主要使用Hash表，保留原有接口兼容性

#### 7.3.2 数据迁移

提供工具将现有的基于块ID的引用转换为基于键的引用：

```c
/**
 * @brief 为现有内存块添加键引用
 * 
 * @param manager 内存管理器
 * @param block_id 内存块ID
 * @param key 键数据
 * @param key_size 键大小
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_memory_add_key_ref(
    spm_xp_memory_manager_t* manager,
    uint32_t block_id,
    const void* key,
    size_t key_size
);
```

## 8. 跨平台兼容性

### 8.1 平台特定实现

#### 8.1.1 Windows实现

```c
#if defined(SPM_XP_WINDOWS)
/* Windows特定的原子操作 */
#define SPM_XP_HASH_ATOMIC_INC(counter) InterlockedIncrement((volatile LONG*)(counter))
#define SPM_XP_HASH_ATOMIC_DEC(counter) InterlockedDecrement((volatile LONG*)(counter))
#define SPM_XP_HASH_MEMORY_BARRIER() MemoryBarrier()
#endif
```

#### 8.1.2 POSIX实现

```c
#if defined(SPM_XP_LINUX) || defined(SPM_XP_MACOS)
/* POSIX特定的原子操作 */
#define SPM_XP_HASH_ATOMIC_INC(counter) __sync_add_and_fetch((counter), 1)
#define SPM_XP_HASH_ATOMIC_DEC(counter) __sync_sub_and_fetch((counter), 1)
#define SPM_XP_HASH_MEMORY_BARRIER() __sync_synchronize()
#endif
```

### 8.2 数据对齐

确保数据结构在不同平台上的对齐方式一致：

```c
/* 确保头部结构按64字节对齐 */
#pragma pack(push, 8)
typedef struct spm_xp_hash_table_header {
    /* ... 字段定义 ... */
} spm_xp_hash_table_header_t;
#pragma pack(pop)

/* 检查对齐 */
_Static_assert(sizeof(spm_xp_hash_table_header_t) % 64 == 0, 
              "Hash table header must be 64-byte aligned");
```

### 8.3 字节序处理

处理不同平台的字节序差异：

```c
/**
 * @brief 将32位值转换为主机字节序
 * 
 * @param value 值
 * @return uint32_t 转换后的值
 */
static inline uint32_t spm_xp_hash_ntohl(uint32_t value) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return value;
#else
    return ((value & 0xFF) << 24) | 
           ((value & 0xFF00) << 8) | 
           ((value & 0xFF0000) >> 8) | 
           ((value & 0xFF000000) >> 24);
#endif
}
```

## 9. 性能考虑

### 9.1 哈希函数性能

选择高效的哈希函数，平衡分布均匀性和计算速度：

- **MurmurHash3**：提供良好的分布和较高的性能
- **FNV-1a**：简单快速，适合小键
- **CityHash**：针对中等长度键优化

### 9.2 缓存友好性

优化数据结构布局，提高缓存命中率：

- 桶数组连续存储，提高缓存局部性
- 条目存储区域预分配，减少内存碎片
- 热点数据（如头部）单独存储，减少缓存污染

### 9.3 负载因子选择

选择合适的负载因子，平衡空间利用率和性能：

- **默认负载因子**：0.75
- **最小负载因子**：0.25
- **最大负载因子**：0.90

### 9.4 批量操作优化

支持批量操作，减少锁获取和释放的开销：

```c
/**
 * @brief 批量插入键值对
 * 
 * @param table Hash表
 * @param entries 条目数组
 * @param count 条目数量
 * @return spm_xp_error_t 错误码
 */
SPM_XP_API spm_xp_error_t spm_xp_hash_batch_insert(
    spm_xp_hash_table_t* table,
    const spm_xp_hash_batch_entry_t* entries,
    uint32_t count
);

/* 批量条目结构 */
typedef struct spm_xp_hash_batch_entry {
    const void* key;
    size_t key_size;
    uint32_t block_id;
} spm_xp_hash_batch_entry_t;
```

## 10. 错误处理

### 10.1 错误码定义

```c
/* Hash表特定错误码 */
#define SPM_XP_HASH_ERROR_INVALID_KEY     -4000  /* 无效的键 */
#define SPM_XP_HASH_ERROR_KEY_NOT_FOUND    -4001  /* 键未找到 */
#define SPM_XP_HASH_ERROR_DUPLICATE_KEY   -4002  /* 重复的键 */
#define SPM_XP_HASH_ERROR_OUT_OF_ENTRIES   -4003  /* 条目不足 */
#define SPM_XP_HASH_ERROR_OUT_OF_MEMORY   -4004  /* 内存不足 */
#define SPM_XP_HASH_ERROR_TABLE_FULL      -4005  /* Hash表已满 */
#define SPM_XP_HASH_ERROR_RESIZE_FAILED   -4006  /* 扩容失败 */
#define SPM_XP_HASH_ERROR_CORRUPTED       -4007  /* Hash表损坏 */
#define SPM_XP_HASH_ERROR_LIMIT_EXCEEDED  -4008  /* 限制超出 */
```

### 10.2 错误恢复

实现错误恢复机制，提高系统可靠性：

- **自动重试**：对于临时错误（如锁竞争），自动重试
- **降级处理**：当Hash表不可用时，降级到线性查找
- **数据恢复**：提供工具修复损坏的Hash表

## 11. 总结

本文档详细设计了基于hash的地址查找接口，包括：

1. **高效的数据结构**：采用链地址法解决冲突，提供O(1)平均查找性能
2. **完整的接口设计**：支持初始化、插入、查找、删除和清理等操作
3. **线程安全策略**：使用互斥锁和原子操作确保多进程并发安全
4. **内存管理机制**：动态扩容、内存回收和限制策略防止无限增长
5. **兼容性方案**：与现有线性分配方式共存，支持渐进式迁移
6. **跨平台支持**：适配Windows和POSIX系统，处理平台差异
7. **性能优化**：考虑缓存友好性和批量操作优化

该设计满足了所有需求，为共享内存项目提供了高效的地址查找能力，同时保持了与现有系统的兼容性。