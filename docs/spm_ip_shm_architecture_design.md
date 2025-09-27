# 跨平台共享内存管理模块架构设计文档

## 1. 概述

### 1.1 设计目标与约束

本设计旨在实现一个跨平台（POSIX + Windows）的共享内存管理模块，满足以下核心目标：

1. **API 兼容性**：必须完全兼容 [`include/spm_ip_shm.h`](include/spm_ip_shm.h:1) 中定义的 API 接口。
2. **多进程并发支持**：支持多个进程同时打开相同的共享内存区域，并进行并发的内存分配与释放操作。
3. **名称索引持久化**：支持通过名称（字符串）进行地址索引，且这些索引信息持久化存储在共享内存区域中。
4. **同步原语支持**：支持头文件中定义的命名同步原语（mutex、semaphore、condition），包括创建、查找、锁定和解锁操作。
5. **跨平台一致性**：在 POSIX 和 Windows 平台上提供一致的行为和性能特征。

### 1.2 核心设计挑战

1. **跨平台兼容性**：不同操作系统对共享内存和同步原语的实现差异较大，需要设计统一的抽象层。
2. **并发安全**：多进程同时访问共享内存区域时，必须确保数据结构和操作的一致性。
3. **内存碎片管理**：动态分配和释放内存可能导致碎片，需要有效的管理策略。
4. **崩溃恢复**：进程崩溃时可能持有锁或处于不一致状态，需要恢复机制。
5. **性能优化**：在保证正确性的前提下，最小化锁竞争和内存开销。

## 2. 元数据（metadata）整体布局

### 2.1 元数据头设计

在共享内存起始位置放置一个元数据头，用于管理整个共享内存区域。该头的大小由 [`spm_ip_get_metadata_size()`](include/spm_ip_shm.h:61) 函数返回。

#### 2.1.1 元数据头结构

```c
struct spm_ip_metadata_header {
    // 基本标识信息 (24字节)
    uint32_t magic;           // 魔数，用于标识共享内存格式 (0x534D5049 = "SPMI")
    uint16_t version_major;   // 主版本号
    uint16_t version_minor;   // 次版本号
    uint32_t checksum;        // 校验和，用于检测数据损坏
    uint64_t create_time;     // 创建时间戳
    
    // 共享内存基本信息 (24字节)
    uint64_t total_size;      // 共享内存总大小
    uint64_t metadata_size;   // 元数据区域大小
    uint64_t data_offset;     // 数据区域起始偏移
    
    // 内存分配器信息 (32字节)
    uint64_t free_size;       // 当前空闲空间大小
    uint64_t allocated_size;  // 已分配空间大小
    uint64_t alloc_count;     // 分配块数量
    uint64_t free_list_head;  // 空闲链表头偏移
    
    // 名称索引信息 (32字节)
    uint32_t name_index_size; // 名称索引表大小
    uint32_t name_index_count;// 名称索引表当前条目数
    uint32_t name_index_capacity; // 名称索引表容量
    uint32_t name_bucket_count;   // 哈希桶数量
    uint64_t name_index_offset;   // 名称索引表起始偏移
    
    // 同步对象目录信息 (24字节)
    uint32_t sync_obj_count;  // 同步对象数量
    uint32_t sync_obj_capacity; // 同步对象容量
    uint64_t sync_obj_offset; // 同步对象目录起始偏移
    
    // 平台特定信息 (16字节)
    uint32_t platform_id;     // 平台标识 (1=POSIX, 2=Windows)
    uint32_t page_size;       // 系统页面大小
    uint64_t reserved;        // 保留字段
};
```

#### 2.1.2 元数据头大小计算

元数据头的大小为固定值，计算公式如下：

```
metadata_header_size = sizeof(struct spm_ip_metadata_header)
                     = 24 + 24 + 32 + 32 + 24 + 16
                     = 152 字节
```

[`spm_ip_get_metadata_size()`](include/spm_ip_shm.h:61) 函数将返回此固定值 152。

#### 2.1.3 元数据区域布局

整个元数据区域（从共享内存起始位置开始）包括：

1. **元数据头** (152字节)：如上所述的基本信息。
2. **内存分配器元数据**：根据分配策略不同，可能包括空闲链表、位图等结构。
3. **名称索引表**：哈希表结构，用于名称到偏移的映射。
4. **同步对象目录**：存储命名同步对象的元信息。

### 2.2 字段详细说明

#### 2.2.1 基本标识信息

- **magic** (4字节)：固定值 0x534D5049 ("SPMI")，用于验证共享内存格式。
- **version_major** (2字节)：主版本号，不兼容的格式变更时递增。
- **version_minor** (2字节)：次版本号，向后兼容的功能增强时递增。
- **checksum** (4字节)：元数据头的 CRC32 校验和，用于检测损坏。
- **create_time** (8字节)：创建共享内存时的时间戳，用于调试和诊断。

#### 2.2.2 共享内存基本信息

- **total_size** (8字节)：共享内存的总大小，包括元数据和数据区域。
- **metadata_size** (8字节)：元数据区域的总大小。
- **data_offset** (8字节)：数据区域相对于共享内存起始位置的偏移量。

#### 2.2.3 内存分配器信息

- **free_size** (8字节)：当前可用空闲空间的总大小。
- **allocated_size** (8字节)：已分配空间的总大小。
- **alloc_count** (8字节)：当前分配的块数量。
- **free_list_head** (8字节)：空闲链表头节点的偏移量（相对于共享内存起始位置）。

#### 2.2.4 名称索引信息

- **name_index_size** (4字节)：名称索引表占用的总字节数。
- **name_index_count** (4字节)：名称索引表中当前存储的条目数。
- **name_index_capacity** (4字节)：名称索引表的容量（最大条目数）。
- **name_bucket_count** (4字节)：哈希桶的数量。
- **name_index_offset** (8字节)：名称索引表相对于共享内存起始位置的偏移量。

#### 2.2.5 同步对象目录信息

- **sync_obj_count** (4字节)：当前创建的同步对象数量。
- **sync_obj_capacity** (4字节)：同步对象目录的容量。
- **sync_obj_offset** (8字节)：同步对象目录相对于共享内存起始位置的偏移量。

#### 2.2.6 平台特定信息

- **platform_id** (4字节)：平台标识符（1=POSIX，2=Windows）。
- **page_size** (4字节)：系统页面大小，用于对齐计算。
- **reserved** (8字节)：保留字段，用于未来扩展。

### 2.3 对齐策略

元数据头采用 8 字节对齐，以确保在 64 位系统上的高效访问。所有字段的大小和位置都经过精心设计，避免填充字节，同时保证访问效率。

## 3. 内存分配器设计

### 3.1 分配策略选择

#### 3.1.1 策略比较

为了在共享内存中实现高效的动态内存分配，考虑以下几种策略：

1. **边界标记 + 空闲链表**：
   - 优点：实现简单，合并相邻空闲块容易，内存利用率高。
   - 缺点：分配和释放时间复杂度为 O(n)，在并发环境下需要全局锁。

2. **差距分配（Buddy System）**：
   - 优点：分配和释放时间复杂度为 O(log n)，合并操作简单。
   - 缺点：可能产生内部碎片，不适合大小差异较大的分配请求。

3. **位图分配**：
   - 优点：内存开销小，适合固定大小的块分配。
   - 缺点：不适合变长分配，查找空闲块效率低。

4. **Slab 分配**：
   - 优点：针对特定大小的对象分配效率高，减少碎片。
   - 缺点：需要预定义大小类别，不适合通用分配。

5. **分离空闲列表（Segregated Free Lists）**：
   - 优点：针对不同大小的分配请求使用不同的空闲列表，提高分配效率。
   - 缺点：实现复杂，可能需要多个锁。

#### 3.1.2 推荐策略

**选择：边界标记 + 分离空闲列表 + 全局锁**

理由：
1. **通用性**：能够处理各种大小的分配请求，适合通用共享内存管理。
2. **实现复杂度**：相比纯分离空闲列表，实现相对简单，同时保持了较好的性能。
3. **内存利用率**：边界标记允许高效的合并操作，减少外部碎片。
4. **并发控制**：使用全局锁简化并发控制，在大多数应用场景下性能足够。

### 3.2 内存块结构

#### 3.2.1 块头设计

```c
struct spm_ip_block_header {
    uint64_t size;        // 块大小（包括头和尾）
    uint32_t flags;       // 块标志位（0=空闲，1=已分配）
    uint32_t checksum;    // 校验和，用于检测数据损坏
    uint64_t prev_offset; // 前一个块的偏移（用于双向链表）
    uint64_t next_offset; // 后一个块的偏移（用于双向链表）
};
```

#### 3.2.2 块尾设计

```c
struct spm_ip_block_footer {
    uint64_t size;        // 块大小（与头中的size相同，用于反向遍历）
    uint32_t flags;       // 块标志位（与头中的flags相同）
    uint32_t checksum;    // 校验和，用于检测数据损坏
};
```

#### 3.2.3 内存块完整结构

```
+------------------+
|   Block Header   |
|   (24 bytes)     |
+------------------+
|                  |
|   Data Area      |
|   (size - 48)    |
|                  |
+------------------+
|   Block Footer   |
|   (24 bytes)     |
+------------------+
```

### 3.3 分离空闲列表设计

#### 3.3.1 大小类别划分

将分配请求按大小划分为多个类别，每个类别维护一个空闲链表：

```c
#define SPM_IP_SIZE_CLASSES 8

const size_t size_class_limits[SPM_IP_SIZE_CLASSES] = {
    64,     // 类别 0: <= 64 字节
    256,    // 类别 1: <= 256 字节
    1024,   // 类别 2: <= 1KB
    4096,   // 类别 3: <= 4KB
    16384,  // 类别 4: <= 16KB
    65536,  // 类别 5: <= 64KB
    262144, // 类别 6: <= 256KB
    SIZE_MAX // 类别 7: > 256KB
};
```

#### 3.3.2 空闲链表节点

空闲块通过块头中的 `prev_offset` 和 `next_offset` 字段形成双向链表。每个大小类别维护一个链表头，存储在元数据区域：

```c
struct spm_ip_free_list {
    uint64_t head_offset;  // 链表头节点偏移
    uint64_t tail_offset;  // 链表尾节点偏移
    uint32_t count;        // 链表中空闲块数量
    uint32_t reserved;     // 保留字段，用于对齐
};
```

### 3.4 分配算法

#### 3.4.1 分配伪代码

```c
spm_ip_error_t spm_ip_allocate(spm_ip_shm_mgr_t* mgr, size_t size, void** address) {
    // 1. 计算实际需要的块大小（包括头和尾）
    size_t actual_size = size + sizeof(struct spm_ip_block_header) + 
                         sizeof(struct spm_ip_block_footer);
    
    // 2. 对齐到最小分配粒度
    actual_size = ALIGN_UP(actual_size, SPM_IP_MIN_ALLOC_GRANULARITY);
    
    // 3. 确定大小类别
    int size_class = find_size_class(actual_size);
    
    // 4. 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 5. 尝试从对应大小类别的空闲链表中分配
    struct spm_ip_block_header* block = allocate_from_free_list(mgr, size_class, actual_size);
    
    // 6. 如果没有合适的块，尝试从更大的类别中分配
    if (block == NULL) {
        for (int i = size_class + 1; i < SPM_IP_SIZE_CLASSES; i++) {
            block = allocate_from_free_list(mgr, i, actual_size);
            if (block != NULL) {
                break;
            }
        }
    }
    
    // 7. 如果仍然没有合适的块，尝试分割大块
    if (block == NULL) {
        block = allocate_and_split(mgr, actual_size);
    }
    
    // 8. 如果分配失败，释放锁并返回错误
    if (block == NULL) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;
    }
    
    // 9. 更新块头信息
    block->flags = SPM_IP_BLOCK_ALLOCATED;
    block->checksum = calculate_checksum(block);
    
    // 10. 更新块尾信息
    struct spm_ip_block_footer* footer = get_block_footer(block);
    footer->size = block->size;
    footer->flags = block->flags;
    footer->checksum = calculate_checksum(footer);
    
    // 11. 更新元数据
    mgr->metadata->free_size -= block->size;
    mgr->metadata->allocated_size += block->size;
    mgr->metadata->alloc_count++;
    
    // 12. 释放全局锁
    spm_ip_global_unlock(mgr);
    
    // 13. 返回数据区域地址
    *address = (void*)((uintptr_t)block + sizeof(struct spm_ip_block_header));
    return SPM_IP_SUCCESS;
}
```

#### 3.4.2 从空闲链表分配伪代码

```c
struct spm_ip_block_header* allocate_from_free_list(spm_ip_shm_mgr_t* mgr, 
                                                   int size_class, 
                                                   size_t size) {
    struct spm_ip_free_list* free_list = &mgr->free_lists[size_class];
    
    // 遍历空闲链表，寻找第一个足够大的块
    uint64_t current_offset = free_list->head_offset;
    while (current_offset != 0) {
        struct spm_ip_block_header* block = 
            (struct spm_ip_block_header*)offset_to_ptr(mgr, current_offset);
        
        // 验证块完整性
        if (!validate_block(block)) {
            // 块损坏，从链表中移除并继续
            remove_from_free_list(mgr, size_class, block);
            current_offset = block->next_offset;
            continue;
        }
        
        // 检查块是否足够大
        if (block->size >= size) {
            // 从空闲链表中移除该块
            remove_from_free_list(mgr, size_class, block);
            
            // 检查是否需要分割
            if (block->size >= size + SPM_IP_MIN_BLOCK_SIZE) {
                split_block(mgr, block, size);
            }
            
            return block;
        }
        
        current_offset = block->next_offset;
    }
    
    return NULL;
}
```

### 3.5 释放算法

#### 3.5.1 释放伪代码

```c
spm_ip_error_t spm_ip_deallocate(spm_ip_shm_mgr_t* mgr, void* address) {
    // 1. 计算块头地址
    struct spm_ip_block_header* block = 
        (struct spm_ip_block_header*)((uintptr_t)address - sizeof(struct spm_ip_block_header));
    
    // 2. 验证块完整性
    if (!validate_block(block)) {
        return SPM_IP_FAILED;
    }
    
    // 3. 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 4. 检查块是否已分配
    if (block->flags != SPM_IP_BLOCK_ALLOCATED) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;
    }
    
    // 5. 标记块为空闲
    block->flags = SPM_IP_BLOCK_FREE;
    block->checksum = calculate_checksum(block);
    
    // 6. 更新块尾
    struct spm_ip_block_footer* footer = get_block_footer(block);
    footer->flags = SPM_IP_BLOCK_FREE;
    footer->checksum = calculate_checksum(footer);
    
    // 7. 尝试与前一个块合并
    struct spm_ip_block_header* prev_block = get_previous_block(mgr, block);
    if (prev_block != NULL && prev_block->flags == SPM_IP_BLOCK_FREE) {
        block = coalesce_blocks(mgr, prev_block, block);
    }
    
    // 8. 尝试与后一个块合并
    struct spm_ip_block_header* next_block = get_next_block(mgr, block);
    if (next_block != NULL && next_block->flags == SPM_IP_BLOCK_FREE) {
        block = coalesce_blocks(mgr, block, next_block);
    }
    
    // 9. 将合并后的块添加到适当的空闲链表
    int size_class = find_size_class(block->size);
    add_to_free_list(mgr, size_class, block);
    
    // 10. 更新元数据
    mgr->metadata->free_size += block->size;
    mgr->metadata->allocated_size -= block->size;
    mgr->metadata->alloc_count--;
    
    // 11. 释放全局锁
    spm_ip_global_unlock(mgr);
    
    return SPM_IP_SUCCESS;
}
```

#### 3.5.2 块合并伪代码

```c
struct spm_ip_block_header* coalesce_blocks(spm_ip_shm_mgr_t* mgr, 
                                           struct spm_ip_block_header* first, 
                                           struct spm_ip_block_header* second) {
    // 1. 从空闲链表中移除两个块
    int first_size_class = find_size_class(first->size);
    int second_size_class = find_size_class(second->size);
    
    remove_from_free_list(mgr, first_size_class, first);
    remove_from_free_list(mgr, second_size_class, second);
    
    // 2. 计算合并后的大小
    size_t new_size = first->size + second->size;
    
    // 3. 更新第一个块的信息
    first->size = new_size;
    first->checksum = calculate_checksum(first);
    
    // 4. 更新新的块尾（使用第二个块的尾位置）
    struct spm_ip_block_footer* footer = get_block_footer(second);
    footer->size = new_size;
    footer->flags = SPM_IP_BLOCK_FREE;
    footer->checksum = calculate_checksum(footer);
    
    // 5. 更新链表指针
    first->next_offset = second->next_offset;
    if (second->next_offset != 0) {
        struct spm_ip_block_header* next = 
            (struct spm_ip_block_header*)offset_to_ptr(mgr, second->next_offset);
        next->prev_offset = ptr_to_offset(mgr, first);
    }
    
    return first;
}
```

### 3.6 对齐策略与最小分配粒度

#### 3.6.1 对齐策略

为了确保内存访问效率，所有分配的内存都按照以下对齐规则处理：

1. **最小对齐**：8 字节对齐，满足大多数 64 位系统的需求。
2. **大块对齐**：对于大于 4KB 的分配，按照系统页面大小对齐。
3. **特殊对齐**：如果用户请求特定对齐，可以向上取整到最接近的满足对齐要求的地址。

#### 3.6.2 最小分配粒度

最小分配粒度设置为 64 字节，基于以下考虑：

1. **内存效率**：避免过多的小块分配导致碎片。
2. **元数据开销**：块头和块尾共 48 字节，最小分配 64 字节确保数据区域至少有 16 字节。
3. **性能考虑**：减少小块分配数量，提高分配和释放效率。

### 3.7 内存分配器元数据布局

内存分配器的元数据存储在共享内存的元数据区域，包括：

1. **分离空闲列表数组**：每个大小类别的链表头信息。
2. **大块分配记录**：用于跟踪大于 256KB 的特殊分配。

```c
struct spm_ip_allocator_metadata {
    struct spm_ip_free_list free_lists[SPM_IP_SIZE_CLASSES];  // 分离空闲列表
    uint64_t large_allocs_offset;  // 大块分配记录偏移
    uint32_t large_alloc_count;    // 大块分配数量
    uint32_t reserved;             // 保留字段
};
```

## 4. 名称到偏移 (name -> offset) 索引设计

### 4.1 索引数据结构选择

#### 4.1.1 数据结构比较

1. **线性搜索表**：
   - 优点：实现简单，无额外内存开销。
   - 缺点：查找效率低，O(n) 时间复杂度。

2. **二叉搜索树**：
   - 优点：查找效率高，O(log n) 时间复杂度。
   - 缺点：实现复杂，需要平衡操作，内存开销大。

3. **哈希表（开链法）**：
   - 优点：平均查找效率高，O(1) 时间复杂度，实现相对简单。
   - 缺点：最坏情况下 O(n) 时间复杂度，需要处理冲突。

4. **哈希表（开放地址法）**：
   - 优点：内存连续，缓存友好，无指针开销。
   - 缺点：删除操作复杂，容易产生聚集。

5. **可扩展哈希**：
   - 优点：动态扩展，保持高效查找。
   - 缺点：实现复杂，需要额外的间接层。

#### 4.1.2 推荐选择

**选择：哈希表（开链法）**

理由：
1. **性能**：平均情况下提供 O(1) 的查找效率，适合名称索引场景。
2. **实现复杂度**：相比可扩展哈希，实现相对简单。
3. **内存效率**：只在冲突时才分配额外节点，内存利用率高。
4. **扩展性**：通过动态调整桶数量，可以保持高效性能。

### 4.2 哈希表设计

#### 4.2.1 哈希桶结构

```c
struct spm_ip_hash_bucket {
    uint64_t head_offset;  // 链表头节点偏移
    uint32_t count;        // 链表中节点数量
    uint32_t lock;         // 桶锁（用于并发控制）
};
```

#### 4.2.2 哈希节点结构

```c
struct spm_ip_hash_node {
    uint64_t next_offset;  // 链表中下一个节点偏移
    uint32_t name_length;  // 名称长度
    uint32_t checksum;     // 校验和
    uint64_t data_offset;  // 数据偏移
    char name[1];          // 名称字符串（变长）
};
```

#### 4.2.3 哈希表结构

```c
struct spm_ip_name_index {
    uint32_t bucket_count;     // 哈希桶数量
    uint32_t node_count;       // 节点总数
    uint32_t capacity;         // 最大容量
    uint32_t load_factor;      // 负载因子（百分比）
    uint64_t buckets_offset;   // 哈希桶数组偏移
    uint64_t nodes_offset;     // 节点存储区域偏移
    uint64_t free_nodes_head;  // 空闲节点链表头
};
```

### 4.3 哈希函数选择

选择 FNV-1a 哈希函数，理由如下：

1. **分布均匀**：提供良好的哈希分布，减少冲突。
2. **计算简单**：计算速度快，适合频繁调用。
3. **跨平台一致性**：在不同平台上产生相同的哈希值。

```c
uint32_t spm_ip_hash_name(const char* name, size_t length) {
    uint32_t hash = 2166136261u;  // FNV offset basis
    
    for (size_t i = 0; i < length; i++) {
        hash ^= (uint8_t)name[i];
        hash *= 16777619u;        // FNV prime
    }
    
    return hash;
}
```

### 4.4 插入算法

#### 4.4.1 插入伪代码

```c
spm_ip_error_t spm_ip_name_index_insert(spm_ip_shm_mgr_t* mgr, 
                                       const char* name, 
                                       uint64_t data_offset) {
    // 1. 计算名称长度和哈希值
    size_t name_length = strlen(name);
    uint32_t hash = spm_ip_hash_name(name, name_length);
    
    // 2. 计算桶索引
    uint32_t bucket_index = hash % mgr->name_index->bucket_count;
    
    // 3. 获取桶锁
    spm_ip_bucket_lock(mgr, bucket_index);
    
    // 4. 检查是否已存在相同名称
    if (spm_ip_name_index_find_in_bucket(mgr, bucket_index, name, name_length) != NULL) {
        spm_ip_bucket_unlock(mgr, bucket_index);
        return SPM_IP_FAILED;  // 名称已存在
    }
    
    // 5. 检查是否需要扩展哈希表
    if (mgr->name_index->node_count >= mgr->name_index->capacity * mgr->name_index->load_factor / 100) {
        // 释放桶锁以避免死锁
        spm_ip_bucket_unlock(mgr, bucket_index);
        
        // 获取全局锁
        spm_ip_global_lock(mgr);
        
        // 再次检查是否需要扩展（可能在等待锁时其他线程已经扩展）
        if (mgr->name_index->node_count >= mgr->name_index->capacity * mgr->name_index->load_factor / 100) {
            spm_ip_name_index_expand(mgr);
        }
        
        // 释放全局锁
        spm_ip_global_unlock(mgr);
        
        // 重新计算桶索引（因为桶数量可能已改变）
        bucket_index = hash % mgr->name_index->bucket_count;
        
        // 重新获取桶锁
        spm_ip_bucket_lock(mgr, bucket_index);
    }
    
    // 6. 分配新节点
    size_t node_size = sizeof(struct spm_ip_hash_node) + name_length;
    struct spm_ip_hash_node* node = spm_ip_allocate_node(mgr, node_size);
    
    if (node == NULL) {
        spm_ip_bucket_unlock(mgr, bucket_index);
        return SPM_IP_FAILED;  // 分配失败
    }
    
    // 7. 初始化节点
    node->next_offset = 0;
    node->name_length = name_length;
    node->data_offset = data_offset;
    memcpy(node->name, name, name_length);
    node->checksum = calculate_node_checksum(node);
    
    // 8. 将节点插入到桶链表中
    struct spm_ip_hash_bucket* bucket = &mgr->name_index->buckets[bucket_index];
    node->next_offset = bucket->head_offset;
    bucket->head_offset = ptr_to_offset(mgr, node);
    bucket->count++;
    
    // 9. 更新索引统计
    mgr->name_index->node_count++;
    
    // 10. 释放桶锁
    spm_ip_bucket_unlock(mgr, bucket_index);
    
    return SPM_IP_SUCCESS;
}
```

### 4.5 查找算法

#### 4.5.1 查找伪代码

```c
spm_ip_error_t spm_ip_name_index_find(spm_ip_shm_mgr_t* mgr, 
                                     const char* name, 
                                     uint64_t* data_offset) {
    // 1. 计算名称长度和哈希值
    size_t name_length = strlen(name);
    uint32_t hash = spm_ip_hash_name(name, name_length);
    
    // 2. 计算桶索引
    uint32_t bucket_index = hash % mgr->name_index->bucket_count;
    
    // 3. 获取桶锁（读锁）
    spm_ip_bucket_lock_shared(mgr, bucket_index);
    
    // 4. 在桶链表中查找
    struct spm_ip_hash_node* node = 
        spm_ip_name_index_find_in_bucket(mgr, bucket_index, name, name_length);
    
    // 5. 释放桶锁
    spm_ip_bucket_unlock_shared(mgr, bucket_index);
    
    // 6. 返回结果
    if (node != NULL) {
        *data_offset = node->data_offset;
        return SPM_IP_SUCCESS;
    } else {
        return SPM_IP_FAILED;
    }
}
```

#### 4.5.2 桶内查找伪代码

```c
struct spm_ip_hash_node* spm_ip_name_index_find_in_bucket(spm_ip_shm_mgr_t* mgr, 
                                                          uint32_t bucket_index, 
                                                          const char* name, 
                                                          size_t name_length) {
    struct spm_ip_hash_bucket* bucket = &mgr->name_index->buckets[bucket_index];
    uint64_t current_offset = bucket->head_offset;
    
    while (current_offset != 0) {
        struct spm_ip_hash_node* node = 
            (struct spm_ip_hash_node*)offset_to_ptr(mgr, current_offset);
        
        // 验证节点完整性
        if (!validate_hash_node(node)) {
            // 节点损坏，从链表中移除并继续
            remove_node_from_bucket(mgr, bucket_index, node);
            current_offset = node->next_offset;
            continue;
        }
        
        // 检查名称是否匹配
        if (node->name_length == name_length && 
            memcmp(node->name, name, name_length) == 0) {
            return node;
        }
        
        current_offset = node->next_offset;
    }
    
    return NULL;
}
```

### 4.6 删除算法

#### 4.6.1 删除伪代码

```c
spm_ip_error_t spm_ip_name_index_remove(spm_ip_shm_mgr_t* mgr, const char* name) {
    // 1. 计算名称长度和哈希值
    size_t name_length = strlen(name);
    uint32_t hash = spm_ip_hash_name(name, name_length);
    
    // 2. 计算桶索引
    uint32_t bucket_index = hash % mgr->name_index->bucket_count;
    
    // 3. 获取桶锁
    spm_ip_bucket_lock(mgr, bucket_index);
    
    // 4. 在桶链表中查找并删除节点
    struct spm_ip_hash_bucket* bucket = &mgr->name_index->buckets[bucket_index];
    uint64_t prev_offset = 0;
    uint64_t current_offset = bucket->head_offset;
    
    while (current_offset != 0) {
        struct spm_ip_hash_node* node = 
            (struct spm_ip_hash_node*)offset_to_ptr(mgr, current_offset);
        
        // 保存下一个节点偏移，以防当前节点被删除
        uint64_t next_offset = node->next_offset;
        
        // 验证节点完整性
        if (!validate_hash_node(node)) {
            // 节点损坏，从链表中移除并继续
            if (prev_offset == 0) {
                bucket->head_offset = next_offset;
            } else {
                struct spm_ip_hash_node* prev_node = 
                    (struct spm_ip_hash_node*)offset_to_ptr(mgr, prev_offset);
                prev_node->next_offset = next_offset;
            }
            bucket->count--;
            mgr->name_index->node_count--;
            
            // 释放损坏的节点
            spm_ip_free_node(mgr, node);
            
            current_offset = next_offset;
            continue;
        }
        
        // 检查名称是否匹配
        if (node->name_length == name_length && 
            memcmp(node->name, name, name_length) == 0) {
            // 从链表中移除节点
            if (prev_offset == 0) {
                bucket->head_offset = next_offset;
            } else {
                struct spm_ip_hash_node* prev_node = 
                    (struct spm_ip_hash_node*)offset_to_ptr(mgr, prev_offset);
                prev_node->next_offset = next_offset;
            }
            
            bucket->count--;
            mgr->name_index->node_count--;
            
            // 释放节点
            spm_ip_free_node(mgr, node);
            
            // 释放桶锁
            spm_ip_bucket_unlock(mgr, bucket_index);
            
            return SPM_IP_SUCCESS;
        }
        
        prev_offset = current_offset;
        current_offset = next_offset;
    }
    
    // 5. 未找到匹配的名称，释放桶锁并返回错误
    spm_ip_bucket_unlock(mgr, bucket_index);
    return SPM_IP_FAILED;
}
```

### 4.7 哈希表扩展

#### 4.7.1 扩展策略

当哈希表的负载因子（节点数量/容量）超过阈值（默认为 75%）时，进行扩展：

1. **双倍扩容**：将桶数量增加一倍，以保持良好的哈希分布。
2. **渐进式重哈希**：为避免一次性重哈希所有节点导致的长时间锁住，采用渐进式重哈希策略。

#### 4.7.2 扩展伪代码

```c
void spm_ip_name_index_expand(spm_ip_shm_mgr_t* mgr) {
    struct spm_ip_name_index* index = mgr->name_index;
    
    // 1. 计算新的桶数量
    uint32_t new_bucket_count = index->bucket_count * 2;
    
    // 2. 分配新的桶数组
    size_t new_buckets_size = new_bucket_count * sizeof(struct spm_ip_hash_bucket);
    struct spm_ip_hash_bucket* new_buckets = 
        (struct spm_ip_hash_bucket*)spm_ip_allocate_metadata(mgr, new_buckets_size);
    
    if (new_buckets == NULL) {
        return;  // 分配失败，暂时不扩展
    }
    
    // 3. 初始化新的桶数组
    for (uint32_t i = 0; i < new_bucket_count; i++) {
        new_buckets[i].head_offset = 0;
        new_buckets[i].count = 0;
        new_buckets[i].lock = 0;
    }
    
    // 4. 重哈希所有节点
    for (uint32_t i = 0; i < index->bucket_count; i++) {
        struct spm_ip_hash_bucket* old_bucket = &index->buckets[i];
        uint64_t current_offset = old_bucket->head_offset;
        
        while (current_offset != 0) {
            struct spm_ip_hash_node* node = 
                (struct spm_ip_hash_node*)offset_to_ptr(mgr, current_offset);
            
            // 保存下一个节点偏移
            uint64_t next_offset = node->next_offset;
            
            // 计算新的桶索引
            uint32_t hash = spm_ip_hash_name(node->name, node->name_length);
            uint32_t new_bucket_index = hash % new_bucket_count;
            
            // 将节点添加到新的桶中
            struct spm_ip_hash_bucket* new_bucket = &new_buckets[new_bucket_index];
            node->next_offset = new_bucket->head_offset;
            new_bucket->head_offset = current_offset;
            new_bucket->count++;
            
            current_offset = next_offset;
        }
    }
    
    // 5. 释放旧的桶数组
    spm_ip_free_metadata(mgr, index->buckets);
    
    // 6. 更新索引信息
    index->buckets = new_buckets;
    index->bucket_count = new_bucket_count;
    index->capacity = new_bucket_count * 4;  // 假设平均链表长度为4
    
    // 7. 更新元数据
    mgr->metadata->name_bucket_count = new_bucket_count;
    mgr->metadata->name_index_capacity = index->capacity;
}
```

### 4.8 并发访问控制策略

#### 4.8.1 锁策略

1. **桶级锁**：每个哈希桶有自己的锁，减少锁竞争。
2. **读写锁**：查找操作使用读锁（共享锁），插入和删除操作使用写锁（排他锁）。
3. **全局锁**：哈希表扩展时使用全局锁，确保一致性。

#### 4.8.2 锁实现

```c
// 桶锁实现（使用原子操作）
void spm_ip_bucket_lock(spm_ip_shm_mgr_t* mgr, uint32_t bucket_index) {
    struct spm_ip_hash_bucket* bucket = &mgr->name_index->buckets[bucket_index];
    
    // 使用原子交换实现自旋锁
    while (atomic_exchange(&bucket->lock, 1) != 0) {
        // 可选：加入适当的退让策略，避免CPU过度占用
#ifdef _WIN32
        YieldProcessor();
#else
        sched_yield();
#endif
    }
}

void spm_ip_bucket_unlock(spm_ip_shm_mgr_t* mgr, uint32_t bucket_index) {
    struct spm_ip_hash_bucket* bucket = &mgr->name_index->buckets[bucket_index];
    atomic_store(&bucket->lock, 0);
}

// 读写锁实现（简化版，使用计数器）
void spm_ip_bucket_lock_shared(spm_ip_shm_mgr_t* mgr, uint32_t bucket_index) {
    struct spm_ip_hash_bucket* bucket = &mgr->name_index->buckets[bucket_index];
    uint32_t lock_value;
    
    do {
        // 等待写锁释放
        do {
            lock_value = atomic_load(&bucket->lock);
        } while ((lock_value & 0x80000000) != 0);
        
        // 尝试增加读计数
    } while (!atomic_compare_exchange_weak(&bucket->lock, &lock_value, lock_value + 1));
}

void spm_ip_bucket_unlock_shared(spm_ip_shm_mgr_t* mgr, uint32_t bucket_index) {
    struct spm_ip_hash_bucket* bucket = &mgr->name_index->buckets[bucket_index];
    atomic_fetch_sub(&bucket->lock, 1);
}
```

### 4.9 名称冲突处理

1. **名称长度限制**：最大名称长度限制为 255 字节，以避免过长的名称影响性能。
2. **冲突解决**：使用链地址法处理哈希冲突，冲突的节点存储在同一个桶的链表中。
3. **名称规范化**：在存储和查找前对名称进行规范化处理（如去除前后空格、统一大小写等），以避免因格式差异导致的重复。

### 4.10 索引扩展策略

1. **触发条件**：当节点数量超过容量的 75% 时触发扩展。
2. **扩展幅度**：每次扩展将桶数量增加一倍。
3. **渐进式重哈希**：为避免长时间锁住整个哈希表，可以采用渐进式重哈希策略：
   - 维护新旧两个桶数组
   - 每次访问时重哈希一部分节点
   - 逐渐将所有节点迁移到新桶数组
   - 完成后释放旧桶数组

## 5. 地址/偏移转换方案

### 5.1 基址 + 偏移方式

#### 5.1.1 设计选择

使用基址 + 偏移的方式而非绝对指针，原因如下：

1. **跨进程兼容性**：不同进程中同一共享内存区域可能映射到不同的虚拟地址。
2. **持久化**：偏移量在共享内存中持久化，而绝对指针在进程重启后无效。
3. **安全性**：避免指针 dangling 问题，减少内存访问错误。
4. **平台无关性**：不同平台可能有不同的指针大小和表示方式。

#### 5.1.2 基址存储

每个共享内存管理器维护一个基址，表示共享内存区域在当前进程中的映射起始地址：

```c
struct spm_ip_shm_mgr {
    void* base_address;        // 共享内存基址
    size_t size;               // 共享内存大小
    int fd;                    // 共享内存文件描述符（POSIX）或句柄（Windows）
    struct spm_ip_metadata_header* metadata;  // 元数据头指针
    // ... 其他字段
};
```

### 5.2 地址转换算法

#### 5.2.1 偏移转地址

```c
spm_ip_error_t spm_ip_get_address_from_offset(spm_ip_shm_mgr_t* mgr, 
                                              const spm_ip_shm_offset_t offset, 
                                              void** address) {
    // 1. 检查偏移有效性
    if (offset >= mgr->size) {
        return SPM_IP_FAILED;  // 偏移超出范围
    }
    
    // 2. 计算地址
    *address = (void*)((uintptr_t)mgr->base_address + offset);
    
    // 3. 检查地址对齐（可选）
    if ((uintptr_t)*address % SPM_IP_MIN_ALIGNMENT != 0) {
        return SPM_IP_FAILED;  // 地址未对齐
    }
    
    return SPM_IP_SUCCESS;
}
```

#### 5.2.2 地址转偏移

```c
spm_ip_error_t spm_ip_get_offset_from_address(spm_ip_shm_mgr_t* mgr, 
                                             const void* address, 
                                             spm_ip_shm_offset_t* offset) {
    // 1. 检查地址是否在共享内存范围内
    if (address < mgr->base_address || 
        address >= (void*)((uintptr_t)mgr->base_address + mgr->size)) {
        return SPM_IP_FAILED;  // 地址超出范围
    }
    
    // 2. 计算偏移
    *offset = (spm_ip_shm_offset_t)((uintptr_t)address - (uintptr_t)mgr->base_address);
    
    // 3. 检查偏移对齐（可选）
    if (*offset % SPM_IP_MIN_ALIGNMENT != 0) {
        return SPM_IP_FAILED;  // 偏移未对齐
    }
    
    return SPM_IP_SUCCESS;
}
```

### 5.3 边界检查行为

#### 5.3.1 偏移范围检查

1. **最小偏移**：必须大于或等于元数据区域大小（由 [`spm_ip_get_metadata_size()`](include/spm_ip_shm.h:61) 返回）。
2. **最大偏移**：必须小于共享内存总大小。
3. **对齐检查**：偏移必须按照最小对齐粒度（8字节）对齐。

#### 5.3.2 地址范围检查

1. **最小地址**：必须大于或等于基址加上元数据区域大小。
2. **最大地址**：必须小于基址加上共享内存总大小。
3. **对齐检查**：地址必须按照最小对齐粒度（8字节）对齐。

### 5.4 特殊地址处理

#### 5.4.1 零偏移/NULL地址

零偏移和 NULL 地址被保留用于特殊目的：

1. **零偏移**：表示无效或未设置的偏移。
2. **NULL 地址**：表示无效或未设置的地址。

#### 5.4.2 元数据区域访问

元数据区域（从偏移 0 开始）只能通过管理器内部函数访问，不对外暴露地址转换接口。

## 6. 命名同步原语实现方案

### 6.1 同步原语类型分析

头文件定义了三种同步原语类型：

1. **[`spm_ip_mutex_t`](include/spm_ip_shm.h:29)**：互斥锁，用于保护临界区。
2. **[`spm_ip_semaphore_t`](include/spm_ip_shm.h:30)**：信号量，用于资源计数。
3. **[`spm_ip_condition_t`](include/spm_ip_shm.h:31)**：条件变量，用于线程间通知。

### 6.2 实现选项比较

#### 6.2.1 选项 A：使用 OS 命名对象

**POSIX 实现**：
- Mutex：使用 `pthread_mutexattr_setpshared()` 设置 `PTHREAD_PROCESS_SHARED` 属性。
- Semaphore：使用 `sem_open()` 创建命名信号量。
- Condition：使用 `pthread_condattr_setpshared()` 设置 `PTHREAD_PROCESS_SHARED` 属性。

**Windows 实现**：
- Mutex：使用 `CreateMutex()` 创建命名互斥体。
- Semaphore：使用 `CreateSemaphore()` 创建命名信号量。
- Condition：使用 `CreateEvent()` 创建命名事件。

**优点**：
1. 利用操作系统原生实现，可靠性高。
2. 性能通常较好，尤其是内核级别的实现。
3. 支持进程间同步，无需额外实现。

**缺点**：
1. 跨平台差异大，抽象层复杂。
2. 命名规则和限制不同（如 Windows 全局命名需要 "Global\" 前缀）。
3. 资源清理复杂，可能导致资源泄漏。

#### 6.2.2 选项 B：用户态同步结构

**实现方式**：
- 基于原子操作和 futex（Linux）或 WaitOnAddress（Windows）。
- 在共享内存中实现完整的同步结构。

**优点**：
1. 跨平台一致性更好，可以统一实现。
2. 不依赖操作系统命名空间，命名规则更灵活。
3. 资源管理更简单，随共享内存自动清理。

**缺点**：
1. 实现复杂，需要处理多种边界情况。
2. 性能可能不如操作系统原生实现。
3. 在某些平台上可能需要回退到系统调用。

#### 6.2.3 推荐选择

**选择：混合方案**

对于不同类型的同步原语，采用不同的实现策略：

1. **Mutex**：使用用户态实现（选项 B），因为互斥锁通常是高频操作，用户态实现可以减少系统调用开销。
2. **Semaphore**：使用 OS 命名对象（选项 A），因为信号量通常涉及进程间资源计数，需要内核支持。
3. **Condition**：使用 OS 命名对象（选项 A），因为条件变量的等待/通知机制需要内核支持。

这种混合方案结合了两种选项的优点，在性能和功能之间取得平衡。

### 6.3 Mutex 实现

#### 6.3.1 用户态 Mutex 结构

```c
struct spm_ip_mutex {
    uint32_t lock;          // 锁状态（0=未锁定，1=锁定）
    uint32_t owner_pid;     // 锁拥有者进程ID
    uint32_t lock_count;     // 锁计数（用于递归锁）
    uint32_t waiter_count;  // 等待者数量
    uint64_t name_offset;   // 名称字符串偏移
};
```

#### 6.3.2 Mutex 锁定算法

```c
spm_ip_error_t spm_ip_mutex_lock(spm_ip_mutex_t* mutex) {
    uint32_t current_pid = get_current_process_id();
    
    // 1. 快速路径：尝试获取锁
    uint32_t expected = 0;
    if (atomic_compare_exchange_weak(&mutex->lock, &expected, 1)) {
        // 成功获取锁
        mutex->owner_pid = current_pid;
        mutex->lock_count = 1;
        return SPM_IP_SUCCESS;
    }
    
    // 2. 检查是否为递归锁
    if (mutex->owner_pid == current_pid) {
        if (mutex->lock_count < UINT32_MAX) {
            mutex->lock_count++;
            return SPM_IP_SUCCESS;
        } else {
            return SPM_IP_FAILED;  // 递归锁计数溢出
        }
    }
    
    // 3. 慢速路径：锁已被其他进程持有，需要等待
    atomic_fetch_add(&mutex->waiter_count, 1);
    
    while (true) {
        // 检查锁是否可用
        expected = 0;
        if (atomic_compare_exchange_weak(&mutex->lock, &expected, 1)) {
            // 成功获取锁
            atomic_fetch_sub(&mutex->waiter_count, 1);
            mutex->owner_pid = current_pid;
            mutex->lock_count = 1;
            return SPM_IP_SUCCESS;
        }
        
        // 使用平台特定的等待机制
#ifdef __linux__
        // Linux: 使用 futex
        syscall(SYS_futex, &mutex->lock, FUTEX_WAIT, 1, NULL, NULL, 0);
#elif defined(_WIN32)
        // Windows: 使用 WaitOnAddress
        WaitOnAddress(&mutex->lock, &(uint32_t){1}, sizeof(uint32_t), INFINITE);
#else
        // 其他平台: 使用简单的自旋 + 退让
        for (int i = 0; i < 1000; i++) {
            if (atomic_load(&mutex->lock) == 0) {
                break;
            }
#ifdef _WIN32
            YieldProcessor();
#else
            sched_yield();
#endif
        }
#endif
    }
}
```

#### 6.3.3 Mutex 解锁算法

```c
spm_ip_error_t spm_ip_mutex_unlock(spm_ip_mutex_t* mutex) {
    uint32_t current_pid = get_current_process_id();
    
    // 1. 检查锁所有权
    if (mutex->owner_pid != current_pid) {
        return SPM_IP_FAILED;  // 不是锁的拥有者
    }
    
    // 2. 处理递归锁
    if (mutex->lock_count > 1) {
        mutex->lock_count--;
        return SPM_IP_SUCCESS;
    }
    
    // 3. 释放锁
    mutex->owner_pid = 0;
    mutex->lock_count = 0;
    
    // 4. 原子地释放锁并检查是否有等待者
    uint32_t prev_waiter_count = atomic_fetch_sub(&mutex->waiter_count, 1);
    
    // 原子地释放锁
    if (atomic_exchange(&mutex->lock, 0) == 1) {
        // 如果有等待者，唤醒其中一个
        if (prev_waiter_count > 1) {
#ifdef __linux__
            // Linux: 使用 futex 唤醒
            syscall(SYS_futex, &mutex->lock, FUTEX_WAKE, 1, NULL, NULL, 0);
#elif defined(_WIN32)
            // Windows: 使用 WakeByAddressSingle
            WakeByAddressSingle(&mutex->lock);
#endif
        }
    }
    
    return SPM_IP_SUCCESS;
}
```

### 6.4 Semaphore 实现

#### 6.4.1 OS 命名信号量结构

```c
struct spm_ip_semaphore {
    uint32_t type;           // 类型标识（0=OS命名对象）
    uint32_t init_value;     // 初始值
    uint32_t current_value;  // 当前值（用于快速路径）
    uint32_t padding;        // 填充，用于对齐
    uint64_t name_offset;    // 名称字符串偏移
    union {
        // POSIX 信号量
        struct {
            // 信号量描述符或其他标识符
            int sem_id;
        } posix;
        // Windows 信号量
        struct {
            HANDLE handle;   // 信号量句柄
        } windows;
    } platform;
};
```

#### 6.4.2 Semaphore 等待算法

```c
spm_ip_error_t spm_ip_semaphore_wait(spm_ip_semaphore_t* semaphore) {
    // 1. 快速路径：尝试原子地减少计数值
    uint32_t current_value = atomic_load(&semaphore->current_value);
    while (current_value > 0) {
        if (atomic_compare_exchange_weak(&semaphore->current_value, &current_value, current_value - 1)) {
            return SPM_IP_SUCCESS;  // 成功获取信号量
        }
    }
    
    // 2. 慢速路径：使用OS原语等待
#ifdef __linux__
    // POSIX: 使用 sem_wait
    if (sem_wait(semaphore->platform.posix.sem_id) == 0) {
        atomic_fetch_sub(&semaphore->current_value, 1);
        return SPM_IP_SUCCESS;
    }
#elif defined(_WIN32)
    // Windows: 使用 WaitForSingleObject
    if (WaitForSingleObject(semaphore->platform.windows.handle, INFINITE) == WAIT_OBJECT_0) {
        atomic_fetch_sub(&semaphore->current_value, 1);
        return SPM_IP_SUCCESS;
    }
#endif
    
    return SPM_IP_FAILED;
}
```

#### 6.4.3 Semaphore 发布算法

```c
spm_ip_error_t spm_ip_semaphore_post(spm_ip_semaphore_t* semaphore) {
    // 1. 原子地增加计数值
    uint32_t prev_value = atomic_fetch_add(&semaphore->current_value, 1);
    
    // 2. 使用OS原语发布
#ifdef __linux__
    // POSIX: 使用 sem_post
    if (sem_post(semaphore->platform.posix.sem_id) == 0) {
        return SPM_IP_SUCCESS;
    }
#elif defined(_WIN32)
    // Windows: 使用 ReleaseSemaphore
    if (ReleaseSemaphore(semaphore->platform.windows.handle, 1, NULL)) {
        return SPM_IP_SUCCESS;
    }
#endif
    
    // 回滚计数值
    atomic_fetch_sub(&semaphore->current_value, 1);
    return SPM_IP_FAILED;
}
```

### 6.5 Condition Variable 实现

#### 6.5.1 OS 命名条件变量结构

```c
struct spm_ip_condition {
    uint32_t type;           // 类型标识（0=OS命名对象）
    uint32_t waiter_count;   // 等待者数量
    uint32_t padding1;       // 填充，用于对齐
    uint32_t padding2;       // 填充，用于对齐
    uint64_t name_offset;    // 名称字符串偏移
    union {
        // POSIX 条件变量
        struct {
            pthread_cond_t* cond;  // 条件变量指针
            pthread_mutex_t* mutex; // 关联的互斥锁
        } posix;
        // Windows 事件
        struct {
            HANDLE handle;   // 事件句柄
        } windows;
    } platform;
};
```

#### 6.5.2 Condition 等待算法

```c
spm_ip_error_t spm_ip_condition_wait(spm_ip_condition_t* condition, spm_ip_mutex_t* mutex) {
    // 1. 增加等待者计数
    atomic_fetch_add(&condition->waiter_count, 1);
    
    // 2. 释放互斥锁
    spm_ip_mutex_unlock(mutex);
    
    // 3. 使用OS原语等待
    spm_ip_error_t result = SPM_IP_FAILED;
    
#ifdef __linux__
    // POSIX: 使用 pthread_cond_wait
    if (pthread_cond_wait(condition->platform.posix.cond, condition->platform.posix.mutex) == 0) {
        result = SPM_IP_SUCCESS;
    }
#elif defined(_WIN32)
    // Windows: 使用 WaitForSingleObject
    if (WaitForSingleObject(condition->platform.windows.handle, INFINITE) == WAIT_OBJECT_0) {
        result = SPM_IP_SUCCESS;
    }
#endif
    
    // 4. 重新获取互斥锁
    spm_ip_mutex_lock(mutex);
    
    // 5. 减少等待者计数
    atomic_fetch_sub(&condition->waiter_count, 1);
    
    return result;
}
```

#### 6.5.3 Condition 通知算法

```c
spm_ip_error_t spm_ip_condition_notify_all(spm_ip_condition_t* condition) {
    // 检查是否有等待者
    if (atomic_load(&condition->waiter_count) == 0) {
        return SPM_IP_SUCCESS;  // 没有等待者，无需通知
    }
    
    // 使用OS原语通知所有等待者
#ifdef __linux__
    // POSIX: 使用 pthread_cond_broadcast
    if (pthread_cond_broadcast(condition->platform.posix.cond) == 0) {
        return SPM_IP_SUCCESS;
    }
#elif defined(_WIN32)
    // Windows: 使用 PulseEvent (注意: PulseEvent 有问题，但为了简化示例)
    if (PulseEvent(condition->platform.windows.handle)) {
        return SPM_IP_SUCCESS;
    }
#endif
    
    return SPM_IP_FAILED;
}
```

### 6.6 命名同步对象管理

#### 6.6.1 同步对象目录结构

```c
struct spm_ip_sync_object_dir {
    uint32_t count;          // 同步对象数量
    uint32_t capacity;       // 同步对象容量
    uint64_t entries_offset; // 条目数组偏移
};

struct spm_ip_sync_object_entry {
    uint32_t type;           // 对象类型（0=无效，1=mutex，2=semaphore，3=condition）
    uint32_t name_length;    // 名称长度
    uint64_t object_offset;  // 对象偏移
    char name[1];            // 名称字符串（变长）
};
```

#### 6.6.2 创建命名同步对象

```c
spm_ip_error_t spm_ip_named_sync_object_create(spm_ip_shm_mgr_t* mgr, 
                                               const char* name,
                                               uint32_t type,
                                               void** object) {
    // 1. 检查名称是否已存在
    if (spm_ip_sync_object_find(mgr, name, type, NULL) == SPM_IP_SUCCESS) {
        return SPM_IP_FAILED;  // 名称已存在
    }
    
    // 2. 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 3. 再次检查名称是否已存在（可能在等待锁时其他线程已经创建）
    if (spm_ip_sync_object_find(mgr, name, type, NULL) == SPM_IP_SUCCESS) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;  // 名称已存在
    }
    
    // 4. 分配同步对象
    size_t object_size;
    switch (type) {
        case SPM_IP_SYNC_MUTEX:
            object_size = sizeof(struct spm_ip_mutex);
            break;
        case SPM_IP_SYNC_SEMAPHORE:
            object_size = sizeof(struct spm_ip_semaphore);
            break;
        case SPM_IP_SYNC_CONDITION:
            object_size = sizeof(struct spm_ip_condition);
            break;
        default:
            spm_ip_global_unlock(mgr);
            return SPM_IP_FAILED;
    }
    
    void* sync_object = spm_ip_allocate_sync_object(mgr, object_size);
    if (sync_object == NULL) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;
    }
    
    // 5. 初始化同步对象
    switch (type) {
        case SPM_IP_SYNC_MUTEX:
            init_mutex(mgr, (struct spm_ip_mutex*)sync_object, name);
            break;
        case SPM_IP_SYNC_SEMAPHORE:
            init_semaphore(mgr, (struct spm_ip_semaphore*)sync_object, name, init_val);
            break;
        case SPM_IP_SYNC_CONDITION:
            init_condition(mgr, (struct spm_ip_condition*)sync_object, name);
            break;
    }
    
    // 6. 添加到同步对象目录
    spm_ip_error_t result = spm_ip_sync_object_add_to_dir(mgr, name, type, sync_object);
    
    // 7. 释放全局锁
    spm_ip_global_unlock(mgr);
    
    // 8. 返回结果
    if (result == SPM_IP_SUCCESS) {
        *object = sync_object;
    }
    
    return result;
}
```

#### 6.6.3 查找命名同步对象

```c
spm_ip_error_t spm_ip_named_sync_object_find(spm_ip_shm_mgr_t* mgr, 
                                            const char* name,
                                            uint32_t type,
                                            void** object) {
    // 1. 获取全局共享锁
    spm_ip_global_lock_shared(mgr);
    
    // 2. 在同步对象目录中查找
    struct spm_ip_sync_object_dir* dir = mgr->sync_object_dir;
    struct spm_ip_sync_object_entry* entries = 
        (struct spm_ip_sync_object_entry*)offset_to_ptr(mgr, dir->entries_offset);
    
    for (uint32_t i = 0; i < dir->count; i++) {
        struct spm_ip_sync_object_entry* entry = &entries[i];
        
        // 检查类型和名称是否匹配
        if (entry->type == type && 
            entry->name_length == strlen(name) && 
            memcmp(entry->name, name, entry->name_length) == 0) {
            
            // 找到匹配的对象
            if (object != NULL) {
                *object = offset_to_ptr(mgr, entry->object_offset);
            }
            
            // 释放全局共享锁
            spm_ip_global_unlock_shared(mgr);
            
            return SPM_IP_SUCCESS;
        }
    }
    
    // 3. 未找到匹配的对象，释放全局共享锁并返回错误
    spm_ip_global_unlock_shared(mgr);
    return SPM_IP_FAILED;
}
```

## 7. 并发与一致性

### 7.1 锁策略设计

#### 7.1.1 锁层次结构

为了在多进程并发访问共享内存时确保一致性，设计以下锁层次结构：

1. **全局元数据锁**：保护元数据头和全局数据结构，如空闲链表数组、同步对象目录等。
2. **桶级锁**：保护名称索引的每个哈希桶，减少锁竞争。
3. **块级锁**：保护特定的内存块，用于细粒度的内存操作。
4. **同步对象锁**：每个同步对象自身的锁机制。

#### 7.1.2 锁实现策略

```c
// 全局锁实现
struct spm_ip_global_lock {
    uint32_t lock;           // 锁状态
    uint32_t owner_pid;      // 锁拥有者进程ID
    uint32_t lock_count;     // 锁计数（用于递归锁）
    uint32_t waiter_count;  // 等待者数量
};

// 获取全局锁
void spm_ip_global_lock(spm_ip_shm_mgr_t* mgr) {
    struct spm_ip_global_lock* lock = &mgr->global_lock;
    uint32_t current_pid = get_current_process_id();
    
    // 快速路径：尝试获取锁
    uint32_t expected = 0;
    if (atomic_compare_exchange_weak(&lock->lock, &expected, 1)) {
        lock->owner_pid = current_pid;
        lock->lock_count = 1;
        return;
    }
    
    // 检查是否为递归锁
    if (lock->owner_pid == current_pid) {
        lock->lock_count++;
        return;
    }
    
    // 慢速路径：锁已被其他进程持有，需要等待
    atomic_fetch_add(&lock->waiter_count, 1);
    
    while (true) {
        expected = 0;
        if (atomic_compare_exchange_weak(&lock->lock, &expected, 1)) {
            atomic_fetch_sub(&lock->waiter_count, 1);
            lock->owner_pid = current_pid;
            lock->lock_count = 1;
            return;
        }
        
        // 使用平台特定的等待机制
        platform_specific_wait(&lock->lock, 1);
    }
}

// 释放全局锁
void spm_ip_global_unlock(spm_ip_shm_mgr_t* mgr) {
    struct spm_ip_global_lock* lock = &mgr->global_lock;
    uint32_t current_pid = get_current_process_id();
    
    // 检查锁所有权
    if (lock->owner_pid != current_pid) {
        return;  // 不是锁的拥有者
    }
    
    // 处理递归锁
    if (lock->lock_count > 1) {
        lock->lock_count--;
        return;
    }
    
    // 释放锁
    lock->owner_pid = 0;
    lock->lock_count = 0;
    
    // 原子地释放锁并检查是否有等待者
    uint32_t prev_waiter_count = atomic_fetch_sub(&lock->waiter_count, 1);
    
    // 原子地释放锁
    if (atomic_exchange(&lock->lock, 0) == 1) {
        // 如果有等待者，唤醒其中一个
        if (prev_waiter_count > 1) {
            platform_specific_wake(&lock->lock, 1);
        }
    }
}

// 全局共享锁（读锁）实现
void spm_ip_global_lock_shared(spm_ip_shm_mgr_t* mgr) {
    struct spm_ip_global_lock* lock = &mgr->global_lock;
    uint32_t lock_value;
    
    do {
        // 等待写锁释放
        do {
            lock_value = atomic_load(&lock->lock);
        } while ((lock_value & 0x80000000) != 0);
        
        // 尝试增加读计数
    } while (!atomic_compare_exchange_weak(&lock->lock, &lock_value, lock_value + 1));
}

// 释放全局共享锁
void spm_ip_global_unlock_shared(spm_ip_shm_mgr_t* mgr) {
    struct spm_ip_global_lock* lock = &mgr->global_lock;
    atomic_fetch_sub(&lock->lock, 1);
}
```

### 7.2 事务性更新顺序

为了确保并发操作的一致性，设计以下事务性更新顺序：

#### 7.2.1 内存分配事务

```c
spm_ip_error_t spm_ip_allocate_transaction(spm_ip_shm_mgr_t* mgr, size_t size, void** address) {
    // 1. 计算实际需要的块大小
    size_t actual_size = size + sizeof(struct spm_ip_block_header) + 
                         sizeof(struct spm_ip_block_footer);
    actual_size = ALIGN_UP(actual_size, SPM_IP_MIN_ALLOC_GRANULARITY);
    
    // 2. 确定大小类别
    int size_class = find_size_class(actual_size);
    
    // 3. 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 4. 验证共享内存状态
    if (!validate_shm_state(mgr)) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;
    }
    
    // 5. 检查是否有足够的空间
    if (mgr->metadata->free_size < actual_size) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;
    }
    
    // 6. 分配块
    struct spm_ip_block_header* block = allocate_from_free_list(mgr, size_class, actual_size);
    
    // 7. 如果分配失败，尝试其他策略
    if (block == NULL) {
        // 尝试从更大的类别中分配
        for (int i = size_class + 1; i < SPM_IP_SIZE_CLASSES; i++) {
            block = allocate_from_free_list(mgr, i, actual_size);
            if (block != NULL) {
                break;
            }
        }
        
        // 如果仍然失败，尝试分割大块
        if (block == NULL) {
            block = allocate_and_split(mgr, actual_size);
        }
        
        // 如果仍然失败，返回错误
        if (block == NULL) {
            spm_ip_global_unlock(mgr);
            return SPM_IP_FAILED;
        }
    }
    
    // 8. 更新块信息
    block->flags = SPM_IP_BLOCK_ALLOCATED;
    block->checksum = calculate_checksum(block);
    
    // 9. 更新块尾信息
    struct spm_ip_block_footer* footer = get_block_footer(block);
    footer->size = block->size;
    footer->flags = block->flags;
    footer->checksum = calculate_checksum(footer);
    
    // 10. 更新元数据
    mgr->metadata->free_size -= block->size;
    mgr->metadata->allocated_size += block->size;
    mgr->metadata->alloc_count++;
    
    // 11. 计算并更新校验和
    mgr->metadata->checksum = calculate_metadata_checksum(mgr->metadata);
    
    // 12. 释放全局锁
    spm_ip_global_unlock(mgr);
    
    // 13. 返回数据区域地址
    *address = (void*)((uintptr_t)block + sizeof(struct spm_ip_block_header));
    return SPM_IP_SUCCESS;
}
```

#### 7.2.2 内存释放事务

```c
spm_ip_error_t spm_ip_deallocate_transaction(spm_ip_shm_mgr_t* mgr, void* address) {
    // 1. 计算块头地址
    struct spm_ip_block_header* block = 
        (struct spm_ip_block_header*)((uintptr_t)address - sizeof(struct spm_ip_block_header));
    
    // 2. 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 3. 验证共享内存状态
    if (!validate_shm_state(mgr)) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;
    }
    
    // 4. 验证块完整性
    if (!validate_block(block)) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;
    }
    
    // 5. 检查块是否已分配
    if (block->flags != SPM_IP_BLOCK_ALLOCATED) {
        spm_ip_global_unlock(mgr);
        return SPM_IP_FAILED;
    }
    
    // 6. 标记块为空闲
    block->flags = SPM_IP_BLOCK_FREE;
    block->checksum = calculate_checksum(block);
    
    // 7. 更新块尾
    struct spm_ip_block_footer* footer = get_block_footer(block);
    footer->flags = SPM_IP_BLOCK_FREE;
    footer->checksum = calculate_checksum(footer);
    
    // 8. 尝试与前一个块合并
    struct spm_ip_block_header* prev_block = get_previous_block(mgr, block);
    if (prev_block != NULL && prev_block->flags == SPM_IP_BLOCK_FREE) {
        block = coalesce_blocks(mgr, prev_block, block);
    }
    
    // 9. 尝试与后一个块合并
    struct spm_ip_block_header* next_block = get_next_block(mgr, block);
    if (next_block != NULL && next_block->flags == SPM_IP_BLOCK_FREE) {
        block = coalesce_blocks(mgr, block, next_block);
    }
    
    // 10. 将合并后的块添加到适当的空闲链表
    int size_class = find_size_class(block->size);
    add_to_free_list(mgr, size_class, block);
    
    // 11. 更新元数据
    mgr->metadata->free_size += block->size;
    mgr->metadata->allocated_size -= block->size;
    mgr->metadata->alloc_count--;
    
    // 12. 计算并更新校验和
    mgr->metadata->checksum = calculate_metadata_checksum(mgr->metadata);
    
    // 13. 释放全局锁
    spm_ip_global_unlock(mgr);
    
    return SPM_IP_SUCCESS;
}
```

### 7.3 死锁预防与检测

#### 7.3.1 锁排序

为了避免死锁，定义严格的锁获取顺序：

1. **全局锁**：最高优先级，必须首先获取。
2. **桶锁**：按桶索引升序获取。
3. **块锁**：按块地址升序获取。
4. **同步对象锁**：最后获取。

#### 7.3.2 锁超时

为所有锁操作实现超时机制，避免无限等待：

```c
#define SPM_IP_LOCK_TIMEOUT_MS 5000  // 5秒超时

spm_ip_error_t spm_ip_global_lock_with_timeout(spm_ip_shm_mgr_t* mgr, uint32_t timeout_ms) {
    struct spm_ip_global_lock* lock = &mgr->global_lock;
    uint32_t current_pid = get_current_process_id();
    uint64_t start_time = get_current_time_ms();
    
    // 快速路径：尝试获取锁
    uint32_t expected = 0;
    if (atomic_compare_exchange_weak(&lock->lock, &expected, 1)) {
        lock->owner_pid = current_pid;
        lock->lock_count = 1;
        return SPM_IP_SUCCESS;
    }
    
    // 检查是否为递归锁
    if (lock->owner_pid == current_pid) {
        lock->lock_count++;
        return SPM_IP_SUCCESS;
    }
    
    // 慢速路径：锁已被其他进程持有，需要等待
    atomic_fetch_add(&lock->waiter_count, 1);
    
    while (true) {
        // 检查超时
        if (get_current_time_ms() - start_time > timeout_ms) {
            atomic_fetch_sub(&lock->waiter_count, 1);
            return SPM_IP_FAILED;  // 超时
        }
        
        expected = 0;
        if (atomic_compare_exchange_weak(&lock->lock, &expected, 1)) {
            atomic_fetch_sub(&lock->waiter_count, 1);
            lock->owner_pid = current_pid;
            lock->lock_count = 1;
            return SPM_IP_SUCCESS;
        }
        
        // 使用平台特定的等待机制，带超时
        platform_specific_wait_with_timeout(&lock->lock, 1, 100);  // 等待100ms
    }
}
```

#### 7.3.3 死锁检测

实现简单的死锁检测机制，基于等待图：

```c
// 检测死锁
bool spm_ip_detect_deadlock(spm_ip_shm_mgr_t* mgr) {
    // 简化的死锁检测：检查是否有进程在等待锁，而锁的拥有者又在等待其他锁
    // 这是一个简化的实现，实际应用中可能需要更复杂的算法
    
    // 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 检查全局锁的等待情况
    struct spm_ip_global_lock* global_lock = &mgr->global_lock;
    if (global_lock->waiter_count > 0 && global_lock->lock != 0) {
        // 有进程在等待全局锁，而全局锁已被持有
        // 检查锁拥有者是否在等待其他锁
        uint32_t owner_pid = global_lock->owner_pid;
        
        // 检查桶锁的等待情况
        struct spm_ip_name_index* index = mgr->name_index;
        for (uint32_t i = 0; i < index->bucket_count; i++) {
            struct spm_ip_hash_bucket* bucket = &index->buckets[i];
            if (bucket->lock != 0) {
                // 桶锁被持有，检查是否是全局锁的拥有者在等待
                // 这是一个简化的检查，实际实现可能需要更复杂的逻辑
                if (is_process_waiting_for_lock(owner_pid, bucket)) {
                    spm_ip_global_unlock(mgr);
                    return true;  // 检测到死锁
                }
            }
        }
    }
    
    // 释放全局锁
    spm_ip_global_unlock(mgr);
    
    return false;  // 未检测到死锁
}
```

### 7.4 重入与递归锁策略

#### 7.4.1 递归锁支持

全局锁和互斥锁支持递归锁定：

```c
// 检查并处理递归锁
bool spm_ip_handle_recursive_lock(spm_ip_shm_mgr_t* mgr, uint32_t current_pid) {
    struct spm_ip_global_lock* lock = &mgr->global_lock;
    
    // 检查是否为递归锁
    if (lock->owner_pid == current_pid) {
        if (lock->lock_count < UINT32_MAX) {
            lock->lock_count++;
            return true;  // 递归锁处理成功
        } else {
            return false;  // 递归锁计数溢出
        }
    }
    
    return false;  // 不是递归锁
}
```

#### 7.4.2 重入安全性

确保所有关键操作都是重入安全的：

1. **避免全局状态**：尽量减少对全局状态的依赖。
2. **原子操作**：使用原子操作保护关键数据。
3. **错误处理**：确保在错误情况下能够正确释放资源。

### 7.5 进程崩溃恢复

#### 7.5.1 锁持有检测

实现机制检测进程崩溃时持有的锁：

```c
// 检查并恢复崩溃进程持有的锁
void spm_ip_recover_crashed_locks(spm_ip_shm_mgr_t* mgr) {
    // 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 检查全局锁
    struct spm_ip_global_lock* global_lock = &mgr->global_lock;
    if (global_lock->lock != 0) {
        uint32_t owner_pid = global_lock->owner_pid;
        
        // 检查进程是否仍在运行
        if (!is_process_running(owner_pid)) {
            // 进程已崩溃，释放锁
            global_lock->lock = 0;
            global_lock->owner_pid = 0;
            global_lock->lock_count = 0;
            
            // 唤醒等待者
            if (global_lock->waiter_count > 0) {
                platform_specific_wake(&global_lock->lock, 1);
            }
        }
    }
    
    // 检查桶锁
    struct spm_ip_name_index* index = mgr->name_index;
    for (uint32_t i = 0; i < index->bucket_count; i++) {
        struct spm_ip_hash_bucket* bucket = &index->buckets[i];
        if (bucket->lock != 0) {
            // 桶锁被持有，检查持有者是否仍在运行
            // 这是一个简化的检查，实际实现可能需要更复杂的逻辑
            // 因为桶锁可能不直接记录拥有者PID
        }
    }
    
    // 检查同步对象
    struct spm_ip_sync_object_dir* dir = mgr->sync_object_dir;
    struct spm_ip_sync_object_entry* entries = 
        (struct spm_ip_sync_object_entry*)offset_to_ptr(mgr, dir->entries_offset);
    
    for (uint32_t i = 0; i < dir->count; i++) {
        struct spm_ip_sync_object_entry* entry = &entries[i];
        void* sync_object = offset_to_ptr(mgr, entry->object_offset);
        
        switch (entry->type) {
            case SPM_IP_SYNC_MUTEX:
                recover_mutex_if_needed((struct spm_ip_mutex*)sync_object);
                break;
            case SPM_IP_SYNC_SEMAPHORE:
                recover_semaphore_if_needed((struct spm_ip_semaphore*)sync_object);
                break;
            case SPM_IP_SYNC_CONDITION:
                recover_condition_if_needed((struct spm_ip_condition*)sync_object);
                break;
        }
    }
    
    // 释放全局锁
    spm_ip_global_unlock(mgr);
}

// 检查进程是否仍在运行
bool is_process_running(uint32_t pid) {
#ifdef __linux__
    // Linux: 使用 kill 发送信号 0 检查进程是否存在
    return kill(pid, 0) == 0 || errno == EPERM;
#elif defined(_WIN32)
    // Windows: 使用 OpenProcess 检查进程是否存在
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (handle == NULL) {
        return false;
    }
    DWORD exit_code;
    BOOL result = GetExitCodeProcess(handle, &exit_code);
    CloseHandle(handle);
    return result && exit_code == STILL_ACTIVE;
#else
    // 其他平台: 简化实现，总是返回 true
    return true;
#endif
}
```

#### 7.5.2 数据一致性恢复

实现机制检测和恢复崩溃进程导致的数据不一致：

```c
// 恢复数据一致性
void spm_ip_recover_consistency(spm_ip_shm_mgr_t* mgr) {
    // 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 1. 验证元数据完整性
    if (!validate_metadata(mgr->metadata)) {
        // 元数据损坏，尝试恢复
        if (!recover_metadata(mgr)) {
            // 恢复失败，无法继续
            spm_ip_global_unlock(mgr);
            return;
        }
    }
    
    // 2. 验证内存块完整性
    struct spm_ip_block_header* current = 
        (struct spm_ip_block_header*)((uintptr_t)mgr->base_address + mgr->metadata->data_offset);
    
    while ((uintptr_t)current < (uintptr_t)mgr->base_address + mgr->size) {
        if (!validate_block(current)) {
            // 块损坏，尝试恢复
            recover_block(mgr, current);
        }
        
        // 移动到下一个块
        current = (struct spm_ip_block_header*)((uintptr_t)current + current->size);
    }
    
    // 3. 验证名称索引完整性
    struct spm_ip_name_index* index = mgr->name_index;
    for (uint32_t i = 0; i < index->bucket_count; i++) {
        struct spm_ip_hash_bucket* bucket = &index->buckets[i];
        uint64_t current_offset = bucket->head_offset;
        
        while (current_offset != 0) {
            struct spm_ip_hash_node* node = 
                (struct spm_ip_hash_node*)offset_to_ptr(mgr, current_offset);
            
            if (!validate_hash_node(node)) {
                // 节点损坏，从链表中移除
                uint64_t next_offset = node->next_offset;
                remove_node_from_bucket(mgr, i, node);
                current_offset = next_offset;
                continue;
            }
            
            current_offset = node->next_offset;
        }
    }
    
    // 4. 重新计算元数据统计
    recalculate_metadata_stats(mgr);
    
    // 5. 更新校验和
    mgr->metadata->checksum = calculate_metadata_checksum(mgr->metadata);
    
    // 释放全局锁
    spm_ip_global_unlock(mgr);
}
```

## 8. 持久化、初始化与版本兼容

### 8.1 共享内存初始化

#### 8.1.1 创建共享内存

```c
spm_ip_error_t spm_ip_create_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name, size_t size) {
    // 1. 验证参数
    if (name == NULL || size < SPM_IP_MIN_SHM_SIZE) {
        return SPM_IP_FAILED;
    }
    
    // 2. 计算实际需要的共享内存大小（对齐到页面大小）
    size_t page_size = get_system_page_size();
    size_t aligned_size = ALIGN_UP(size, page_size);
    
    // 3. 创建共享内存区域
    void* shm_ptr;
    int shm_fd;
    
#ifdef __linux__
    // POSIX: 使用 shm_open
    shm_fd = shm_open(name, O_CREAT | O_RDWR | O_EXCL, 0666);
    if (shm_fd == -1) {
        return SPM_IP_FAILED;
    }
    
    // 设置共享内存大小
    if (ftruncate(shm_fd, aligned_size) == -1) {
        close(shm_fd);
        shm_unlink(name);
        return SPM_IP_FAILED;
    }
    
    // 映射共享内存
    shm_ptr = mmap(NULL, aligned_size, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (shm_ptr == MAP_FAILED) {
        close(shm_fd);
        shm_unlink(name);
        return SPM_IP_FAILED;
    }
#elif defined(_WIN32)
    // Windows: 使用 CreateFileMapping
    HANDLE hMapFile = CreateFileMapping(
        INVALID_HANDLE_VALUE,    // 使用分页文件
        NULL,                    // 默认安全属性
        PAGE_READWRITE,          // 读写权限
        0,                       // 高32位文件大小
        aligned_size,            // 低32位文件大小
        name);                   // 共享内存名称
    
    if (hMapFile == NULL) {
        return SPM_IP_FAILED;
    }
    
    // 映射视图
    shm_ptr = MapViewOfFile(
        hMapFile,                // 共享内存句柄
        FILE_MAP_ALL_ACCESS,     // 读写权限
        0,                       // 高32位偏移
        0,                       // 低32位偏移
        aligned_size);           // 映射字节数
    
    if (shm_ptr == NULL) {
        CloseHandle(hMapFile);
        return SPM_IP_FAILED;
    }
    
    shm_fd = (int)hMapFile;  // 保存句柄
#endif
    
    // 4. 初始化元数据
    struct spm_ip_metadata_header* metadata = (struct spm_ip_metadata_header*)shm_ptr;
    initialize_metadata(metadata, aligned_size);
    
    // 5. 初始化分配器
    initialize_allocator(shm_mgr);
    
    // 6. 初始化名称索引
    initialize_name_index(shm_mgr);
    
    // 7. 初始化同步对象目录
    initialize_sync_object_dir(shm_mgr);
    
    // 8. 创建管理器对象
    *shm_mgr = (spm_ip_shm_mgr_t*)malloc(sizeof(struct spm_ip_shm_mgr));
    if (*shm_mgr == NULL) {
#ifdef __linux__
        munmap(shm_ptr, aligned_size);
        close(shm_fd);
        shm_unlink(name);
#elif defined(_WIN32)
        UnmapViewOfFile(shm_ptr);
        CloseHandle(hMapFile);
#endif
        return SPM_IP_FAILED;
    }
    
    // 9. 初始化管理器
    (*shm_mgr)->base_address = shm_ptr;
    (*shm_mgr)->size = aligned_size;
    (*shm_mgr)->fd = shm_fd;
    (*shm_mgr)->metadata = metadata;
    
    // 10. 初始化全局锁
    initialize_global_lock(*shm_mgr);
    
    return SPM_IP_SUCCESS;
}
```

#### 8.1.2 打开共享内存

```c
spm_ip_error_t spm_ip_open_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name) {
    // 1. 验证参数
    if (name == NULL) {
        return SPM_IP_FAILED;
    }
    
    // 2. 打开共享内存区域
    void* shm_ptr;
    int shm_fd;
    size_t size;
    
#ifdef __linux__
    // POSIX: 使用 shm_open
    shm_fd = shm_open(name, O_RDWR, 0666);
    if (shm_fd == -1) {
        return SPM_IP_FAILED;
    }
    
    // 获取共享内存大小
    struct stat sb;
    if (fstat(shm_fd, &sb) == -1) {
        close(shm_fd);
        return SPM_IP_FAILED;
    }
    size = sb.st_size;
    
    // 映射共享内存
    shm_ptr = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (shm_ptr == MAP_FAILED) {
        close(shm_fd);
        return SPM_IP_FAILED;
    }
#elif defined(_WIN32)
    // Windows: 使用 OpenFileMapping
    HANDLE hMapFile = OpenFileMapping(
        FILE_MAP_ALL_ACCESS,    // 读写权限
        FALSE,                  // 不继承句柄
        name);                  // 共享内存名称
    
    if (hMapFile == NULL) {
        return SPM_IP_FAILED;
    }
    
    // 获取共享内存大小
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(hMapFile, &mbi, sizeof(mbi)) == 0) {
        CloseHandle(hMapFile);
        return SPM_IP_FAILED;
    }
    size = mbi.RegionSize;
    
    // 映射视图
    shm_ptr = MapViewOfFile(
        hMapFile,               // 共享内存句柄
        FILE_MAP_ALL_ACCESS,    // 读写权限
        0,                      // 高32位偏移
        0,                      // 低32位偏移
        size);                  // 映射字节数
    
    if (shm_ptr == NULL) {
        CloseHandle(hMapFile);
        return SPM_IP_FAILED;
    }
    
    shm_fd = (int)hMapFile;  // 保存句柄
#endif
    
    // 3. 验证元数据
    struct spm_ip_metadata_header* metadata = (struct spm_ip_metadata_header*)shm_ptr;
    if (!validate_metadata(metadata)) {
#ifdef __linux__
        munmap(shm_ptr, size);
        close(shm_fd);
#elif defined(_WIN32)
        UnmapViewOfFile(shm_ptr);
        CloseHandle(hMapFile);
#endif
        return SPM_IP_FAILED;
    }
    
    // 4. 检查版本兼容性
    if (!is_version_compatible(metadata)) {
#ifdef __linux__
        munmap(shm_ptr, size);
        close(shm_fd);
#elif defined(_WIN32)
        UnmapViewOfFile(shm_ptr);
        CloseHandle(hMapFile);
#endif
        return SPM_IP_FAILED;
    }
    
    // 5. 创建管理器对象
    *shm_mgr = (spm_ip_shm_mgr_t*)malloc(sizeof(struct spm_ip_shm_mgr));
    if (*shm_mgr == NULL) {
#ifdef __linux__
        munmap(shm_ptr, size);
        close(shm_fd);
#elif defined(_WIN32)
        UnmapViewOfFile(shm_ptr);
        CloseHandle(hMapFile);
#endif
        return SPM_IP_FAILED;
    }
    
    // 6. 初始化管理器
    (*shm_mgr)->base_address = shm_ptr;
    (*shm_mgr)->size = size;
    (*shm_mgr)->fd = shm_fd;
    (*shm_mgr)->metadata = metadata;
    
    // 7. 初始化全局锁
    initialize_global_lock(*shm_mgr);
    
    // 8. 检查并恢复可能的崩溃
    spm_ip_recover_crashed_locks(*shm_mgr);
    spm_ip_recover_consistency(*shm_mgr);
    
    return SPM_IP_SUCCESS;
}
```

### 8.2 元数据初始化

#### 8.2.1 初始化元数据

```c
void initialize_metadata(struct spm_ip_metadata_header* metadata, size_t total_size) {
    // 1. 设置基本标识信息
    metadata->magic = SPM_IP_MAGIC_NUMBER;
    metadata->version_major = SPM_IP_VERSION_MAJOR;
    metadata->version_minor = SPM_IP_VERSION_MINOR;
    metadata->create_time = get_current_time_ms();
    
    // 2. 设置共享内存基本信息
    metadata->total_size = total_size;
    metadata->metadata_size = SPM_IP_INITIAL_METADATA_SIZE;
    metadata->data_offset = ALIGN_UP(sizeof(struct spm_ip_metadata_header) + 
                                    SPM_IP_INITIAL_METADATA_SIZE, 
                                    get_system_page_size());
    
    // 3. 初始化内存分配器信息
    metadata->free_size = total_size - metadata->data_offset;
    metadata->allocated_size = 0;
    metadata->alloc_count = 0;
    metadata->free_list_head = metadata->data_offset;
    
    // 4. 初始化名称索引信息
    metadata->name_index_size = SPM_IP_INITIAL_NAME_INDEX_SIZE;
    metadata->name_index_count = 0;
    metadata->name_index_capacity = SPM_IP_INITIAL_NAME_INDEX_CAPACITY;
    metadata->name_bucket_count = SPM_IP_INITIAL_BUCKET_COUNT;
    metadata->name_index_offset = sizeof(struct spm_ip_metadata_header);
    
    // 5. 初始化同步对象目录信息
    metadata->sync_obj_count = 0;
    metadata->sync_obj_capacity = SPM_IP_INITIAL_SYNC_OBJ_CAPACITY;
    metadata->sync_obj_offset = metadata->name_index_offset + metadata->name_index_size;
    
    // 6. 设置平台特定信息
#ifdef __linux__
    metadata->platform_id = SPM_IP_PLATFORM_POSIX;
#elif defined(_WIN32)
    metadata->platform_id = SPM_IP_PLATFORM_WINDOWS;
#endif
    metadata->page_size = get_system_page_size();
    metadata->reserved = 0;
    
    // 7. 计算并设置校验和
    metadata->checksum = calculate_metadata_checksum(metadata);
}
```

#### 8.2.2 验证元数据

```c
bool validate_metadata(struct spm_ip_metadata_header* metadata) {
    // 1. 检查魔数
    if (metadata->magic != SPM_IP_MAGIC_NUMBER) {
        return false;
    }
    
    // 2. 检查版本兼容性
    if (metadata->version_major > SPM_IP_VERSION_MAJOR) {
        return false;  // 主版本号不兼容
    }
    
    // 3. 检查校验和
    uint32_t calculated_checksum = calculate_metadata_checksum(metadata);
    if (metadata->checksum != calculated_checksum) {
        return false;
    }
    
    // 4. 检查基本一致性
    if (metadata->total_size < metadata->metadata_size ||
        metadata->data_offset < sizeof(struct spm_ip_metadata_header) ||
        metadata->data_offset >= metadata->total_size) {
        return false;
    }
    
    // 5. 检查内存分配器信息一致性
    if (metadata->free_size + metadata->allocated_size > 
        metadata->total_size - metadata->data_offset) {
        return false;
    }
    
    // 6. 检查名称索引信息一致性
    if (metadata->name_index_offset < sizeof(struct spm_ip_metadata_header) ||
        metadata->name_index_offset + metadata->name_index_size > metadata->total_size) {
        return false;
    }
    
    // 7. 检查同步对象目录信息一致性
    if (metadata->sync_obj_offset < sizeof(struct spm_ip_metadata_header) ||
        metadata->sync_obj_offset + metadata->sync_obj_count * 
        sizeof(struct spm_ip_sync_object_entry) > metadata->total_size) {
        return false;
    }
    
    return true;
}
```

### 8.3 版本兼容性设计

#### 8.3.1 版本字段设计

```c
// 版本号定义
#define SPM_IP_VERSION_MAJOR 1
#define SPM_IP_VERSION_MINOR 0

// 版本兼容性规则
// 1. 主版本号不同：不兼容
// 2. 主版本号相同，次版本号相同：完全兼容
// 3. 主版本号相同，次版本号不同：向后兼容（高版本可以打开低版本创建的共享内存）

bool is_version_compatible(struct spm_ip_metadata_header* metadata) {
    // 检查主版本号
    if (metadata->version_major > SPM_IP_VERSION_MAJOR) {
        return false;  // 共享内存版本太新，不兼容
    }
    
    if (metadata->version_major < SPM_IP_VERSION_MAJOR) {
        // 共享内存版本较旧，检查是否支持
        return metadata->version_major >= SPM_IP_MIN_SUPPORTED_MAJOR_VERSION;
    }
    
    // 主版本号相同，完全兼容
    return true;
}
```

#### 8.3.2 向后兼容策略

```c
// 处理不同版本的共享内存
spm_ip_error_t handle_version_compatibility(spm_ip_shm_mgr_t* mgr) {
    struct spm_ip_metadata_header* metadata = mgr->metadata;
    
    // 检查版本兼容性
    if (!is_version_compatible(metadata)) {
        return SPM_IP_FAILED;
    }
    
    // 处理不同版本的特殊情况
    if (metadata->version_major == SPM_IP_VERSION_MAJOR) {
        if (metadata->version_minor < SPM_IP_VERSION_MINOR) {
            // 相同主版本，较旧次版本，可能需要升级
            upgrade_metadata_v1_to_v2(mgr);
        }
        // 次版本相同或更新，无需特殊处理
    } else if (metadata->version_major == SPM_IP_VERSION_MAJOR - 1) {
        // 前一个主版本，需要特殊处理
        handle_legacy_metadata(mgr);
    }
    
    return SPM_IP_SUCCESS;
}

// 元数据升级示例
void upgrade_metadata_v1_to_v2(spm_ip_shm_mgr_t* mgr) {
    struct spm_ip_metadata_header* metadata = mgr->metadata;
    
    // 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 检查是否已升级
    if (metadata->version_minor >= 2) {
        spm_ip_global_unlock(mgr);
        return;
    }
    
    // 执行升级操作
    // 这里添加从v1.0升级到v1.1的具体代码
    
    // 更新版本号
    metadata->version_minor = 2;
    
    // 更新校验和
    metadata->checksum = calculate_metadata_checksum(metadata);
    
    // 释放全局锁
    spm_ip_global_unlock(mgr);
}
```

### 8.4 元数据恢复

#### 8.4.1 元数据损坏检测与恢复

```c
bool recover_metadata(spm_ip_shm_mgr_t* mgr) {
    struct spm_ip_metadata_header* metadata = mgr->metadata;
    
    // 1. 检查魔数是否损坏
    if (metadata->magic != SPM_IP_MAGIC_NUMBER) {
        // 尝试从备份恢复
        if (!recover_metadata_from_backup(mgr)) {
            return false;
        }
    }
    
    // 2. 检查校验和
    uint32_t calculated_checksum = calculate_metadata_checksum(metadata);
    if (metadata->checksum != calculated_checksum) {
        // 尝试修复校验和
        metadata->checksum = calculated_checksum;
        
        // 验证其他字段是否合理
        if (!validate_metadata_fields(metadata)) {
            // 字段不合理，尝试从备份恢复
            if (!recover_metadata_from_backup(mgr)) {
                return false;
            }
        }
    }
    
    // 3. 重新计算统计信息
    recalculate_metadata_stats(mgr);
    
    // 4. 更新校验和
    metadata->checksum = calculate_metadata_checksum(metadata);
    
    return true;
}

// 从备份恢复元数据
bool recover_metadata_from_backup(spm_ip_shm_mgr_t* mgr) {
    // 查找元数据备份
    struct spm_ip_metadata_header* backup = find_metadata_backup(mgr);
    
    if (backup == NULL) {
        return false;
    }
    
    // 验证备份的完整性
    if (!validate_metadata(backup)) {
        return false;
    }
    
    // 从备份恢复
    memcpy(mgr->metadata, backup, sizeof(struct spm_ip_metadata_header));
    
    return true;
}
```

#### 8.4.2 元数据备份

```c
// 创建元数据备份
void create_metadata_backup(spm_ip_shm_mgr_t* mgr) {
    // 查找备份位置
    struct spm_ip_metadata_header* backup = find_free_backup_location(mgr);
    
    if (backup != NULL) {
        // 复制元数据到备份位置
        memcpy(backup, mgr->metadata, sizeof(struct spm_ip_metadata_header));
        
        // 设置备份标识
        backup->magic = SPM_IP_BACKUP_MAGIC_NUMBER;
    }
}

// 查找空闲的备份位置
struct spm_ip_metadata_header* find_free_backup_location(spm_ip_shm_mgr_t* mgr) {
    // 在共享内存的末尾查找空闲位置
    size_t backup_offset = mgr->size - sizeof(struct spm_ip_metadata_header);
    
    // 检查是否有足够的空间
    if (backup_offset < mgr->metadata->data_offset) {
        return NULL;
    }
    
    return (struct spm_ip_metadata_header*)((uintptr_t)mgr->base_address + backup_offset);
}
```

## 9. 边界条件与错误处理

### 9.1 错误类型定义

根据头文件中的 [`spm_ip_error_t`](include/spm_ip_shm.h:24) 枚举，扩展错误类型：

```c
typedef enum {
    SPM_IP_SUCCESS = 0,
    SPM_IP_FAILED = -1,
    SPM_IP_INVALID_PARAM = -2,
    SPM_IP_OUT_OF_MEMORY = -3,
    SPM_IP_ALREADY_EXISTS = -4,
    SPM_IP_NOT_FOUND = -5,
    SPM_IP_ACCESS_DENIED = -6,
    SPM_IP_CORRUPTED = -7,
    SPM_IP_VERSION_MISMATCH = -8,
    SPM_IP_TIMEOUT = -9,
    SPM_IP_DEADLOCK = -10,
    SPM_IP_RESOURCE_BUSY = -11
} spm_ip_error_t;
```

### 9.2 空间不足处理

#### 9.2.1 分配失败处理

```c
spm_ip_error_t handle_out_of_memory(spm_ip_shm_mgr_t* mgr, size_t requested_size) {
    // 1. 检查是否有足够的总空间
    if (mgr->metadata->free_size < requested_size) {
        // 尝试碎片整理
        if (defragment_memory(mgr)) {
            // 碎片整理后再次尝试分配
            if (mgr->metadata->free_size >= requested_size) {
                return SPM_IP_SUCCESS;  // 碎片整理成功，可以继续分配
            }
        }
        
        // 仍然空间不足，返回错误
        return SPM_IP_OUT_OF_MEMORY;
    }
    
    // 2. 检查是否有足够连续的空间
    if (!has_contiguous_free_space(mgr, requested_size)) {
        // 尝试碎片整理
        if (defragment_memory(mgr)) {
            // 碎片整理后再次检查
            if (has_contiguous_free_space(mgr, requested_size)) {
                return SPM_IP_SUCCESS;  // 碎片整理成功，可以继续分配
            }
        }
        
        // 仍然没有足够连续的空间，返回错误
        return SPM_IP_OUT_OF_MEMORY;
    }
    
    return SPM_IP_SUCCESS;
}
```

#### 9.2.2 碎片整理

```c
bool defragment_memory(spm_ip_shm_mgr_t* mgr) {
    // 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 1. 收集所有已分配的块
    struct allocated_block_info {
        struct spm_ip_block_header* header;
        size_t size;
    }* allocated_blocks = malloc(sizeof(struct allocated_block_info) * mgr->metadata->alloc_count);
    
    if (allocated_blocks == NULL) {
        spm_ip_global_unlock(mgr);
        return false;
    }
    
    // 2. 遍历所有块，收集已分配的块
    size_t allocated_count = 0;
    struct spm_ip_block_header* current = 
        (struct spm_ip_block_header*)((uintptr_t)mgr->base_address + mgr->metadata->data_offset);
    
    while ((uintptr_t)current < (uintptr_t)mgr->base_address + mgr->size) {
        if (current->flags == SPM_IP_BLOCK_ALLOCATED) {
            allocated_blocks[allocated_count].header = current;
            allocated_blocks[allocated_count].size = current->size;
            allocated_count++;
        }
        
        current = (struct spm_ip_block_header*)((uintptr_t)current + current->size);
    }
    
    // 3. 将所有已分配的块移动到数据区域的开始
    uintptr_t dest_offset = mgr->metadata->data_offset;
    
    for (size_t i = 0; i < allocated_count; i++) {
        struct spm_ip_block_header* src = allocated_blocks[i].header;
        size_t size = allocated_blocks[i].size;
        
        if ((uintptr_t)src != dest_offset) {
            // 移动块
            memmove((void*)dest_offset, src, size);
            
            // 更新块头中的偏移信息
            struct spm_ip_block_header* dest = (struct spm_ip_block_header*)dest_offset;
            if (dest->prev_offset != 0) {
                struct spm_ip_block_header* prev = 
                    (struct spm_ip_block_header*)offset_to_ptr(mgr, dest->prev_offset);
                prev->next_offset = ptr_to_offset(mgr, dest);
            }
            
            if (dest->next_offset != 0) {
                struct spm_ip_block_header* next = 
                    (struct spm_ip_block_header*)offset_to_ptr(mgr, dest->next_offset);
                next->prev_offset = ptr_to_offset(mgr, dest);
            }
            
            // 更新块尾
            struct spm_ip_block_footer* footer = get_block_footer(dest);
            footer->size = dest->size;
            footer->flags = dest->flags;
            footer->checksum = calculate_checksum(footer);
        }
        
        dest_offset += size;
    }
    
    // 4. 创建一个大的空闲块
    size_t free_size = mgr->size - dest_offset;
    if (free_size >= SPM_IP_MIN_BLOCK_SIZE) {
        struct spm_ip_block_header* free_block = (struct spm_ip_block_header*)dest_offset;
        free_block->size = free_size;
        free_block->flags = SPM_IP_BLOCK_FREE;
        free_block->prev_offset = 0;
        free_block->next_offset = 0;
        free_block->checksum = calculate_checksum(free_block);
        
        // 设置块尾
        struct spm_ip_block_footer* footer = get_block_footer(free_block);
        footer->size = free_size;
        footer->flags = SPM_IP_BLOCK_FREE;
        footer->checksum = calculate_checksum(footer);
        
        // 更新空闲链表
        int size_class = find_size_class(free_size);
        add_to_free_list(mgr, size_class, free_block);
    }
    
    // 5. 释放临时数组
    free(allocated_blocks);
    
    // 6. 更新元数据
    mgr->metadata->free_size = free_size;
    mgr->metadata->checksum = calculate_metadata_checksum(mgr->metadata);
    
    // 释放全局锁
    spm_ip_global_unlock(mgr);
    
    return true;
}
```

### 9.3 名称冲突处理

#### 9.3.1 名称已存在处理

```c
spm_ip_error_t handle_name_already_exists(spm_ip_shm_mgr_t* mgr, const char* name) {
    // 1. 检查名称是否有效
    if (name == NULL || strlen(name) == 0) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 2. 查找现有名称
    uint64_t existing_offset;
    spm_ip_error_t result = spm_ip_name_index_find(mgr, name, &existing_offset);
    
    if (result == SPM_IP_SUCCESS) {
        // 名称已存在，返回特定错误
        return SPM_IP_ALREADY_EXISTS;
    }
    
    return SPM_IP_SUCCESS;
}
```

#### 9.3.2 名称长度限制

```c
spm_ip_error_t validate_name_length(const char* name) {
    if (name == NULL) {
        return SPM_IP_INVALID_PARAM;
    }
    
    size_t length = strlen(name);
    
    if (length == 0) {
        return SPM_IP_INVALID_PARAM;
    }
    
    if (length > SPM_IP_MAX_NAME_LENGTH) {
        return SPM_IP_INVALID_PARAM;
    }
    
    return SPM_IP_SUCCESS;
}
```

### 9.4 非法地址处理

#### 9.4.1 地址验证

```c
spm_ip_error_t validate_address(spm_ip_shm_mgr_t* mgr, const void* address) {
    // 1. 检查地址是否在共享内存范围内
    if (address < mgr->base_address || 
        address >= (void*)((uintptr_t)mgr->base_address + mgr->size)) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 2. 检查地址是否在元数据区域
    if ((uintptr_t)address < (uintptr_t)mgr->base_address + mgr->metadata->data_offset) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 3. 检查地址是否对齐
    if ((uintptr_t)address % SPM_IP_MIN_ALIGNMENT != 0) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 4. 检查地址是否指向有效的分配块
    struct spm_ip_block_header* block = 
        (struct spm_ip_block_header*)((uintptr_t)address - sizeof(struct spm_ip_block_header));
    
    if (!validate_block(block)) {
        return SPM_IP_INVALID_PARAM;
    }
    
    if (block->flags != SPM_IP_BLOCK_ALLOCATED) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 5. 检查地址是否在块的范围内
    if ((uintptr_t)address >= (uintptr_t)block + block->size - sizeof(struct spm_ip_block_footer)) {
        return SPM_IP_INVALID_PARAM;
    }
    
    return SPM_IP_SUCCESS;
}
```

#### 9.4.2 偏移验证

```c
spm_ip_error_t validate_offset(spm_ip_shm_mgr_t* mgr, spm_ip_shm_offset_t offset) {
    // 1. 检查偏移是否在共享内存范围内
    if (offset >= mgr->size) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 2. 检查偏移是否在元数据区域
    if (offset < mgr->metadata->data_offset) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 3. 检查偏移是否对齐
    if (offset % SPM_IP_MIN_ALIGNMENT != 0) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 4. 检查偏移是否指向有效的分配块
    void* address = (void*)((uintptr_t)mgr->base_address + offset);
    struct spm_ip_block_header* block = 
        (struct spm_ip_block_header*)((uintptr_t)address - sizeof(struct spm_ip_block_header));
    
    if (!validate_block(block)) {
        return SPM_IP_INVALID_PARAM;
    }
    
    if (block->flags != SPM_IP_BLOCK_ALLOCATED) {
        return SPM_IP_INVALID_PARAM;
    }
    
    // 5. 检查地址是否在块的范围内
    if ((uintptr_t)address >= (uintptr_t)block + block->size - sizeof(struct spm_ip_block_footer)) {
        return SPM_IP_INVALID_PARAM;
    }
    
    return SPM_IP_SUCCESS;
}
```

### 9.5 一致性恢复策略

#### 9.5.1 断电/进程崩溃恢复

```c
void recover_from_crash(spm_ip_shm_mgr_t* mgr) {
    // 1. 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 2. 验证元数据完整性
    if (!validate_metadata(mgr->metadata)) {
        // 尝试恢复元数据
        if (!recover_metadata(mgr)) {
            // 恢复失败，无法继续
            spm_ip_global_unlock(mgr);
            return;
        }
    }
    
    // 3. 检查并恢复崩溃进程持有的锁
    recover_crashed_locks(mgr);
    
    // 4. 验证并恢复内存块
    recover_memory_blocks(mgr);
    
    // 5. 验证并恢复名称索引
    recover_name_index(mgr);
    
    // 6. 验证并恢复同步对象
    recover_sync_objects(mgr);
    
    // 7. 重新计算元数据统计
    recalculate_metadata_stats(mgr);
    
    // 8. 更新校验和
    mgr->metadata->checksum = calculate_metadata_checksum(mgr->metadata);
    
    // 9. 创建元数据备份
    create_metadata_backup(mgr);
    
    // 释放全局锁
    spm_ip_global_unlock(mgr);
}
```

#### 9.5.2 事务日志

```c
// 事务日志结构
struct spm_ip_transaction_log {
    uint32_t magic;           // 日志魔数
    uint32_t version;         // 日志版本
    uint64_t timestamp;       // 时间戳
    uint32_t operation;       // 操作类型
    uint32_t data_size;       // 数据大小
    uint8_t data[1];          // 操作数据（变长）
};

// 写事务日志
void write_transaction_log(spm_ip_shm_mgr_t* mgr, uint32_t operation, 
                          const void* data, size_t data_size) {
    // 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 查找日志位置
    struct spm_ip_transaction_log* log = find_free_log_position(mgr, 
                                                               sizeof(struct spm_ip_transaction_log) + data_size);
    
    if (log != NULL) {
        // 初始化日志头
        log->magic = SPM_IP_LOG_MAGIC;
        log->version = SPM_IP_LOG_VERSION;
        log->timestamp = get_current_time_ms();
        log->operation = operation;
        log->data_size = data_size;
        
        // 复制数据
        memcpy(log->data, data, data_size);
        
        // 计算并设置校验和
        uint32_t checksum = calculate_log_checksum(log);
        // 将校验和存储在日志末尾
        *(uint32_t*)((uintptr_t)log + sizeof(struct spm_ip_transaction_log) + data_size) = checksum;
    }
    
    // 释放全局锁
    spm_ip_global_unlock(mgr);
}

// 重放事务日志
void replay_transaction_logs(spm_ip_shm_mgr_t* mgr) {
    // 获取全局锁
    spm_ip_global_lock(mgr);
    
    // 查找日志区域
    struct spm_ip_transaction_log* log = find_first_log(mgr);
    
    while (log != NULL) {
        // 验证日志完整性
        if (validate_log(log)) {
            // 重放操作
            replay_log_operation(mgr, log);
        }
        
        // 移动到下一个日志
        log = find_next_log(mgr, log);
    }
    
    // 释放全局锁
    spm_ip_global_unlock(mgr);
}
```

## 10. POSIX 与 Windows 平台差异与映射

### 10.1 共享内存创建与映射

#### 10.1.1 平台差异

| 功能 | POSIX | Windows |
|------|-------|---------|
| 创建共享内存 | `shm_open()` + `ftruncate()` | `CreateFileMapping()` |
| 打开共享内存 | `shm_open()` | `OpenFileMapping()` |
| 映射共享内存 | `mmap()` | `MapViewOfFile()` |
| 取消映射 | `munmap()` | `UnmapViewOfFile()` |
| 删除共享内存 | `shm_unlink()` | `CloseHandle()` |

#### 10.1.2 平台抽象层

```c
// 平台抽象层 - 共享内存
struct spm_ip_platform_shm {
    // POSIX 实现
    struct {
        int fd;             // 文件描述符
        char* name;         // 共享内存名称
    } posix;
    
    // Windows 实现
    struct {
        HANDLE handle;      // 文件映射句柄
        wchar_t* name;      // 共享内存名称（宽字符）
    } windows;
};

// 创建共享内存 - 平台抽象
spm_ip_error_t spm_ip_platform_create_shm(struct spm_ip_platform_shm* platform_shm, 
                                         const char* name, size_t size) {
#ifdef __linux__
    // POSIX 实现
    platform_shm->posix.name = strdup(name);
    if (platform_shm->posix.name == NULL) {
        return SPM_IP_OUT_OF_MEMORY;
    }
    
    // 创建共享内存
    platform_shm->posix.fd = shm_open(name, O_CREAT | O_RDWR | O_EXCL, 0666);
    if (platform_shm->posix.fd == -1) {
        free(platform_shm->posix.name);
        return SPM_IP_FAILED;
    }
    
    // 设置大小
    if (ftruncate(platform_shm->posix.fd, size) == -1) {
        close(platform_shm->posix.fd);
        shm_unlink(name);
        free(platform_shm->posix.name);
        return SPM_IP_FAILED;
    }
    
    return SPM_IP_SUCCESS;
    
#elif defined(_WIN32)
    // Windows 实现
    // 转换名称为宽字符
    int name_len = MultiByteToWideChar(CP_UTF8, 0, name, -1, NULL, 0);
    platform_shm->windows.name = (wchar_t*)malloc(name_len * sizeof(wchar_t));
    if (platform_shm->windows.name == NULL) {
        return SPM_IP_OUT_OF_MEMORY;
    }
    
    MultiByteToWideChar(CP_UTF8, 0, name, -1, platform_shm->windows.name, name_len);
    
    // 创建文件映射
    platform_shm->windows.handle = CreateFileMapping(
        INVALID_HANDLE_VALUE,    // 使用分页文件
        NULL,                    // 默认安全属性
        PAGE_READWRITE,          // 读写权限
        0,                       // 高32位文件大小
        size,                    // 低32位文件大小
        platform_shm->windows.name);
    
    if (platform_shm->windows.handle == NULL) {
        free(platform_shm->windows.name);
        return SPM_IP_FAILED;
    }
    
    return SPM_IP_SUCCESS;
#else
    // 不支持的平台
    return SPM_IP_FAILED;
#endif
}

// 打开共享内存 - 平台抽象
spm_ip_error_t spm_ip_platform_open_shm(struct spm_ip_platform_shm* platform_shm, 
                                       const char* name) {
#ifdef __linux__
    // POSIX 实现
    platform_shm->posix.name = strdup(name);
    if (platform_shm->posix.name == NULL) {
        return SPM_IP_OUT_OF_MEMORY;
    }
    
    // 打开共享内存
    platform_shm->posix.fd = shm_open(name, O_RDWR, 0666);
    if (platform_shm->posix.fd == -1) {
        free(platform_shm->posix.name);
        return SPM_IP_FAILED;
    }
    
    return SPM_IP_SUCCESS;
    
#elif defined(_WIN32)
    // Windows 实现
    // 转换名称为宽字符
    int name_len = MultiByteToWideChar(CP_UTF8, 0, name, -1, NULL, 0);
    platform_shm->windows.name = (wchar_t*)malloc(name_len * sizeof(wchar_t));
    if (platform_shm->windows.name == NULL) {
        return SPM_IP_OUT_OF_MEMORY;
    }
    
    MultiByteToWideChar(CP_UTF8, 0, name, -1, platform_shm->windows.name, name_len);
    
    // 打开文件映射
    platform_shm->windows.handle = OpenFileMapping(
        FILE_MAP_ALL_ACCESS,    // 读写权限
        FALSE,                  // 不继承句柄
        platform_shm->windows.name);
    
    if (platform_shm->windows.handle == NULL) {
        free(platform_shm->windows.name);
        return SPM_IP_FAILED;
    }
    
    return SPM_IP_SUCCESS;
#else
    // 不支持的平台
    return SPM_IP_FAILED;
#endif
}

// 映射共享内存 - 平台抽象
void* spm_ip_platform_map_shm(struct spm_ip_platform_shm* platform_shm, size_t size) {
#ifdef __linux__
    // POSIX 实现
    void* ptr = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, 
                    platform_shm->posix.fd, 0);
    return (ptr == MAP_FAILED) ? NULL : ptr;
    
#elif defined(_WIN32)
    // Windows 实现
    return MapViewOfFile(
        platform_shm->windows.handle,  // 文件映射句柄
        FILE_MAP_ALL_ACCESS,           // 读写权限
        0,                             // 高32位偏移
        0,                             // 低32位偏移
        size);                         // 映射字节数
#else
    // 不支持的平台
    return NULL;
#endif
}

// 取消映射共享内存 - 平台抽象
void spm_ip_platform_unmap_shm(void* ptr, size_t size) {
#ifdef __linux__
    // POSIX 实现
    munmap(ptr, size);
#elif defined(_WIN32)
    // Windows 实现
    UnmapViewOfFile(ptr);
#endif
}

// 关闭共享内存 - 平台抽象
void spm_ip_platform_close_shm(struct spm_ip_platform_shm* platform_shm) {
#ifdef __linux__
    // POSIX 实现
    if (platform_shm->posix.fd != -1) {
        close(platform_shm->posix.fd);
    }
    if (platform_shm->posix.name != NULL) {
        free(platform_shm->posix.name);
    }
#elif defined(_WIN32)
    // Windows 实现
    if (platform_shm->windows.handle != NULL) {
        CloseHandle(platform_shm->windows.handle);
    }
    if (platform_shm->windows.name != NULL) {
        free(platform_shm->windows.name);
    }
#endif
}

// 删除共享内存 - 平台抽象
void spm_ip_platform_unlink_shm(struct spm_ip_platform_shm* platform_shm) {
#ifdef __linux__
    // POSIX 实现
    if (platform_shm->posix.name != NULL) {
        shm_unlink(platform_shm->posix.name);
    }
#elif defined(_WIN32)
    // Windows 实现
    // Windows 中没有直接的删除操作，关闭所有句柄后自动删除
#endif
}
```

### 10.2 同步原语平台差异

#### 10.2.1 Mutex 平台差异

| 功能 | POSIX | Windows |
|------|-------|---------|
| 创建进程间 Mutex | `pthread_mutexattr_setpshared()` + `pthread_mutex_init()` | `CreateMutex()` |
| 锁定 | `pthread_mutex_lock()` | `WaitForSingleObject()` |
| 尝试锁定 | `pthread_mutex_trylock()` | `WaitForSingleObject()` + 超时0 |
| 解锁 | `pthread_mutex_unlock()` | `ReleaseMutex()` |
| 销毁 | `pthread_mutex_destroy()` | `CloseHandle()` |

#### 10.2.2 Semaphore 平台差异

| 功能 | POSIX | Windows |
|------|-------|---------|
| 创建进程间 Semaphore | `sem_open()` | `CreateSemaphore()` |
| 等待 | `sem_wait()` | `WaitForSingleObject()` |
| 尝试等待 | `sem_trywait()` | `WaitForSingleObject()` + 超时0 |
| 发布 | `sem_post()` | `ReleaseSemaphore()` |
| 关闭 | `sem_close()` | `CloseHandle()` |
| 删除 | `sem_unlink()` | (无直接对应) |

#### 10.2.3 Condition Variable 平台差异

| 功能 | POSIX | Windows |
|------|-------|---------|
| 创建进程间 Condition | `pthread_condattr_setpshared()` + `pthread_cond_init()` | `CreateEvent()` |
| 等待 | `pthread_cond_wait()` | `WaitForSingleObject()` |
| 超时等待 | `pthread_cond_timedwait()` | `WaitForSingleObject()` + 超时 |
| 通知一个 | `pthread_cond_signal()` | `SetEvent()` |
| 通知所有 | `pthread_cond_broadcast()` | `PulseEvent()` |
| 销毁 | `pthread_cond_destroy()` | `CloseHandle()` |

### 10.3 命名规则与权限

#### 10.3.1 POSIX 命名规则

1. **名称格式**：必须以 `/` 开头，后面跟着一个或多个非 `/` 字符。
2. **长度限制**：通常限制为 `NAME_MAX`（通常是255）减去开头的 `/`。
3. **权限控制**：通过 `shm_open()` 的 mode 参数控制。
4. **命名空间**：系统全局，所有进程可见。

#### 10.3.2 Windows 命名规则

1. **名称格式**：可以包含除 `\` 外的任何字符。
2. **全局命名**：使用 `Global\` 前缀创建全局可见的命名对象。
3. **会话命名**：使用 `Local\` 前缀创建当前会话可见的命名对象。
4. **权限控制**：通过安全描述符控制。

#### 10.3.3 命名抽象层

```c
// 规范化共享内存名称
char* normalize_shm_name(const char* name) {
    if (name == NULL) {
        return NULL;
    }
    
    // 检查名称长度
    size_t len = strlen(name);
    if (len == 0 || len > SPM_IP_MAX_NAME_LENGTH) {
        return NULL;
    }
    
    // 分配规范化后的名称
    char* normalized = malloc(SPM_IP_MAX_NAME_LENGTH + 1);
    if (normalized == NULL) {
        return NULL;
    }
    
#ifdef __linux__
    // POSIX: 确保以 / 开头
    if (name[0] != '/') {
        normalized[0] = '/';
        strncpy(normalized + 1, name, SPM_IP_MAX_NAME_LENGTH - 1);
        normalized[SPM_IP_MAX_NAME_LENGTH] = '\0';
    } else {
        strncpy(normalized, name, SPM_IP_MAX_NAME_LENGTH);
        normalized[SPM_IP_MAX_NAME_LENGTH] = '\0';
    }
#elif defined(_WIN32)
    // Windows: 添加 Global\ 前缀
    strncpy(normalized, "Global\\", 7);
    strncpy(normalized + 7, name, SPM_IP_MAX_NAME_LENGTH - 7);
    normalized[SPM_IP_MAX_NAME_LENGTH] = '\0';
#else
    // 其他平台: 直接使用原始名称
    strncpy(normalized, name, SPM_IP_MAX_NAME_LENGTH);
    normalized[SPM_IP_MAX_NAME_LENGTH] = '\0';
#endif
    
    return normalized;
}
```

### 10.4 原子操作平台差异

#### 10.4.1 原子操作抽象

```c
// 原子操作抽象层
#ifdef __linux__
#include <stdatomic.h>
#define spm_ip_atomic_load(ptr) atomic_load(ptr)
#define spm_ip_atomic_store(ptr, val) atomic_store(ptr, val)
#define spm_ip_atomic_exchange(ptr, val) atomic_exchange(ptr, val)
#define spm_ip_atomic_compare_exchange(ptr, expected, desired) \
    atomic_compare_exchange_weak(ptr, expected, desired)
#define spm_ip_atomic_fetch_add(ptr, val) atomic_fetch_add(ptr, val)
#define spm_ip_atomic_fetch_sub(ptr, val) atomic_fetch_sub(ptr, val)
#elif defined(_WIN32)
#include <windows.h>
#define spm_ip_atomic_load(ptr) InterlockedCompareExchange((volatile LONG*)ptr, 0, 0)
#define spm_ip_atomic_store(ptr, val) InterlockedExchange((volatile LONG*)ptr, val)
#define spm_ip_atomic_exchange(ptr, val) InterlockedExchange((volatile LONG*)ptr, val)
#define spm_ip_atomic_compare_exchange(ptr, expected, desired) \
    InterlockedCompareExchange((volatile LONG*)ptr, desired, *expected) == *expected
#define spm_ip_atomic_fetch_add(ptr, val) InterlockedExchangeAdd((volatile LONG*)ptr, val)
#define spm_ip_atomic_fetch_sub(ptr, val) InterlockedExchangeAdd((volatile LONG*)ptr, -(val))
#else
// 其他平台: 使用简单的实现（非线程安全）
#define spm_ip_atomic_load(ptr) (*(ptr))
#define spm_ip_atomic_store(ptr, val) (*(ptr) = (val))
#define spm_ip_atomic_exchange(ptr, val) ({ \
    uint32_t old = *(ptr); \
    *(ptr) = (val); \
    old; \
})
#define spm_ip_atomic_compare_exchange(ptr, expected, desired) ({ \
    bool success = false; \
    if (*(ptr) == *expected) { \
        *(ptr) = (desired); \
        success = true; \
    } else { \
        *expected = *(ptr); \
    } \
    success; \
})
#define spm_ip_atomic_fetch_add(ptr, val) ({ \
    uint32_t old = *(ptr); \
    *(ptr) += (val); \
    old; \
})
#define spm_ip_atomic_fetch_sub(ptr, val) ({ \
    uint32_t old = *(ptr); \
    *(ptr) -= (val); \
    old; \
})
#endif
```

#### 10.4.2 等待/通知机制

```c
// 平台特定的等待/通知机制
#ifdef __linux__
// Linux futex 实现
void platform_specific_wait(volatile uint32_t* addr, uint32_t val) {
    syscall(SYS_futex, addr, FUTEX_WAIT, val, NULL, NULL, 0);
}

void platform_specific_wake(volatile uint32_t* addr, int count) {
    syscall(SYS_futex, addr, FUTEX_WAKE, count, NULL, NULL, 0);
}

void platform_specific_wait_with_timeout(volatile uint32_t* addr, uint32_t val, uint32_t timeout_ms) {
    struct timespec ts;
    ts.tv_sec = timeout_ms / 1000;
    ts.tv_nsec = (timeout_ms % 1000) * 1000000;
    syscall(SYS_futex, addr, FUTEX_WAIT, val, &ts, NULL, 0);
}
#elif defined(_WIN32)
// Windows WaitOnAddress 实现
void platform_specific_wait(volatile uint32_t* addr, uint32_t val) {
    WaitOnAddress((void*)addr, &val, sizeof(uint32_t), INFINITE);
}

void platform_specific_wake(volatile uint32_t* addr, int count) {
    if (count == 1) {
        WakeByAddressSingle((void*)addr);
    } else {
        WakeByAddressAll((void*)addr);
    }
}

void platform_specific_wait_with_timeout(volatile uint32_t* addr, uint32_t val, uint32_t timeout_ms) {
    WaitOnAddress((void*)addr, &val, sizeof(uint32_t), timeout_ms);
}
#else
// 其他平台: 使用简单的自旋 + 退让
void platform_specific_wait(volatile uint32_t* addr, uint32_t val) {
    while (*addr == val) {
#ifdef _WIN32
        YieldProcessor();
#else
        sched_yield();
#endif
    }
}

void platform_specific_wake(volatile uint32_t* addr, int count) {
    // 简单实现：无需特殊操作
    (void)addr;
    (void)count;
}

void platform_specific_wait_with_timeout(volatile uint32_t* addr, uint32_t val, uint32_t timeout_ms) {
    uint64_t start = get_current_time_ms();
    while (*addr == val && (get_current_time_ms() - start) < timeout_ms) {
#ifdef _WIN32
        YieldProcessor();
#else
        sched_yield();
#endif
    }
}
#endif
```

### 10.5 平台检测与初始化

#### 10.5.1 平台检测

```c
// 平台类型定义
typedef enum {
    SPM_IP_PLATFORM_UNKNOWN,
    SPM_IP_PLATFORM_LINUX,
    SPM_IP_PLATFORM_WINDOWS,
    SPM_IP_PLATFORM_MACOS,
    SPM_IP_PLATFORM_BSD
} spm_ip_platform_t;

// 检测当前平台
spm_ip_platform_t detect_platform() {
#ifdef __linux__
    return SPM_IP_PLATFORM_LINUX;
#elif defined(_WIN32)
    return SPM_IP_PLATFORM_WINDOWS;
#elif defined(__APPLE__)
    return SPM_IP_PLATFORM_MACOS;
#elif defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
    return SPM_IP_PLATFORM_BSD;
#else
    return SPM_IP_PLATFORM_UNKNOWN;
#endif
}

// 获取平台特定信息
void get_platform_info(spm_ip_platform_info_t* info) {
    info->platform = detect_platform();
    
    // 获取页面大小
#ifdef __linux__
    info->page_size = sysconf(_SC_PAGESIZE);
#elif defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    info->page_size = si.dwPageSize;
#else
    info->page_size = 4096;  // 默认值
#endif
    
    // 获取处理器数量
#ifdef __linux__
    info->cpu_count = sysconf(_SC_NPROCESSORS_ONLN);
#elif defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    info->cpu_count = si.dwNumberOfProcessors;
#else
    info->cpu_count = 1;  // 默认值
#endif
}
```

#### 10.5.2 平台初始化

```c
// 平台初始化
spm_ip_error_t initialize_platform(spm_ip_shm_mgr_t* mgr) {
    // 获取平台信息
    get_platform_info(&mgr->platform_info);
    
    // 根据平台进行特定初始化
    switch (mgr->platform_info.platform) {
        case SPM_IP_PLATFORM_LINUX:
            // Linux 特定初始化
            break;
            
        case SPM_IP_PLATFORM_WINDOWS:
            // Windows 特定初始化
            break;
            
        case SPM_IP_PLATFORM_MACOS:
            // macOS 特定初始化
            break;
            
        case SPM_IP_PLATFORM_BSD:
            // BSD 特定初始化
            break;
            
        default:
            // 未知平台
            return SPM_IP_FAILED;
    }
    
    // 初始化平台特定的同步原语
    return initialize_platform_sync(mgr);
}
```

## 11. 元数据大小估算示例

### 11.1 典型场景：16MB 共享内存

假设我们有一个 16MB (16,777,216 字节) 的共享内存区域，我们来估算元数据的占用。

### 11.2 元数据头大小

元数据头的大小是固定的：

```
元数据头大小 = 152 字节
```

### 11.3 内存分配器元数据

#### 11.3.1 分离空闲列表

我们有 8 个大小类别，每个类别的空闲链表头信息：

```
空闲链表头大小 = sizeof(struct spm_ip_free_list) * 8
                 = (8 + 8 + 4 + 4) * 8
                 = 24 * 8
                 = 192 字节
```

#### 11.3.2 大块分配记录

假设我们预期最多有 64 个大块分配：

```
大块分配记录大小 = sizeof(struct spm_ip_large_alloc_entry) * 64
                    = (8 + 8 + 4 + 4) * 64
                    = 24 * 64
                    = 1,536 字节
```

#### 11.3.3 内存分配器元数据总计

```
内存分配器元数据 = 空闲链表头大小 + 大块分配记录大小
                 = 192 + 1,536
                 = 1,728 字节
```

### 11.4 名称索引元数据

#### 11.4.1 初始哈希桶数量

假设初始哈希桶数量为 256：

```
哈希桶大小 = sizeof(struct spm_ip_hash_bucket) * 256
             = (8 + 4 + 4) * 256
             = 16 * 256
             = 4,096 字节
```

#### 11.4.2 名称节点存储

假设预期最多有 1,024 个名称条目，平均名称长度为 32 字节：

```
名称节点大小 = (sizeof(struct spm_ip_hash_node) + 平均名称长度) * 1,024
               = (8 + 4 + 4 + 8 + 32) * 1,024
               = 56 * 1,024
               = 57,344 字节
```

#### 11.4.3 名称索引元数据总计

```
名称索引元数据 = 哈希桶大小 + 名称节点大小
                = 4,096 + 57,344
                = 61,440 字节
```

### 11.5 同步对象目录元数据

#### 11.5.1 同步对象条目

假设预期最多有 128 个同步对象，平均名称长度为 24 字节：

```
同步对象条目大小 = (sizeof(struct spm_ip_sync_object_entry) + 平均名称长度) * 128
                    = (4 + 4 + 8 + 24) * 128
                    = 40 * 128
                    = 5,120 字节
```

#### 11.5.2 同步对象元数据总计

```
同步对象元数据 = 同步对象条目大小
                = 5,120 字节
```

### 11.6 元数据总计

```
元数据总计 = 元数据头大小 + 内存分配器元数据 + 名称索引元数据 + 同步对象元数据
            = 152 + 1,728 + 61,440 + 5,120
            = 68,440 字节
```

### 11.7 元数据占用比例

```
元数据占用比例 = 元数据总计 / 共享内存总大小 * 100%
                = 68,440 / 16,777,216 * 100%
                ≈ 0.41%
```

### 11.8 不同大小共享内存的元数据估算

| 共享内存大小 | 元数据大小 | 元数据比例 | 可用数据大小 |
|------------|-----------|-----------|------------|
| 1MB        | 68,440B   | 6.53%     | 955,596B   |
| 4MB        | 68,440B   | 1.63%     | 4,099,916B |
| 16MB       | 68,440B   | 0.41%     | 16,708,776B |
| 64MB       | 68,440B   | 0.10%     | 67,108,856B |
| 256MB      | 68,440B   | 0.03%     | 268,435,336B |

### 11.9 动态调整的元数据

随着使用情况的变化，元数据大小可能会动态调整：

1. **名称索引扩展**：当名称条目数量超过初始容量时，哈希桶数量会增加，导致元数据增长。
2. **同步对象增加**：随着同步对象数量的增加，同步对象目录会扩展。
3. **碎片整理开销**：在碎片整理过程中，可能需要临时存储块信息，增加元数据使用。

#### 11.9.1 名称索引扩展影响

假设名称条目增长到 4,096 个，哈希桶扩展到 1,024 个：

```
扩展后哈希桶大小 = sizeof(struct spm_ip_hash_bucket) * 1,024
                   = 16 * 1,024
                   = 16,384 字节

扩展后名称节点大小 = (sizeof(struct spm_ip_hash_node) + 平均名称长度) * 4,096
                     = 56 * 4,096
                     = 229,376 字节

扩展后名称索引元数据 = 扩展后哈希桶大小 + 扩展后名称节点大小
                      = 16,384 + 229,376
                      = 245,760 字节

扩展后元数据总计 = 元数据头大小 + 内存分配器元数据 + 扩展后名称索引元数据 + 同步对象元数据
                  = 152 + 1,728 + 245,760 + 5,120
                  = 252,760 字节

扩展后元数据占用比例 = 252,760 / 16,777,216 * 100%
                       ≈ 1.51%
```

#### 11.9.2 同步对象扩展影响

假设同步对象增长到 512 个：

```
扩展后同步对象条目大小 = (sizeof(struct spm_ip_sync_object_entry) + 平均名称长度) * 512
                         = 40 * 512
                         = 20,480 字节

扩展后同步对象元数据 = 扩展后同步对象条目大小
                      = 20,480 字节

扩展后元数据总计 = 元数据头大小 + 内存分配器元数据 + 名称索引元数据 + 扩展后同步对象元数据
                  = 152 + 1,728 + 61,440 + 20,480
                  = 83,800 字节

扩展后元数据占用比例 = 83,800 / 16,777,216 * 100%
                       ≈ 0.50%
```

## 12. 附录：关键算法伪代码与数据结构定义

### 12.1 内存分配算法

#### 12.1.1 分配算法伪代码

```
function allocate(size):
    // 计算实际需要的块大小（包括头和尾）
    actual_size = size + sizeof(BlockHeader) + sizeof(BlockFooter)
    
    // 对齐到最小分配粒度
    actual_size = align_up(actual_size, MIN_ALLOC_GRANULARITY)
    
    // 确定大小类别
    size_class = find_size_class(actual_size)
    
    // 获取全局锁
    global_lock()
    
    // 尝试从对应大小类别的空闲链表中分配
    block = allocate_from_free_list(size_class, actual_size)
    
    // 如果没有合适的块，尝试从更大的类别中分配
    if block == null:
        for i = size_class + 1 to SIZE_CLASSES - 1:
            block = allocate_from_free_list(i, actual_size)
            if block != null:
                break
    
    // 如果仍然没有合适的块，尝试分割大块
    if block == null:
        block = allocate_and_split(actual_size)
    
    // 如果分配失败，释放锁并返回错误
    if block == null:
        global_unlock()
        return ALLOCATION_FAILED
    
    // 更新块头信息
    block.flags = ALLOCATED
    block.checksum = calculate_checksum(block)
    
    // 更新块尾信息
    footer = get_block_footer(block)
    footer.size = block.size
    footer.flags = block.flags
    footer.checksum = calculate_checksum(footer)
    
    // 更新元数据
    metadata.free_size -= block.size
    metadata.allocated_size += block.size
    metadata.alloc_count += 1
    
    // 释放全局锁
    global_unlock()
    
    // 返回数据区域地址
    return block + sizeof(BlockHeader)
```

#### 12.1.2 释放算法伪代码

```
function deallocate(address):
    // 计算块头地址
    block = address - sizeof(BlockHeader)
    
    // 验证块完整性
    if not validate_block(block):
        return INVALID_BLOCK
    
    // 获取全局锁
    global_lock()
    
    // 检查块是否已分配
    if block.flags != ALLOCATED:
        global_unlock()
        return BLOCK_NOT_ALLOCATED
    
    // 标记块为空闲
    block.flags = FREE
    block.checksum = calculate_checksum(block)
    
    // 更新块尾
    footer = get_block_footer(block)
    footer.flags = FREE
    footer.checksum = calculate_checksum(footer)
    
    // 尝试与前一个块合并
    prev_block = get_previous_block(block)
    if prev_block != null and prev_block.flags == FREE:
        block = coalesce_blocks(prev_block, block)
    
    // 尝试与后一个块合并
    next_block = get_next_block(block)
    if next_block != null and next_block.flags == FREE:
        block = coalesce_blocks(block, next_block)
    
    // 将合并后的块添加到适当的空闲链表
    size_class = find_size_class(block.size)
    add_to_free_list(size_class, block)
    
    // 更新元数据
    metadata.free_size += block.size
    metadata.allocated_size -= block.size
    metadata.alloc_count -= 1
    
    // 释放全局锁
    global_unlock()
    
    return SUCCESS
```

### 12.2 名称索引算法

#### 12.2.1 插入算法伪代码

```
function name_index_insert(name, data_offset):
    // 计算名称长度和哈希值
    name_length = strlen(name)
    hash = hash_name(name, name_length)
    
    // 计算桶索引
    bucket_index = hash % bucket_count
    
    // 获取桶锁
    bucket_lock(bucket_index)
    
    // 检查是否已存在相同名称
    if name_index_find_in_bucket(bucket_index, name, name_length) != null:
        bucket_unlock(bucket_index)
        return NAME_ALREADY_EXISTS
    
    // 检查是否需要扩展哈希表
    if node_count >= capacity * load_factor / 100:
        // 释放桶锁以避免死锁
        bucket_unlock(bucket_index)
        
        // 获取全局锁
        global_lock()
        
        // 再次检查是否需要扩展
        if node_count >= capacity * load_factor / 100:
            name_index_expand()
        
        // 释放全局锁
        global_unlock()
        
        // 重新计算桶索引
        bucket_index = hash % bucket_count
        
        // 重新获取桶锁
        bucket_lock(bucket_index)
    
    // 分配新节点
    node_size = sizeof(HashNode) + name_length
    node = allocate_node(node_size)
    
    if node == null:
        bucket_unlock(bucket_index)
        return ALLOCATION_FAILED
    
    // 初始化节点
    node.next_offset = 0
    node.name_length = name_length
    node.data_offset = data_offset
    memcpy(node.name, name, name_length)
    node.checksum = calculate_node_checksum(node)
    
    // 将节点插入到桶链表中
    bucket = buckets[bucket_index]
    node.next_offset = bucket.head_offset
    bucket.head_offset = ptr_to_offset(node)
    bucket.count += 1
    
    // 更新索引统计
    node_count += 1
    
    // 释放桶锁
    bucket_unlock(bucket_index)
    
    return SUCCESS
```

#### 12.2.2 查找算法伪代码

```
function name_index_find(name):
    // 计算名称长度和哈希值
    name_length = strlen(name)
    hash = hash_name(name, name_length)
    
    // 计算桶索引
    bucket_index = hash % bucket_count
    
    // 获取桶锁（读锁）
    bucket_lock_shared(bucket_index)
    
    // 在桶链表中查找
    node = name_index_find_in_bucket(bucket_index, name, name_length)
    
    // 释放桶锁
    bucket_unlock_shared(bucket_index)
    
    // 返回结果
    if node != null:
        return node.data_offset
    else:
        return NOT_FOUND
```

#### 12.2.3 删除算法伪代码

```
function name_index_remove(name):
    // 计算名称长度和哈希值
    name_length = strlen(name)
    hash = hash_name(name, name_length)
    
    // 计算桶索引
    bucket_index = hash % bucket_count
    
    // 获取桶锁
    bucket_lock(bucket_index)
    
    // 在桶链表中查找并删除节点
    bucket = buckets[bucket_index]
    prev_offset = 0
    current_offset = bucket.head_offset
    
    while current_offset != 0:
        node = offset_to_ptr(current_offset)
        
        // 保存下一个节点偏移
        next_offset = node.next_offset
        
        // 验证节点完整性
        if not validate_hash_node(node):
            // 节点损坏，从链表中移除
            if prev_offset == 0:
                bucket.head_offset = next_offset
            else:
                prev_node = offset_to_ptr(prev_offset)
                prev_node.next_offset = next_offset
            bucket.count -= 1
            node_count -= 1
            
            // 释放损坏的节点
            free_node(node)
            
            current_offset = next_offset
            continue
        
        // 检查名称是否匹配
        if node.name_length == name_length and 
           memcmp(node.name, name, name_length) == 0:
            // 从链表中移除节点
            if prev_offset == 0:
                bucket.head_offset = next_offset
            else:
                prev_node = offset_to_ptr(prev_offset)
                prev_node.next_offset = next_offset
            
            bucket.count -= 1
            node_count -= 1
            
            // 释放节点
            free_node(node)
            
            // 释放桶锁
            bucket_unlock(bucket_index)
            
            return SUCCESS
        
        prev_offset = current_offset
        current_offset = next_offset
    
    // 未找到匹配的名称，释放桶锁并返回错误
    bucket_unlock(bucket_index)
    return NOT_FOUND
```

### 12.3 同步原语算法

#### 12.3.1 Mutex 锁定算法伪代码

```
function mutex_lock(mutex):
    current_pid = get_current_process_id()
    
    // 快速路径：尝试获取锁
    expected = 0
    if atomic_compare_exchange(mutex.lock, expected, 1):
        // 成功获取锁
        mutex.owner_pid = current_pid
        mutex.lock_count = 1
        return SUCCESS
    
    // 检查是否为递归锁
    if mutex.owner_pid == current_pid:
        if mutex.lock_count < UINT32_MAX:
            mutex.lock_count += 1
            return SUCCESS
        else:
            return LOCK_COUNT_OVERFLOW
    
    // 慢速路径：锁已被其他进程持有，需要等待
    atomic_fetch_add(mutex.waiter_count, 1)
    
    while true:
        // 检查锁是否可用
        expected = 0
        if atomic_compare_exchange(mutex.lock, expected, 1):
            // 成功获取锁
            atomic_fetch_sub(mutex.waiter_count, 1)
            mutex.owner_pid = current_pid
            mutex.lock_count = 1
            return SUCCESS
        
        // 使用平台特定的等待机制
        platform_specific_wait(mutex.lock, 1)
```

#### 12.3.2 Mutex 解锁算法伪代码

```
function mutex_unlock(mutex):
    current_pid = get_current_process_id()
    
    // 检查锁所有权
    if mutex.owner_pid != current_pid:
        return NOT_LOCK_OWNER
    
    // 处理递归锁
    if mutex.lock_count > 1:
        mutex.lock_count -= 1
        return SUCCESS
    
    // 释放锁
    mutex.owner_pid = 0
    mutex.lock_count = 0
    
    // 原子地释放锁并检查是否有等待者
    prev_waiter_count = atomic_fetch_sub(mutex.waiter_count, 1)
    
    // 原子地释放锁
    if atomic_exchange(mutex.lock, 0) == 1:
        // 如果有等待者，唤醒其中一个
        if prev_waiter_count > 1:
            platform_specific_wake(mutex.lock, 1)
    
    return SUCCESS
```

### 12.4 数据结构定义

#### 12.4.1 元数据头

```
struct MetadataHeader {
    // 基本标识信息 (24字节)
    uint32_t magic           // 魔数，用于标识共享内存格式
    uint16_t version_major   // 主版本号
    uint16_t version_minor   // 次版本号
    uint32_t checksum        // 校验和，用于检测数据损坏
    uint64_t create_time     // 创建时间戳
    
    // 共享内存基本信息 (24字节)
    uint64_t total_size      // 共享内存总大小
    uint64_t metadata_size   // 元数据区域大小
    uint64_t data_offset     // 数据区域起始偏移
    
    // 内存分配器信息 (32字节)
    uint64_t free_size       // 当前空闲空间大小
    uint64_t allocated_size  // 已分配空间大小
    uint64_t alloc_count     // 分配块数量
    uint64_t free_list_head  // 空闲链表头偏移
    
    // 名称索引信息 (32字节)
    uint32_t name_index_size // 名称索引表大小
    uint32_t name_index_count// 名称索引表当前条目数
    uint32_t name_index_capacity // 名称索引表容量
    uint32_t name_bucket_count   // 哈希桶数量
    uint64_t name_index_offset   // 名称索引表起始偏移
    
    // 同步对象目录信息 (24字节)
    uint32_t sync_obj_count  // 同步对象数量
    uint32_t sync_obj_capacity // 同步对象容量
    uint64_t sync_obj_offset // 同步对象目录起始偏移
    
    // 平台特定信息 (16字节)
    uint32_t platform_id     // 平台标识 (1=POSIX, 2=Windows)
    uint32_t page_size       // 系统页面大小
    uint64_t reserved        // 保留字段
}
```

#### 12.4.2 内存块

```
struct BlockHeader {
    uint64_t size        // 块大小（包括头和尾）
    uint32_t flags       // 块标志位（0=空闲，1=已分配）
    uint32_t checksum    // 校验和，用于检测数据损坏
    uint64_t prev_offset // 前一个块的偏移（用于双向链表）
    uint64_t next_offset // 后一个块的偏移（用于双向链表）
}

struct BlockFooter {
    uint64_t size        // 块大小（与头中的size相同，用于反向遍历）
    uint32_t flags       // 块标志位（与头中的flags相同）
    uint32_t checksum    // 校验和，用于检测数据损坏
}
```

#### 12.4.3 空闲链表

```
struct FreeList {
    uint64_t head_offset  // 链表头节点偏移
    uint64_t tail_offset  // 链表尾节点偏移
    uint32_t count        // 链表中空闲块数量
    uint32_t reserved     // 保留字段，用于对齐
}
```

#### 12.4.4 哈希表

```
struct HashBucket {
    uint64_t head_offset  // 链表头节点偏移
    uint32_t count        // 链表中节点数量
    uint32_t lock         // 桶锁（用于并发控制）
}

struct HashNode {
    uint64_t next_offset  // 链表中下一个节点偏移
    uint32_t name_length  // 名称长度
    uint32_t checksum     // 校验和
    uint64_t data_offset  // 数据偏移
    char name[1]          // 名称字符串（变长）
}
```

#### 12.4.5 同步对象

```
struct Mutex {
    uint32_t lock          // 锁状态（0=未锁定，1=锁定）
    uint32_t owner_pid     // 锁拥有者进程ID
    uint32_t lock_count    // 锁计数（用于递归锁）
    uint32_t waiter_count  // 等待者数量
    uint64_t name_offset   // 名称字符串偏移
}

struct Semaphore {
    uint32_t type           // 类型标识（0=OS命名对象）
    uint32_t init_value     // 初始值
    uint32_t current_value  // 当前值（用于快速路径）
    uint32_t padding        // 填充，用于对齐
    uint64_t name_offset    // 名称字符串偏移
    union {
        // POSIX 信号量
        struct {
            int sem_id     // 信号量描述符或其他标识符
        } posix
        // Windows 信号量
        struct {
            HANDLE handle  // 信号量句柄
        } windows
    } platform
}

struct Condition {
    uint32_t type           // 类型标识（0=OS命名对象）
    uint32_t waiter_count   // 等待者数量
    uint32_t padding1       // 填充，用于对齐
    uint32_t padding2       // 填充，用于对齐
    uint64_t name_offset    // 名称字符串偏移
    union {
        // POSIX 条件变量
        struct {
            pthread_cond_t* cond  // 条件变量指针
            pthread_mutex_t* mutex // 关联的互斥锁
        } posix
        // Windows 事件
        struct {
            HANDLE handle  // 事件句柄
        } windows
    } platform
}
```

#### 12.4.6 同步对象目录

```
struct SyncObjectDir {
    uint32_t count          // 同步对象数量
    uint32_t capacity       // 同步对象容量
    uint64_t entries_offset // 条目数组偏移
}

struct SyncObjectEntry {
    uint32_t type           // 对象类型（0=无效，1=mutex，2=semaphore，3=condition）
    uint32_t name_length    // 名称长度
    uint64_t object_offset  // 对象偏移
    char name[1]            // 名称字符串（变长）
}