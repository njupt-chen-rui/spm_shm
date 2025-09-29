/* src/spm_ip_shm.c
 *
 * 跨平台共享内存管理器的实现，基于 include/spm_ip_shm.h 和设计文档。
 * 该实现提供了在 Windows 和 POSIX 系统（如 Linux）上的共享内存管理功能，
 * 包括内存分配、命名分配、互斥量、信号量和条件变量等同步原语。
 */

/* Enable POSIX feature test macros on non-Windows platforms so symbols like
 * CLOCK_MONOTONIC, pthread_condattr_setpshared and sem_t are exposed by headers.
 */
#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 199309L
#  endif
#endif

/* 确保在 Windows 上构建库时定义 SPM_XP_SHM_EXPORTS，这样函数会被导出（dllexport）
 * 而不是导入（dllimport）。如果构建系统已经定义了这个宏，则此操作无效。
 */
#ifdef _WIN32
#  ifndef SPM_XP_SHM_EXPORTS
#    define SPM_XP_SHM_EXPORTS
#  endif
#endif

#include "spm_ip_shm.h"
#include "spm_ip_shm_platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>

#ifndef _WIN32
/* POSIX-specific headers required by the common implementation:
 * - pthread.h: pthread types and functions used for condition/mutex inline objects
 * - semaphore.h: sem_t and sem_* APIs for inline/system semaphores
 * - unistd.h / sys/types.h / signal.h: getpid, kill and related types
 */
#include <pthread.h>
#include <semaphore.h>
#include <unistd.h>
#include <sys/types.h>
#include <signal.h>
#endif

/* 插桩：跨平台高精度时间（纳秒）用于测量锁等待/持有和 find_free_block 耗时
 * 实现放在源文件中以避免修改公共头文件。
 */
#if defined(_WIN32) || defined(_WIN64)
  #include <windows.h>
  static inline uint64_t now_ns_instrument(void) {
      static LARGE_INTEGER instr_freq = {0};
      LARGE_INTEGER instr_v;
      if (instr_freq.QuadPart == 0) QueryPerformanceFrequency(&instr_freq);
      QueryPerformanceCounter(&instr_v);
      return (uint64_t)(instr_v.QuadPart) * 1000000000ULL / (uint64_t)instr_freq.QuadPart;
  }
#else
  #include <time.h>
  static inline uint64_t now_ns_instrument(void) {
      struct timespec ts;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
  }
#endif

#define SPM_IP_MAGIC_NUMBER 0x534D5049u  /* 共享内存魔数，用于验证共享内存的有效性 */
#define SPM_IP_VERSION_MAJOR 1           /* 主版本号 */
#define SPM_IP_VERSION_MINOR 0           /* 次版本号 */
#define SPM_IP_MIN_ALLOC_GRANULARITY 64  /* 最小分配粒度，所有分配的大小必须是此值的倍数 */
#define SPM_IP_MIN_ALIGNMENT 8           /* 最小对齐要求，所有分配的地址必须按此值对齐 */
#define SPM_IP_MIN_BLOCK_SIZE 128        /* 最小块大小，小于此值的分配会被合并到更大的块中 */

/* 元数据头部结构体（与设计文档匹配）
 * 该结构体位于共享内存的起始位置，包含了共享内存的所有管理信息。
 * 它用于验证共享内存的有效性，跟踪内存使用情况，以及管理命名分配和同步对象。
 */
//#ifndef SPM_IP_METADATA_HEADER_DEFINED
//#define SPM_IP_METADATA_HEADER_DEFINED
//struct spm_ip_metadata_header {
//    uint32_t magic;           /* 魔数，用于验证共享内存的有效性 */
//    uint16_t version_major;   /* 主版本号 */
//    uint16_t version_minor;   /* 次版本号 */
//    uint32_t checksum;        /* 校验和，用于验证元数据的完整性 */
//    uint64_t create_time;     /* 创建时间（毫秒） */
//    uint64_t total_size;      /* 共享内存总大小 */
//    uint64_t metadata_size;   /* 元数据区域大小 */
//    uint64_t data_offset;     /* 数据区域起始偏移量 */
//    uint64_t free_size;       /* 空闲内存大小 */
//    uint64_t allocated_size;  /* 已分配内存大小 */
//    uint64_t alloc_count;     /* 分配计数 */
//    uint64_t free_list_head;  /* 空闲链表头部偏移量 */
//    uint32_t name_index_size; /* 名称索引区域大小 */
//    uint32_t name_index_count;/* 名称索引条目计数 */
//    uint32_t name_index_capacity; /* 名称索引区域容量 */
//    uint32_t name_bucket_count;    /* 名称哈希桶数量 */
//    uint64_t name_index_offset;    /* 名称索引区域偏移量 */
//    uint32_t sync_obj_count;       /* 同步对象计数 */
//    uint32_t sync_obj_capacity;    /* 同步对象容量 */
//    uint64_t sync_obj_offset;      /* 同步对象区域偏移量 */
//    uint32_t platform_id;          /* 平台标识符 */
//    uint32_t page_size;            /* 页面大小 */
//    uint64_t reserved;             /* 保留字段，用于未来扩展 */
//};
//#endif /* SPM_IP_METADATA_HEADER_DEFINED */

/* 块头部和尾部结构体
 * 这些结构体用于管理共享内存中的分配块。每个分配块都有一个头部和一个尾部，
 * 用于实现边界标记算法，便于内存块的合并和分裂。
 */
struct spm_ip_block_header {
    uint64_t size;        /* 块大小（包括头部和尾部） */
    uint32_t flags;       /* 块标志，0表示空闲，1表示已分配 */
    uint32_t checksum;    /* 校验和，用于验证块头部的完整性 */
    uint64_t prev_offset; /* 前一个块的偏移量，用于双向链表 */
    uint64_t next_offset; /* 后一个块的偏移量，用于双向链表 */
};

struct spm_ip_block_footer {
    uint64_t size;        /* 块大小（与头部相同，用于反向遍历） */
    uint32_t flags;       /* 块标志（与头部相同） */
    uint32_t checksum;    /* 校验和，用于验证块尾部的完整性 */
};

/* 哈希桶和节点结构体
 * 这些结构体用于实现命名分配的哈希表。哈希桶存储了具有相同哈希值的节点链表，
 * 每个节点包含了一个名称和对应的数据偏移量。
 */
struct spm_ip_hash_bucket {
    uint64_t head_offset;  /* 链表头节点的偏移量 */
    uint32_t count;        /* 链表中的节点数量 */
    uint32_t lock;         /* 桶锁，用于并发访问控制 */
};

struct spm_ip_hash_node {
    uint64_t next_offset;  /* 下一个节点的偏移量 */
    uint32_t name_length;  /* 名称长度 */
    uint32_t checksum;     /* 校验和，用于验证节点的完整性 */
    uint64_t data_offset;  /* 数据偏移量，指向实际分配的内存 */
    /* 柔性数组，用于存储名称字符串 */
};

/* 同步对象目录条目结构体
 * 该结构体用于注册和查找同步对象（互斥量、信号量、条件变量）。
 * 每个条目包含同步对象的类型、名称和偏移量。
 */
struct spm_ip_sync_object_entry {
    uint32_t type;          /* 同步对象类型：1=互斥量，2=信号量，3=条件变量 */
    uint32_t name_length;   /* 名称长度 */
    uint64_t object_offset; /* 对象偏移量，指向同步对象在共享内存中的位置 */
    /* 名称字符串紧随其后 */
};

/* 共享内存管理器结构体（对调用者不透明）
 * 该结构体是共享内存管理的主要对象，包含了管理共享内存所需的所有信息。
 * 它在创建或打开共享内存时被分配，并在删除共享内存时被释放。
 */
struct spm_ip_shm_mgr {
    void* base_address;                     /* 共享内存基地址 */
    size_t size;                            /* 共享内存大小 */
    void* platform_handle;                  /* 平台相关句柄/FD（opaque） */
    struct spm_ip_metadata_header* metadata;/* 元数据头部指针 */
    /* 简单的全局锁，存储在元数据区域中头部之后的固定偏移量处 */
    uint32_t* global_lock;                  /* 全局锁指针 */
    struct spm_ip_hash_bucket* name_buckets;/* 名称哈希桶数组指针 */
    void* name_nodes_area;                  /* 名称节点区域指针 */
    void* sync_obj_area;                    /* 同步对象区域指针 */

    /*
     * 运行时（仅进程内）加速结构：
     * - 分离空闲链表（segregated free-list），根据大小类别组织空闲块的 wrapper 链表
     * - 预分配池（alloc pools）用于常见的小对象分配（16/32/64/128）
     * - 细粒度的进程内自旋锁数组（segment locks）用于减少锁竞争（注意：跨进程仍使用 global_lock）
     *
     * 这些结构为进程本地缓存/加速，不会改变共享元数据在共享内存中的布局，从而保持 API 兼容性。
     */

    /* 每个大小类别使用一个 wrapper 链表头（wrapper 分配在进程堆中，不在共享内存） */
    struct spm_ip_free_wrapper {
        struct spm_ip_block_header* blk;
        struct spm_ip_free_wrapper* next;
    } *free_lists[8];

    /* 预分配池：对应常用的小尺寸（按照实现初始化为 {16,32,64,128}） */
    size_t pool_block_sizes[4];
    struct spm_ip_block_header* pool_heads[4]; /* 链表头，存储直接指向共享内存块的指针 */
    uint32_t pool_counts[4];

    /* 进程内细粒度自旋锁数组（用于保护 pool_heads 和 free_lists），存储为 atomic_uint_t 以进行轻量原子操作 */
    uint32_t segment_lock_count;
    atomic_uint_t* segment_locks; /* 长度 = segment_lock_count，分配在进程堆上 */
};

/* 辅助函数 */
/* 向上对齐函数
 * 将值 v 向上对齐到 a 的倍数
 * 参数：
 *   v - 需要对齐的值
 *   a - 对齐基数
 * 返回值：
 *   对齐后的值
 */
static inline size_t align_up(size_t v, size_t a) { return (v + (a-1)) & ~(a-1); }

/* 指针转偏移量函数
 * 将共享内存中的指针转换为相对于基地址的偏移量
 * 参数：
 *   mgr - 共享内存管理器
 *   p - 指针
 * 返回值：
 *   偏移量，如果指针为 NULL 则返回 0
 */
static spm_ip_shm_offset_t ptr_to_offset(spm_ip_shm_mgr_t* mgr, const void* p) {
    if (p == NULL) return 0;
    return (spm_ip_shm_offset_t)((uintptr_t)p - (uintptr_t)mgr->base_address);
}

/* 偏移量转指针函数
 * 将相对于基地址的偏移量转换为共享内存中的指针
 * 参数：
 *   mgr - 共享内存管理器
 *   off - 偏移量
 * 返回值：
 *   指针，如果偏移量为 0 或超出范围则返回 NULL
 */
static void* offset_to_ptr(spm_ip_shm_mgr_t* mgr, const spm_ip_shm_offset_t off) {
    if (off == 0) return NULL;
    if (off >= mgr->size) return NULL;
    return (void*)((uintptr_t)mgr->base_address + off);
}

/* 计算字节校验和函数
 * 计算指定内存区域的校验和
 * 参数：
 *   ptr - 内存区域指针
 *   len - 内存区域长度
 * 返回值：
 *   校验和
 */
static uint32_t calculate_checksum_bytes(const void* ptr, size_t len) {
    const uint8_t* p = (const uint8_t*)ptr;
    uint32_t s = 0;
    for (size_t i=0;i<len;i++) s = s*31 + p[i];
    return s;
}

/* 名称哈希函数
 * 使用 FNV-1a 哈希算法计算名称的哈希值
 * 参数：
 *   name - 名称字符串
 *   length - 名称长度
 * 返回值：
 *   哈希值
 */
static uint32_t spm_ip_hash_name(const char* name, size_t length) {
    uint32_t hash = 2166136261u;
    for (size_t i=0;i<length;i++) {
        hash ^= (uint8_t)name[i];
        hash *= 16777619u;
    }
    return hash;
}

/* 名称规范化支持
 *
 * 提供一个小型辅助函数，将用户提供的规范名称转换为操作系统级别命名对象
 *（共享内存、信号量、事件等）可接受的名称。规范化的目标是使单个逻辑名称
 * 在 POSIX 和 Windows 上都可用：
 *
 * - POSIX：确保名称以 '/' 开头，并且不包含额外的 '/' 字符（替换为 '_'）。
 * - Windows：避免 '/' 字符（替换为 '_'）。
 *
 * 该函数是保守的，将类似路径的字符映射为 '_'，以便像 "my/app:channel" 这样的名称
 * 可以跨平台使用。
 */
#define SPM_IP_MAX_NAME_LEN 255  /* 最大名称长度 */

/* 名称规范化函数
 * 将用户提供的名称转换为平台可接受的格式
 * 参数：
 *   name - 输入名称
 *   out - 输出缓冲区
 *   outlen - 输出缓冲区长度
 * 返回值：
 *   成功返回 true，失败返回 false
 */
static bool spm_ip_normalize_name(const char* name, char* out, size_t outlen) {
    if (!name || !out || outlen == 0) return false;
    size_t in_len = strlen(name);
    if (in_len == 0) return false;
    /* 强制最大长度（为空终止符留出空间） */
    if (in_len + 2 > outlen) {
        /* 为 POSIX 上可能的前导 '/' 留出空间 */
        return false;
    }

#ifdef _WIN32
    /* Windows：将 '/' 和 '\\' 替换为 '_'，其他字符原样复制。
     * 不添加任何前缀，以便调用者可以选择使用 "Global\"。
     */
    size_t j = 0;
    for (size_t i = 0; i < in_len && j + 1 < outlen; ++i) {
        char c = name[i];
        if (c == '/' || c == '\\') {
            out[j++] = '_';
        } else {
            out[j++] = c;
        }
    }
    out[j] = '\0';
    return true;
#else
    /* POSIX：名称必须以 '/' 开头，并且不能包含额外的 '/' */
    size_t j = 0;
    if (name[0] != '/') {
        /* 添加前导 '/' */
        if (j + 1 >= outlen) return false;
        out[j++] = '/';
    }
    for (size_t i = 0; i < in_len && j + 1 < outlen; ++i) {
        char c = name[i];
        if (c == '/' || c == '\\') {
            /* 将路径分隔符替换为 '_' 以创建单段名称 */
            out[j++] = '_';
        } else {
            out[j++] = c;
        }
    }
    out[j] = '\0';
    return true;
#endif
}

/* 简单的平台特定等待/唤醒函数 */

/* 全局锁辅助函数（全局锁存储在共享内存中） */
/* 获取全局锁函数
 * 使用原子操作获取全局锁，如果锁已被占用则等待
 * 参数：
 *   mgr - 共享内存管理器
 */
static void acquire_global_lock(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->global_lock) return;
    uint32_t expected = 0;
    while (!atomic_compare_exchange_weak((atomic_uint_t*)mgr->global_lock, &expected, 1)) {
        expected = 0;
        //fprintf(stderr, "Wait global lock %lu %d offset %lu\n", mgr->global_lock , atomic_load((atomic_uint_t*)mgr->global_lock), ptr_to_offset(mgr, mgr->global_lock));
        platform_specific_wait(mgr->global_lock, 1);
    }
    //fprintf(stderr, "Acuqire global lock %lu %d offset %lu\n", mgr->global_lock , atomic_load((atomic_uint_t*)mgr->global_lock), ptr_to_offset(mgr, mgr->global_lock));
}

/* 释放全局锁函数
 * 使用原子操作释放全局锁，并唤醒一个等待者
 * 参数：
 *   mgr - 共享内存管理器
 */
static void release_global_lock(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->global_lock) return;
    atomic_store((atomic_uint_t*)mgr->global_lock, 0);
    platform_specific_wake(mgr->global_lock, 1);
    //fprintf(stderr, "Releasing global lock %lu %d offset %lu\n", mgr->global_lock , atomic_load((atomic_uint_t*)mgr->global_lock), ptr_to_offset(mgr, mgr->global_lock));
}

/* 桶锁辅助函数：每个桶都有一个小的 uint32_t 锁字段 */
/* 获取桶锁函数
 * 使用原子操作获取桶锁，如果锁已被占用则等待
 * 如果正在进行重新哈希，则退避并重试
 * 参数：
 *   mgr - 共享内存管理器
 *   b - 哈希桶
 */
static void bucket_lock(spm_ip_shm_mgr_t* mgr, struct spm_ip_hash_bucket* b) {
    if (!b) return;
    uint32_t expected = 0;
    while (!atomic_compare_exchange_weak((atomic_uint_t*)&b->lock, &expected, 1)) {
        expected = 0;
        platform_specific_wait(&b->lock, 1);
    }
    /* 如果正在进行重新哈希，则退避并重试 */
    if (mgr && (mgr->metadata->reserved & 1ULL)) {
        /* 释放锁并短暂等待 */
        atomic_store((atomic_uint_t*)&b->lock, 0);
        platform_specific_wake(&b->lock, 1);
        platform_sleep_ms(1);
        /* 递归重试 */
        bucket_lock(mgr, b);
    }
}

/* 释放桶锁函数
 * 使用原子操作释放桶锁，并唤醒一个等待者
 * 参数：
 *   b - 哈希桶
 */
static void bucket_unlock(struct spm_ip_hash_bucket* b) {
    if (!b) return;
    atomic_store((atomic_uint_t*)&b->lock, 0);
    platform_specific_wake(&b->lock, 1);
}

/* 获取当前时间函数
 * 返回自 Unix 纪元以来的毫秒数
 * 返回值：
 *   当前时间（毫秒）
 */
static uint64_t current_time_ms(void) {
    return platform_current_time_ms();
}

/* 元数据工具函数 */
/* 计算元数据校验和函数
 * 计算元数据头部的校验和，临时将校验和字段清零
 * 参数：
 *   m - 元数据头部指针
 * 返回值：
 *   校验和
 */
static uint32_t calculate_metadata_checksum(struct spm_ip_metadata_header* m) {
    uint32_t orig = m->checksum;
    m->checksum = 0;
    uint32_t c = calculate_checksum_bytes(m, sizeof(*m));
    m->checksum = orig;
    return c;
}

/* 验证元数据函数
 * 验证元数据头部的有效性，包括魔数、版本号、校验和等
 * 参数：
 *   m - 元数据头部指针
 * 返回值：
 *   有效返回 true，无效返回 false
 */
static bool validate_metadata(struct spm_ip_metadata_header* m) {
    if (m->magic != SPM_IP_MAGIC_NUMBER) return false;
    if (m->version_major > SPM_IP_VERSION_MAJOR) return false;
    if (m->checksum != calculate_metadata_checksum(m)) return false;
    if (m->total_size < m->metadata_size) return false;
    if (m->data_offset < sizeof(struct spm_ip_metadata_header)) return false;
    if (m->data_offset >= m->total_size) return false;
    if (m->free_size + m->allocated_size > m->total_size - m->data_offset) return false;
    return true;
}

/* 同步对象注册表辅助函数
 * 我们在 metadata->sync_obj_offset 处存储一个可变大小的条目列表。
 * 每个条目的布局：
 *   uint32_t type;            // 同步对象类型
 *   uint32_t name_length;     // 名称长度
 *   uint64_t object_offset;   // 对象偏移量
 *   char name[name_length];   // 名称（不一定以空字符结尾，我们存储确切的字节并添加 '\0'）
 *
 * metadata->sync_obj_count 保存注册表区域中已使用的字节数。
 * metadata->sync_obj_capacity 保存注册表可用的总字节数。
 */
#define SPM_IP_SYNC_TYPE_MUTEX     1  /* 互斥量类型 */
#define SPM_IP_SYNC_TYPE_SEMAPHORE 2  /* 信号量类型 */
#define SPM_IP_SYNC_TYPE_COND      3  /* 条件变量类型 */

static spm_ip_error_t find_sync_object_by_name(spm_ip_shm_mgr_t* mgr, const char* name, struct spm_ip_sync_object_entry** entry_out, spm_ip_shm_offset_t* entry_off_out);
/* Locked variant: scans the sync-object registry while the caller holds the
 * global lock. This uses direct (non-atomic) accesses because the global lock
 * serializes concurrent writers/readers in this path.
 */
static spm_ip_error_t find_sync_object_by_name_locked(spm_ip_shm_mgr_t* mgr, const char* name, struct spm_ip_sync_object_entry** entry_out, spm_ip_shm_offset_t* entry_off_out) {
    if (!mgr || !mgr->metadata || !name || !entry_out) return SPM_IP_FAILED;
    struct spm_ip_metadata_header* m = mgr->metadata;
    uint8_t* base = (uint8_t*)mgr->base_address;

    uint32_t used = m->sync_obj_count;
    uint32_t pos = 0;

    fprintf(stderr, "find_sync_object_by_name_locked: name='%s' sync_obj_offset=%llu sync_obj_count=%u sync_obj_capacity=%u\n",
            name, (unsigned long long)m->sync_obj_offset, (unsigned)used, (unsigned)m->sync_obj_capacity);

    while (pos + sizeof(struct spm_ip_sync_object_entry) <= used) {
        struct spm_ip_sync_object_entry* e = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + pos);
        uint32_t nl = e->name_length;

        if (pos + sizeof(struct spm_ip_sync_object_entry) + nl + 1 > used) {
            /* Truncated entry under lock indicates corruption; bail out. */
            fprintf(stderr, "find_sync_object_by_name_locked: truncated entry at pos=%u (nl=%u) used=%u\n", pos, nl, used);
            return SPM_IP_FAILED;
        }

        char* nbuf = (char*)(e + 1);
        fprintf(stderr, "find_sync_object_by_name_locked: entry pos=%u name='%s' type=%u object_offset=%llu\n",
                pos, nbuf, (unsigned)e->type, (unsigned long long)e->object_offset);

        if (nl == strlen(name) && memcmp(nbuf, name, nl) == 0) {
            if (entry_off_out) *entry_off_out = (spm_ip_shm_offset_t)(m->sync_obj_offset + pos);
            *entry_out = e;
            fprintf(stderr, "find_sync_object_by_name_locked: matched name='%s' at pos=%u (object_offset=%llu)\n",
                    name, pos, (unsigned long long)e->object_offset);
            return SPM_IP_SUCCESS;
        }

        pos += (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + nl + 1);
    }

    return SPM_IP_FAILED;
}
/* 注册同步对象函数
 * 将同步对象注册到同步对象注册表中
 * 参数：
 *   mgr - 共享内存管理器
 *   type - 同步对象类型
 *   name - 同步对象名称
 *   object_offset - 同步对象偏移量
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
static spm_ip_error_t register_sync_object(spm_ip_shm_mgr_t* mgr, uint32_t type, const char* name, spm_ip_shm_offset_t object_offset) {
    if (!mgr || !mgr->metadata || !name) return SPM_IP_FAILED;
    struct spm_ip_metadata_header* m = mgr->metadata;
    uint32_t nl = (uint32_t)strlen(name);
    uint32_t entry_size = (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + nl + 1);

    /* Diagnostic: snapshot of metadata at creator side */
    {
        uint32_t sc = atomic_load((atomic_uint_t*)&m->sync_obj_count);
        uint32_t cs = atomic_load((atomic_uint_t*)&m->checksum);
        fprintf(stderr, "register_sync_object: entering name='%s' sync_obj_offset=%llu sync_obj_count=%u checksum=%u sync_obj_capacity=%u\n",
                name, (unsigned long long)m->sync_obj_offset, (unsigned)sc, (unsigned)cs, (unsigned)m->sync_obj_capacity);
    }

    /* Protect registry updates with the global lock to avoid races between
     * concurrent creators and discoverers. We acquire the lock for the duration
     * of the registration operation to keep the registry consistent.
     */
    acquire_global_lock(mgr);

    /* Re-check for an existing entry while holding the lock to avoid races. */
    struct spm_ip_sync_object_entry* existing = NULL;
    spm_ip_shm_offset_t existing_off = 0;
    /* We are holding the global lock here in register_sync_object; call the
     * locked variant to avoid deadlock (find_sync_object_by_name may acquire the
     * global lock on Windows). The locked variant performs a direct scan
     * assuming the caller already holds the global lock.
     */
    if (find_sync_object_by_name_locked(mgr, name, &existing, &existing_off) == SPM_IP_SUCCESS) {
        /* If an entry with the same name exists, handle three cases:
         *  - same type: attempt to update object_offset if it was zero (lazy publish)
         *  - type == 0 (invalidated): try to reuse this exact slot immediately if it fits
         *  - different non-zero type: name collision -> fail
         */
        if (existing->type == type) {
            if (existing->object_offset == 0 && object_offset != 0) {
                existing->object_offset = object_offset;
                /* update checksum atomically to ensure cross-process visibility ordering */
                uint32_t new_checksum = calculate_metadata_checksum(m);
                atomic_store((atomic_uint_t*)&m->checksum, new_checksum);
                {
                    size_t entry_size = (size_t)(sizeof(struct spm_ip_sync_object_entry) + existing->name_length + 1);
                    platform_flush(existing, entry_size);
                    platform_flush(m, sizeof(*m));
                }
                fprintf(stderr, "register_sync_object: updated existing entry for name='%s' object_offset=%llu at off=%llu\n",
                        name, (unsigned long long)object_offset, (unsigned long long)existing_off);
                release_global_lock(mgr);
                return SPM_IP_SUCCESS;
            } else {
                /* 条目已存在且具有非零 object_offset；无需操作。 */
                fprintf(stderr, "register_sync_object: entry already exists for name='%s' object_offset=%llu (no-op)\n",
                        name, (unsigned long long)existing->object_offset);
                release_global_lock(mgr);
                return SPM_IP_FAILED;
            }
        } else if (existing->type == 0) {
            /* Found an invalidated slot with the same name.
             * Try to reuse this slot in-place if its allocated size is large enough.
             */
            /* Compute position and old slot size (defensive). existing_off is absolute offset (m->sync_obj_offset + pos) */
            uint8_t* base = (uint8_t*)mgr->base_address;
            uint32_t pos = 0;
            if (existing_off >= m->sync_obj_offset) {
                pos = (uint32_t)(existing_off - m->sync_obj_offset);
            }
            uint32_t old_nl = existing->name_length;
            uint32_t old_size = (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + old_nl + 1);
            fprintf(stderr, "register_sync_object: found invalidated slot for name='%s' at off=%llu pos=%u old_size=%u entry_size=%u, attempting immediate reuse\n",
                    name, (unsigned long long)existing_off, pos, old_size, entry_size);
            if (old_size >= entry_size) {
                /* Reuse this slot in-place */
                existing->type = type;
                existing->name_length = nl;
                existing->object_offset = object_offset;
                char* nbuf = (char*)(existing + 1);
                memcpy(nbuf, name, nl);
                nbuf[nl] = '\0';
                platform_flush(existing, entry_size);
                uint32_t new_checksum = calculate_metadata_checksum(m);
                atomic_store((atomic_uint_t*)&m->checksum, new_checksum);
                platform_flush(m, sizeof(*m));
                fprintf(stderr, "register_sync_object: reused existing invalidated slot at pos=%u for name='%s' object_offset=%llu (old_slot_size=%u)\n",
                        pos, name, (unsigned long long)object_offset, old_size);
                release_global_lock(mgr);
                return SPM_IP_SUCCESS;
            } else {
                /* Not large enough; fall through to scan other invalidated slots. */
                fprintf(stderr, "register_sync_object: invalidated slot too small (old_size=%u < entry_size=%u), will search other slots\n",
                        old_size, entry_size);
            }
        } else {
            /* 名称存在且为不同的非零类型：视为冲突并失败 */
            fprintf(stderr, "register_sync_object: name collision for '%s' existing_type=%u requested_type=%u\n",
                    name, (unsigned)existing->type, (unsigned)type);
            release_global_lock(mgr);
            return SPM_IP_FAILED;
        }
    }

    /* Quick reject if single-entry size exceeds total capacity */
    if (entry_size > m->sync_obj_capacity) { release_global_lock(mgr); return SPM_IP_FAILED; }

    /* Try to find an invalidated (type==0) entry that can be reused.
     * We only reuse an existing slot if its existing size >= required entry_size.
     * Reuse leaves m->sync_obj_count unchanged.
     */
    {
        uint8_t* base = (uint8_t*)mgr->base_address;
        uint32_t used = m->sync_obj_count;
        uint32_t pos = 0;
        while (pos + sizeof(struct spm_ip_sync_object_entry) <= used) {
            struct spm_ip_sync_object_entry* e = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + pos);
            uint32_t old_nl = e->name_length;
            uint32_t old_size = (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + old_nl + 1);
            if (pos + old_size > used) {
                /* truncated/corrupted entry under lock: bail out of reuse scan */
                break;
            }
            /* Detailed debug: log each candidate found during reuse scan */
            fprintf(stderr, "register_sync_object: reuse-scan candidate pos=%u type=%u old_nl=%u old_size=%u entry_size=%u nl=%u\n",
                    pos, (unsigned)e->type, old_nl, old_size, entry_size, nl);
            if (e->type == 0) {
                if (old_size >= entry_size) {
                    fprintf(stderr, "register_sync_object: reuse-scan decision=REUSE pos=%u old_size=%u >= entry_size=%u\n",
                            pos, old_size, entry_size);
                    /* Reuse this slot in-place */
                    e->type = type;
                    e->name_length = nl;
                    e->object_offset = object_offset;
                    char* nbuf = (char*)(e + 1);
                    memcpy(nbuf, name, nl);
                    nbuf[nl] = '\0';
                    platform_flush(e, entry_size);
                    /* update checksum to publish change */
                    uint32_t new_checksum = calculate_metadata_checksum(m);
                    atomic_store((atomic_uint_t*)&m->checksum, new_checksum);
                    platform_flush(m, sizeof(*m));
                    fprintf(stderr, "register_sync_object: reused slot at pos=%u for name='%s' object_offset=%llu (old_slot_size=%u)\n",
                            pos, name, (unsigned long long)object_offset, old_size);
                    release_global_lock(mgr);
                    return SPM_IP_SUCCESS;
                } else {
                    fprintf(stderr, "register_sync_object: reuse-scan decision=TOO_SMALL pos=%u old_size=%u < entry_size=%u\n",
                            pos, old_size, entry_size);
                }
            } else {
                fprintf(stderr, "register_sync_object: reuse-scan decision=SKIP_NONZERO pos=%u type=%u\n",
                        pos, (unsigned)e->type);
            }
            pos += old_size;
        }
    }

    /* No reusable slot found; check overall capacity for append */
    if (m->sync_obj_count + entry_size > m->sync_obj_capacity) { release_global_lock(mgr); return SPM_IP_FAILED; }

    /* Append new entry at the end of used region */
    {
        uint8_t* base = (uint8_t*)mgr->base_address;
        uint8_t* dest = base + m->sync_obj_offset + m->sync_obj_count;
        struct spm_ip_sync_object_entry* e = (struct spm_ip_sync_object_entry*)dest;
        e->type = type;
        e->name_length = nl;
        e->object_offset = object_offset;
        char* nbuf = (char*)(e + 1);
        memcpy(nbuf, name, nl);
        nbuf[nl] = '\0';

        platform_flush(dest, entry_size);

        uint32_t new_count = atomic_load((atomic_uint_t*)&m->sync_obj_count) + entry_size;
        atomic_store((atomic_uint_t*)&m->sync_obj_count, new_count);

        uint32_t new_checksum = calculate_metadata_checksum(m);
        atomic_store((atomic_uint_t*)&m->checksum, new_checksum);
        platform_flush(m, sizeof(*m));

        fprintf(stderr, "register_sync_object: type=%u name='%s' object_offset=%llu sync_obj_count=%u\n",
                (unsigned)type, name, (unsigned long long)e->object_offset, (unsigned)new_count);
    }

    release_global_lock(mgr);
    return SPM_IP_SUCCESS;
}

/* 按名称查找同步对象函数
 * 在同步对象注册表中按名称查找同步对象
 * 参数：
 *   mgr - 共享内存管理器
 *   name - 要查找的同步对象名称
 *   entry_out - 输出参数，找到的条目指针
 *   entry_off_out - 输出参数，找到的条目偏移量（可为 NULL）
 * 返回值：
 *   成功返回 SPM_IP_SUCCESS，失败返回 SPM_IP_FAILED
 */
static spm_ip_error_t find_sync_object_by_name(spm_ip_shm_mgr_t* mgr, const char* name, struct spm_ip_sync_object_entry** entry_out, spm_ip_shm_offset_t* entry_off_out) {
    /* Robust scan with lightweight consistency checks:
     * - We avoid requiring the global lock here to keep lookups fast.
     * - If the registry is being modified concurrently we detect this by observing
     *   the metadata checksum changing during the scan and retry a bounded number of times.
     */
    if (!mgr || !mgr->metadata || !name || !entry_out) return SPM_IP_FAILED;
    struct spm_ip_metadata_header* m = mgr->metadata;
    uint8_t* base = (uint8_t*)mgr->base_address;

    /* Debug: print summary to help diagnose races (use atomic loads for volatile fields) */
    {
        uint32_t current_count = atomic_load((atomic_uint_t*)&m->sync_obj_count);
        uint32_t current_checksum = atomic_load((atomic_uint_t*)&m->checksum);
        fprintf(stderr, "find_sync_object_by_name: entering name='%s' sync_obj_offset=%llu sync_obj_count=%u checksum=%u sync_obj_capacity=%u\n",
                name, (unsigned long long)m->sync_obj_offset, (unsigned)current_count, (unsigned)current_checksum, (unsigned)m->sync_obj_capacity);
    }

    /* Retry loop: if metadata changes while scanning, try again a few times. */
    const int MAX_ATTEMPTS = 10;
    for (int attempt = 0; attempt < MAX_ATTEMPTS; ++attempt) {
        uint32_t snapshot_checksum = atomic_load((atomic_uint_t*)&m->checksum);
        uint32_t used = atomic_load((atomic_uint_t*)&m->sync_obj_count);
        uint32_t pos = 0;
        uint64_t _find_time = current_time_ms();
        fprintf(stderr, "find_sync_object_by_name: attempt=%d time=%llu snapshot_checksum=%u sync_obj_count=%u sync_obj_capacity=%u\n",
                attempt, (unsigned long long)_find_time, (unsigned)snapshot_checksum, (unsigned)used, (unsigned)m->sync_obj_capacity);

        while (pos + sizeof(struct spm_ip_sync_object_entry) <= used) {
            struct spm_ip_sync_object_entry* e = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + pos);
            uint32_t nl = e->name_length;

            if (pos + sizeof(struct spm_ip_sync_object_entry) + nl + 1 > used) {
                /* Truncated entry -- likely a concurrent writer; stop this pass and retry. */
                fprintf(stderr, "find_sync_object_by_name: truncated entry at pos=%u (nl=%u) used=%u (attempt=%d)\n",
                        pos, nl, used, attempt);
                break;
            }

            char* nbuf = (char*)(e + 1);
            fprintf(stderr, "find_sync_object_by_name: entry pos=%u name='%s' type=%u object_offset=%llu (attempt=%d)\n",
                    pos, nbuf, (unsigned)e->type, (unsigned long long)e->object_offset, attempt);

            if (nl == strlen(name) && memcmp(nbuf, name, nl) == 0) {
                if (entry_off_out) *entry_off_out = (spm_ip_shm_offset_t)(m->sync_obj_offset + pos);
                *entry_out = e;
                fprintf(stderr, "find_sync_object_by_name: matched name='%s' at pos=%u (object_offset=%llu) (attempt=%d)\n",
                        name, pos, (unsigned long long)e->object_offset, attempt);
                return SPM_IP_SUCCESS;
            }

            pos += (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + nl + 1);
        }

        /* If metadata checksum did not change during scan, result is stable; stop retrying. */
        if (snapshot_checksum == m->checksum) {
            break;
        }

        /* Otherwise a concurrent modification occurred; retry after a short pause to reduce contention. */
        platform_sleep_ms(1);
    }

    fprintf(stderr, "find_sync_object_by_name: not found name='%s'\n", name);
    return SPM_IP_FAILED;
}

/* Forward declarations for functions used before their definitions */
static void spm_ip_recover_crashed_locks(spm_ip_shm_mgr_t* mgr);
static void mgr_rebuild_free_lists(spm_ip_shm_mgr_t* mgr);

/* 分配和初始化元数据函数
 * 初始化共享内存的元数据头部
 * 参数：
 *   m - 元数据头部指针
 *   total_size - 共享内存总大小
 */
static void initialize_metadata(struct spm_ip_metadata_header* m, size_t total_size) {
    memset(m,0,sizeof(*m));
    m->magic = SPM_IP_MAGIC_NUMBER;
    m->version_major = SPM_IP_VERSION_MAJOR;
    m->version_minor = SPM_IP_VERSION_MINOR;
    m->create_time = current_time_ms();
    m->total_size = total_size;
    m->metadata_size = spm_ip_get_metadata_size();
    m->data_offset = align_up(sizeof(*m) + 0, 4096);
    m->free_size = total_size - m->data_offset;
    m->allocated_size = 0;
    m->alloc_count = 0;
    m->free_list_head = m->data_offset;

    /* 在头部和数据区域之间为名称索引桶和同步目录保留区域。
     * 这避免了为桶数组使用分配器，并使重新哈希更简单。
     *
     * 在元数据头部之后（由管理器创建）立即放置一个小的全局锁。
     * 为了避免全局锁与名称索引桶数组重叠，我们在全局锁（4 字节）之后开始名称索引区域。
     */
    m->name_index_offset = sizeof(*m) + (uint32_t)sizeof(uint32_t);

    /* 在头部和数据区域之间保留区域用于两个目的：
     *  - 名称索引桶数组（用于命名分配查找）
     *  - 同步对象注册表（用于命名互斥量/信号量/条件变量注册）
     *
     * 以前代码将整个保留区域用于名称索引，这导致同步注册表的容量为零。
     * 在可能的情况下，为同步注册表分配一小部分（首选 512 字节），否则分割区域。
     */
    uint32_t reserved_region = 0;
    if (m->data_offset > m->name_index_offset) reserved_region = (uint32_t)(m->data_offset - m->name_index_offset);
    else reserved_region = 0;

    /* Compute desired registry capacity to support a reasonable number of short names
     * (e.g. 512 entries). Each registry entry is:
     *   sizeof(struct spm_ip_sync_object_entry) + name_length + 1
     * We choose a conservative average entry size to cover typical short names and alignment.
     */
    const uint32_t desired_entries = 512;
    const uint32_t avg_entry_size = 40; /* conservative average (bytes) per registry entry */
    const uint32_t preferred_sync_capacity = desired_entries * avg_entry_size; /* ~20KB for 512 entries */

    if (reserved_region > preferred_sync_capacity + (uint32_t)sizeof(struct spm_ip_hash_bucket)) {
        /* If we have enough reserved space, satisfy the preferred capacity and use the rest for name index. */
        m->sync_obj_capacity = preferred_sync_capacity;
        m->name_index_size = reserved_region - m->sync_obj_capacity;
    } else if (reserved_region >= 64) {
        /* Not enough for preferred capacity: give a larger fraction of the reserved region
         * to the sync registry than before (use 1/3) so small reserved areas are less likely
         * to starve the registry. The remainder is used for the name index.
         */
        m->sync_obj_capacity = reserved_region / 3;
        m->name_index_size = reserved_region - m->sync_obj_capacity;
    } else {
        /* Very small reserved region: allocate all to name index, registry capacity will be set
         * later based on available bytes before data_offset (see below).
         */
        m->sync_obj_capacity = 0;
        m->name_index_size = reserved_region;
    }

    /* 根据 name_index_size 选择桶数量 */
    {
        uint32_t max_buckets = (uint32_t)(m->name_index_size / sizeof(struct spm_ip_hash_bucket));
        if (max_buckets < 1) max_buckets = 1;
        m->name_bucket_count = max_buckets;
    }

    m->name_index_count = 0;
    /* 将保留的桶区域清零（仅名称索引部分） */
    uint8_t* base = (uint8_t*)m;
    if (m->name_index_size > 0) {
        memset(base + m->name_index_offset, 0, m->name_index_size);
    }

    m->name_index_capacity = m->name_index_size;

    /* 同步对象注册表在名称索引保留区域之后立即开始 */
    m->sync_obj_offset = m->name_index_offset + m->name_index_size;
    /* sync_obj_count 将记录同步注册表区域中使用的字节数 */
    m->sync_obj_count = 0;

    /* 确保 sync_obj_capacity 不超过 data_offset 之前的可用字节数 */
    if (m->sync_obj_capacity > 0) {
        size_t avail = 0;
        if (m->data_offset > m->sync_obj_offset) avail = m->data_offset - m->sync_obj_offset;
        if (m->sync_obj_capacity > (uint32_t)avail) m->sync_obj_capacity = (uint32_t)avail;
    } else {
        if (m->data_offset > m->sync_obj_offset) m->sync_obj_capacity = (uint32_t)(m->data_offset - m->sync_obj_offset);
        else m->sync_obj_capacity = 0;
    }
    m->platform_id = 0;
    m->page_size = 4096;
    m->reserved = 0;
    m->checksum = calculate_metadata_checksum(m);
}

/* 简单分配器：使用边界标记的一遍首次适应算法 */
/* 查找空闲块函数
 * 在共享内存中查找满足大小要求的空闲块
 * 参数：
 *   mgr - 共享内存管理器
 *   actual_size - 实际需要的块大小（包括头部和尾部）
 * 返回值：
 *   找到的空闲块头部指针，未找到返回 NULL
 */
/* ---------------------------
 * 进程内辅助：分离空闲链表与预分配池
 * ---------------------------
 */
 
/* 大小类别映射：与设计一致的类别边界（字节） */
static const size_t s_size_classes[8] = {16, 32, 64, 128, 256, 512, 1024, SIZE_MAX};

/* 运行时初始化/销毁接口（进程内，仅用于构建/清理过程本地缓存）：
 * - spm_ip_shm_init_runtime: 初始化进程内的分段锁、预分配池和 free-list wrappers。
 * - spm_ip_shm_teardown_runtime: 释放进程内为运行时缓存分配的资源。
 *
 * 这些函数不改变共享内存的布局；所有对共享元数据的修改仍需在 global_lock 下进行。
 */
SPM_IP_API spm_ip_error_t spm_ip_shm_init_runtime(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->metadata) return SPM_IP_FAILED;

    /* initialize segment locks (choose modest count for fine-grained protection) */
    mgr->segment_lock_count = 8;
    mgr->segment_locks = (atomic_uint_t*)calloc((size_t)mgr->segment_lock_count, sizeof(atomic_uint_t));
    if (!mgr->segment_locks) {
        mgr->segment_lock_count = 0;
    } else {
        for (uint32_t i = 0; i < mgr->segment_lock_count; ++i) {
            atomic_store(&mgr->segment_locks[i], 0u);
        }
    }

    /* initialize pool sizes and heads for common small allocations */
    mgr->pool_block_sizes[0] = 16;
    mgr->pool_block_sizes[1] = 32;
    mgr->pool_block_sizes[2] = 64;
    mgr->pool_block_sizes[3] = 128;
    for (int i = 0; i < 4; ++i) {
        mgr->pool_heads[i] = NULL;
        mgr->pool_counts[i] = 0;
    }

    /* initialize free_lists wrappers to NULL */
    for (int i = 0; i < 8; ++i) mgr->free_lists[i] = NULL;

    /* Rebuild process-local wrapper lists from the current shared free blocks.
     * This is best-effort and only affects process-local caches.
     */
    mgr_rebuild_free_lists(mgr);

    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_teardown_runtime(spm_ip_shm_mgr_t* mgr) {
    if (!mgr) return SPM_IP_FAILED;

    /* free all wrapper lists */
    for (int i = 0; i < 8; ++i) {
        struct spm_ip_free_wrapper* w = mgr->free_lists[i];
        while (w) { struct spm_ip_free_wrapper* nx = w->next; free(w); w = nx; }
        mgr->free_lists[i] = NULL;
    }

    /* clear pools (note: pooled blocks remain in shared memory; we only drop process-local references) */
    for (int i = 0; i < 4; ++i) {
        mgr->pool_heads[i] = NULL;
        mgr->pool_counts[i] = 0;
        mgr->pool_block_sizes[i] = 0;
    }

    /* free segment locks */
    if (mgr->segment_locks) {
        free(mgr->segment_locks);
        mgr->segment_locks = NULL;
    }
    mgr->segment_lock_count = 0;

    return SPM_IP_SUCCESS;
}

/* 根据请求大小选择类别索引（0..7） */
static int find_size_class_index(size_t sz) {
    for (int i = 0; i < 8; ++i) {
        if (sz <= s_size_classes[i]) return i;
    }
    return 7;
}

/* 在进程内 free_lists 中插入一个空闲块（头插），wrapper 分配在进程堆上 */
static void insert_free_wrapper(spm_ip_shm_mgr_t* mgr, struct spm_ip_block_header* blk) {
    if (!mgr || !blk) return;
    int idx = find_size_class_index(blk->size);
    struct spm_ip_free_wrapper* w = (struct spm_ip_free_wrapper*)malloc(sizeof(struct spm_ip_free_wrapper));
    if (!w) return;
    w->blk = blk;
    /* push under simple per-index protection using segment_locks if available */
    if (mgr->segment_locks && mgr->segment_lock_count > 0) {
        uint32_t lock_idx = (uint32_t)idx % mgr->segment_lock_count;
        uint32_t expected = 0;
        while (!atomic_compare_exchange_weak(&mgr->segment_locks[lock_idx], &expected, 1)) { expected = 0; platform_specific_wait(&mgr->segment_locks[lock_idx], 1); }
        w->next = mgr->free_lists[idx];
        mgr->free_lists[idx] = w;
        atomic_store(&mgr->segment_locks[lock_idx], 0);
        platform_specific_wake(&mgr->segment_locks[lock_idx], 1);
    } else {
        w->next = mgr->free_lists[idx];
        mgr->free_lists[idx] = w;
    }
}

/* 从进程内 free_lists 移除并返回匹配的 wrapper（如果存在），否则返回 NULL。简单线性搜索。 */
static struct spm_ip_free_wrapper* remove_free_wrapper(spm_ip_shm_mgr_t* mgr, struct spm_ip_block_header* blk) {
    if (!mgr || !blk) return NULL;
    int idx = find_size_class_index(blk->size);
    struct spm_ip_free_wrapper* prev = NULL;
    struct spm_ip_free_wrapper* cur = mgr->free_lists[idx];
    if (mgr->segment_locks && mgr->segment_lock_count > 0) {
        uint32_t lock_idx = (uint32_t)idx % mgr->segment_lock_count;
        uint32_t expected = 0;
        while (!atomic_compare_exchange_weak(&mgr->segment_locks[lock_idx], &expected, 1)) { expected = 0; platform_specific_wait(&mgr->segment_locks[lock_idx], 1); }
        while (cur) {
            if (cur->blk == blk) {
                if (prev) prev->next = cur->next;
                else mgr->free_lists[idx] = cur->next;
                atomic_store(&mgr->segment_locks[lock_idx], 0);
                platform_specific_wake(&mgr->segment_locks[lock_idx], 1);
                return cur;
            }
            prev = cur; cur = cur->next;
        }
        atomic_store(&mgr->segment_locks[lock_idx], 0);
        platform_specific_wake(&mgr->segment_locks[lock_idx], 1);
        return NULL;
    } else {
        while (cur) {
            if (cur->blk == blk) {
                if (prev) prev->next = cur->next;
                else mgr->free_lists[idx] = cur->next;
                return cur;
            }
            prev = cur; cur = cur->next;
        }
        return NULL;
    }
}

/* 重建进程内 free-lists（在打开/创建时调用）
 * 扫描数据区域，将每个空闲块加入对应的类别链表（仅 wrapper 存储在进程堆）
 */
static void mgr_rebuild_free_lists(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->metadata) return;
    /* 清空现有 wrappers（如有） */
    for (int i = 0; i < 8; ++i) {
        struct spm_ip_free_wrapper* w = mgr->free_lists[i];
        while (w) { struct spm_ip_free_wrapper* nx = w->next; free(w); w = nx; }
        mgr->free_lists[i] = NULL;
    }
    uintptr_t p = (uintptr_t)mgr->base_address + mgr->metadata->data_offset;
    uintptr_t end = (uintptr_t)mgr->base_address + mgr->size;
    while (p + sizeof(struct spm_ip_block_header) + sizeof(struct spm_ip_block_footer) <= end) {
        struct spm_ip_block_header* hdr = (void*)p;
        if (hdr->size == 0) {
            /* Lazily initialize remaining area as a single free block (same as original behavior) */
            size_t remaining = end - p;
            if (remaining < SPM_IP_MIN_BLOCK_SIZE) break;
            hdr->size = remaining;
            hdr->flags = 0;
            hdr->prev_offset = 0;
            hdr->next_offset = 0;
            hdr->checksum = calculate_checksum_bytes(hdr, sizeof(*hdr));
            struct spm_ip_block_footer* f = (void*)(p + hdr->size - sizeof(*f));
            f->size = hdr->size; f->flags = hdr->flags; f->checksum = calculate_checksum_bytes(f, sizeof(*f));
        }
        if (hdr->flags == 0) {
            insert_free_wrapper(mgr, hdr);
        }
        p += hdr->size;
    }
}

/* 基于分离空闲链表的快速查找实现；回退到线性扫描保证正确性 */
static struct spm_ip_block_header* find_free_block(spm_ip_shm_mgr_t* mgr, size_t actual_size) {
    /* 插桩：在 find_free_block 开始和返回时记录扫描统计与耗时，单位为毫秒 */
    uint64_t instr_ffb_start = now_ns_instrument();
    size_t scanned_blocks = 0;
    size_t scanned_bytes = 0;

    /* 优先基于类别链表查找 */
    int cls = find_size_class_index(actual_size);
    for (int c = cls; c < 8; ++c) {
        struct spm_ip_free_wrapper* w = mgr->free_lists[c];
        struct spm_ip_free_wrapper* prev = NULL;
        while (w) {
            scanned_blocks++;
            scanned_bytes += (w->blk ? w->blk->size : 0);
            if (w->blk && w->blk->flags == 0 && w->blk->size >= actual_size) {
                /* 从 wrapper 链表弹出并返回底层块（注意：不修改共享内存的 prev/next_offset，使用 header 本身进行分割） */
                /* 从链表移除 w */
                /* reuse remove_free_wrapper for safe removal */
                struct spm_ip_free_wrapper* removed = remove_free_wrapper(mgr, w->blk);
                if (removed) {
                    struct spm_ip_block_header* found = removed->blk;
                    free(removed);
                    uint64_t instr_ffb_end = now_ns_instrument();
                    fprintf(stderr, "[INSTR] FIND_FREE_BLOCK(ms) via free-list=%llu scanned_blocks=%zu scanned_bytes=%zu request=%zu\n",
                            (unsigned long long)(instr_ffb_end - instr_ffb_start) / 1000000ULL,
                            scanned_blocks, scanned_bytes, actual_size);
                    return found;
                } else {
                    /* 丢弃当前 wrapper 并继续扫描（防御性） */
                    w = w->next;
                    continue;
                }
            }
            prev = w; w = w->next;
        }
    }

    /* 未在类别链表中找到合适块 -> 回退到原始线性扫描（保留原有行为，包括 lazily-initialize region） */
    uintptr_t p = (uintptr_t)mgr->base_address + mgr->metadata->data_offset;
    uintptr_t end = (uintptr_t)mgr->base_address + mgr->size;
    while (p + sizeof(struct spm_ip_block_header) + sizeof(struct spm_ip_block_footer) <= end) {
        struct spm_ip_block_header* hdr = (void*)p;
        scanned_blocks++;
        scanned_bytes += (hdr->size ? hdr->size : (end - p));
        if (hdr->size == 0) {
            /* 未初始化的区域：创建一个跨越剩余区域的单个空闲块 */
            size_t remaining = end - p;
            if (remaining < SPM_IP_MIN_BLOCK_SIZE) {
                uint64_t instr_ffb_end_nf = now_ns_instrument();
                fprintf(stderr, "[INSTR] FIND_FREE_BLOCK_NOTFOUND ms=%llu scanned_blocks=%zu scanned_bytes=%zu request=%zu\n",
                        (unsigned long long)(instr_ffb_end_nf - instr_ffb_start) / 1000000ULL,
                        scanned_blocks, scanned_bytes, actual_size);
                return NULL;
            }
            hdr->size = remaining;
            hdr->flags = 0;
            hdr->prev_offset = 0;
            hdr->next_offset = 0;
            hdr->checksum = calculate_checksum_bytes(hdr, sizeof(*hdr));
            struct spm_ip_block_footer* f = (void*)(p + hdr->size - sizeof(*f));
            f->size = hdr->size;
            f->flags = hdr->flags;
            f->checksum = calculate_checksum_bytes(f, sizeof(*f));
            /* also insert into free-list to keep process-local cache sane */
            insert_free_wrapper(mgr, hdr);
        }
        if (hdr->flags == 0 && hdr->size >= actual_size) {
            uint64_t instr_ffb_end = now_ns_instrument();
            fprintf(stderr, "[INSTR] FIND_FREE_BLOCK(ms) via linear-scan=%llu scanned_blocks=%zu scanned_bytes=%zu request=%zu\n",
                    (unsigned long long)(instr_ffb_end - instr_ffb_start) / 1000000ULL,
                    scanned_blocks, scanned_bytes, actual_size);
            /* also remove any wrapper that points to this hdr to keep lists consistent */
            remove_free_wrapper(mgr, hdr);
            return hdr;
        }
        p += hdr->size;
    }
    uint64_t instr_ffb_end2 = now_ns_instrument();
    fprintf(stderr, "[INSTR] FIND_FREE_BLOCK_NOTFOUND ms=%llu scanned_blocks=%zu scanned_bytes=%zu request=%zu\n",
            (unsigned long long)(instr_ffb_end2 - instr_ffb_start) / 1000000ULL,
            scanned_blocks, scanned_bytes, actual_size);
    return NULL;
}

/* 按需分割块函数
 * 如果块足够大，则将其分割为两个块
 * 参数：
 *   mgr - 共享内存管理器
 *   hdr - 要分割的块头部
 *   want - 需要的大小
 */
static void split_block_if_needed(spm_ip_shm_mgr_t* mgr, struct spm_ip_block_header* hdr, size_t want) {
    if (hdr->size >= want + SPM_IP_MIN_BLOCK_SIZE) {
        uintptr_t base = (uintptr_t)hdr;
        size_t remaining = hdr->size - want;
        hdr->size = want;
        hdr->checksum = calculate_checksum_bytes(hdr, sizeof(*hdr));
        struct spm_ip_block_footer* f = (void*)(base + hdr->size - sizeof(*f));
        f->size = hdr->size; f->flags = hdr->flags; f->checksum = calculate_checksum_bytes(f, sizeof(*f));
        /* 新的空闲块 */
        struct spm_ip_block_header* newb = (void*)(base + hdr->size);
        newb->size = remaining;
        newb->flags = 0;
        newb->prev_offset = ptr_to_offset(mgr, hdr);
        newb->next_offset = hdr->next_offset;
        newb->checksum = calculate_checksum_bytes(newb, sizeof(*newb));
        struct spm_ip_block_footer* nf = (void*)((uintptr_t)newb + newb->size - sizeof(*nf));
        nf->size = newb->size; nf->flags = newb->flags; nf->checksum = calculate_checksum_bytes(nf, sizeof(*nf));
        hdr->next_offset = ptr_to_offset(mgr, newb);
    }
}

/* API implementations */
SPM_IP_API spm_ip_error_t spm_ip_create_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name, size_t size) {
    if (shm_mgr == NULL || name == NULL || size < 1024) return SPM_IP_FAILED;
    size_t page = 4096;
    size_t aligned = align_up(size, page);
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    void* handle = NULL;
    void* ptr = NULL;
    if (platform_map_create(norm_name, aligned, &ptr, &handle) != 0) return SPM_IP_FAILED;
    struct spm_ip_metadata_header* metadata = (struct spm_ip_metadata_header*)ptr;
    initialize_metadata(metadata, aligned);
    /* Ensure freshly initialized metadata is visible to other processes (best-effort). */
    platform_flush(metadata, sizeof(*metadata));
    spm_ip_shm_mgr_t* mgr = malloc(sizeof(*mgr));
    if (!mgr) {
        platform_map_unmap_close(ptr, aligned, handle);
        return SPM_IP_FAILED;
    }
    mgr->base_address = ptr; mgr->size = aligned; mgr->metadata = metadata;
    mgr->platform_handle = handle;
    mgr->global_lock = (atomic_uint_t*)((uintptr_t)ptr + sizeof(*metadata)); /* place after header */
    *(mgr->global_lock) = 0;
    /* set name_buckets pointer */
    mgr->name_buckets = (struct spm_ip_hash_bucket*)((uintptr_t)ptr + metadata->name_index_offset);

    /* initialize process-local runtime caches (best-effort) */
    if (spm_ip_shm_init_runtime(mgr) != SPM_IP_SUCCESS) {
        /* not fatal: runtime caching optional; continue with a functional manager */
        fprintf(stderr, "spm_ip_shm_create: runtime init failed (non-fatal)\n");
    }

    *shm_mgr = mgr;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_open_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name) {
    if (shm_mgr==NULL || name==NULL) return SPM_IP_FAILED;
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    void* handle = NULL;
    void* ptr = NULL;
    size_t total = 0;
    if (platform_map_open(norm_name, &ptr, &total, &handle) != 0) return SPM_IP_FAILED;
    struct spm_ip_metadata_header* metadata = (struct spm_ip_metadata_header*)ptr;
    {
        uint32_t sc = atomic_load((atomic_uint_t*)&metadata->sync_obj_count);
        uint32_t cs = atomic_load((atomic_uint_t*)&metadata->checksum);
        fprintf(stderr, "spm_ip_open_shm: mapped metadata sync_obj_offset=%llu sync_obj_count=%u checksum=%u sync_obj_capacity=%u\n",
                (unsigned long long)metadata->sync_obj_offset, (unsigned)sc, (unsigned)cs, (unsigned)metadata->sync_obj_capacity);
    }
    if (!validate_metadata(metadata)) {
        platform_map_unmap_close(ptr, total, handle);
        return SPM_IP_FAILED;
    }
    spm_ip_shm_mgr_t* mgr = malloc(sizeof(*mgr));
    if (!mgr) {
        platform_map_unmap_close(ptr, total, handle);
        return SPM_IP_FAILED;
    }
    mgr->base_address = ptr; mgr->size = total; mgr->metadata = metadata;
    mgr->platform_handle = handle;
    mgr->global_lock = (atomic_uint_t*)((uintptr_t)ptr + sizeof(*metadata));
    mgr->name_buckets = (struct spm_ip_hash_bucket*)((uintptr_t)ptr + metadata->name_index_offset);
 
    /* Attempt to detect and recover locks held by crashed processes (best-effort). */
    spm_ip_recover_crashed_locks(mgr);

    /* initialize process-local runtime caches (best-effort) */
    if (spm_ip_shm_init_runtime(mgr) != SPM_IP_SUCCESS) {
        /* non-fatal - continue but log for diagnostics */
        fprintf(stderr, "spm_ip_shm_open: runtime init failed (non-fatal)\n");
    }
 
    *shm_mgr = mgr;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_delete_shm_mgr(spm_ip_shm_mgr_t** shm_mgr) {
    if (shm_mgr==NULL || *shm_mgr==NULL) return SPM_IP_FAILED;
    spm_ip_shm_mgr_t* mgr = *shm_mgr;

    /* Best-effort: 清理进程本地运行时缓存（分离空闲链表、预分配池、分段锁等）
     * 这只是进程内的释放，不改变共享元数据的布局或跨进程可见性。
     * 如果 teardown 失败也不要阻止后续的 unmap/free（非致命）。
     */
    if (mgr) {
        (void)spm_ip_shm_teardown_runtime(mgr);
    }

    platform_map_unmap_close(mgr->base_address, mgr->size, mgr->platform_handle);
    free(mgr);
    *shm_mgr = NULL;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_destroy_shm(spm_ip_shm_mgr_t** shm_mgr, const char* name) {
    if (shm_mgr==NULL || *shm_mgr==NULL) return SPM_IP_FAILED;
    spm_ip_error_t r = spm_ip_delete_shm_mgr(shm_mgr);
#ifndef _WIN32
    if (name) {
        char norm_name[SPM_IP_MAX_NAME_LEN+1];
        if (spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) {
            shm_unlink(norm_name);
        } else {
            /* fallback: try original name */
            shm_unlink(name);
        }
    }
#else
    /* Windows: no explicit unlink; closing handles suffices */
    (void)name;
#endif
    return r;
}

SPM_IP_API size_t spm_ip_get_shm_size(spm_ip_shm_mgr_t* shm_mgr) {
    if (!shm_mgr) return 0;
    return shm_mgr->metadata->total_size;
}

SPM_IP_API size_t spm_ip_get_shm_free_size(spm_ip_shm_mgr_t* shm_mgr) {
    if (!shm_mgr) return 0;
    return (size_t)shm_mgr->metadata->free_size;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_allocate(spm_ip_shm_mgr_t* shm_mgr, const size_t size, void** address) {
    if (!shm_mgr || size==0 || address==NULL) return SPM_IP_FAILED;
    size_t actual = size + sizeof(struct spm_ip_block_header) + sizeof(struct spm_ip_block_footer);
    actual = align_up(actual, SPM_IP_MIN_ALLOC_GRANULARITY);

    /* 插桩：记录请求锁的时间、获得锁的时间、以及释放锁时的持有时间（毫秒） */
    uint64_t instr_lock_request_ts = now_ns_instrument();
    acquire_global_lock(shm_mgr);
    uint64_t instr_lock_acquired_ts = now_ns_instrument();

    struct spm_ip_block_header* blk = find_free_block(shm_mgr, actual);
    if (!blk) {
        uint64_t instr_lock_release_ts_fail = now_ns_instrument();
        fprintf(stderr, "[INSTR] LOCK wait_ms=%llu (acquired?) hold_ms=%llu alloc_size=%zu result=NOTFOUND\n",
                (unsigned long long)(instr_lock_acquired_ts - instr_lock_request_ts) / 1000000ULL,
                (unsigned long long)(instr_lock_release_ts_fail - instr_lock_acquired_ts) / 1000000ULL,
                size);
        release_global_lock(shm_mgr);
        return SPM_IP_FAILED;
    }

    split_block_if_needed(shm_mgr, blk, actual);
    blk->flags = 1;
    blk->checksum = calculate_checksum_bytes(blk, sizeof(*blk));
    struct spm_ip_block_footer* f = (void*)((uintptr_t)blk + blk->size - sizeof(*f));
    f->flags = blk->flags; f->checksum = calculate_checksum_bytes(f, sizeof(*f));
    shm_mgr->metadata->free_size -= blk->size;
    shm_mgr->metadata->allocated_size += blk->size;
    shm_mgr->metadata->alloc_count++;
    shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);

    uint64_t instr_lock_release_ts = now_ns_instrument();
    *address = (void*)((uintptr_t)blk + sizeof(*blk));
    fprintf(stderr, "[INSTR] LOCK wait_ms=%llu hold_ms=%llu alloc_size=%zu addr=%p block_size=%llu\n",
            (unsigned long long)(instr_lock_acquired_ts - instr_lock_request_ts) / 1000000ULL,
            (unsigned long long)(instr_lock_release_ts - instr_lock_acquired_ts) / 1000000ULL,
            size, *address, (unsigned long long)blk->size);

    release_global_lock(shm_mgr);
    /* 保留原有分配打印以兼容现有日志分析工具 */
    fprintf(stderr, "Allocated %zu bytes at %p (block size %llu)\n", size, *address, (unsigned long long)blk->size);
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_deallocate(spm_ip_shm_mgr_t* shm_mgr, void* address) {
    if (!shm_mgr || !address) return SPM_IP_FAILED;
    struct spm_ip_block_header* blk = (void*)((uintptr_t)address - sizeof(struct spm_ip_block_header));
    /* basic validation */
    if ((uintptr_t)blk < (uintptr_t)shm_mgr->base_address + shm_mgr->metadata->data_offset ||
        (uintptr_t)blk >= (uintptr_t)shm_mgr->base_address + shm_mgr->size) return SPM_IP_FAILED;

    /* 保持与原先一致的跨进程一致性：在修改共享内存块头之前获取全局锁 */
    uint32_t expected = 0;
    while (!atomic_compare_exchange_weak((atomic_uint_t*)shm_mgr->global_lock, &expected, 1)) {
        expected = 0;
        platform_specific_wait(shm_mgr->global_lock, 1);
    }

    if (blk->flags != 1) {
        atomic_store((atomic_uint_t*)shm_mgr->global_lock, 0);
        return SPM_IP_FAILED;
    }

    /* 标记为空闲并更新校验和 */
    blk->flags = 0;
    blk->checksum = calculate_checksum_bytes(blk, sizeof(*blk));
    struct spm_ip_block_footer* f = (void*)((uintptr_t)blk + blk->size - sizeof(*f));
    f->flags = blk->flags; f->checksum = calculate_checksum_bytes(f, sizeof(*f));

    shm_mgr->metadata->free_size += blk->size;
    shm_mgr->metadata->allocated_size -= blk->size;
    if (shm_mgr->metadata->alloc_count > 0) shm_mgr->metadata->alloc_count--;
    shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);

    /* 将小尺寸（如果匹配预分配池）放回进程内池以便快速复用（这是进程局部的优化） */
    for (int i = 0; i < 4; ++i) {
        if (shm_mgr->pool_block_sizes[i] != 0 &&
            blk->size >= shm_mgr->pool_block_sizes[i] + sizeof(struct spm_ip_block_header) + sizeof(struct spm_ip_block_footer)) {

            /* 目标：将 blk push 到进程内 pool_heads[i]（pool_heads 存储为进程内裸指针）
             * 要点：
             *  - 在共享块头中使用 next_offset 存储到前一个 head 的偏移量（对其它进程无害）
             *  - 在设置 next_offset 后重新计算 blk 的 checksum
             *  - 尽量使用进程内分段锁来保护对 pool_heads 的并发访问（如果可用）
             *
             * 此处仍然持有 global_lock（由上层调用保证），我们在更新进程内结构时可以用更细粒度的 segment lock
             * 来减少与其他线程对 pool 的竞争。
             */
            blk->flags = 0; /* already free */

            /* compute offset to current head (may be 0) and write into blk->next_offset */
            spm_ip_shm_offset_t next_off = 0;
            if (shm_mgr->pool_heads[i]) {
                next_off = ptr_to_offset(shm_mgr, shm_mgr->pool_heads[i]);
            }
            blk->next_offset = next_off;

            /* 更新校验和以反映 next_offset 的变化 */
            blk->checksum = calculate_checksum_bytes(blk, sizeof(*blk));

            /* push into process-local head with optional segment lock */
            if (shm_mgr->segment_locks && shm_mgr->segment_lock_count > 0) {
                uint32_t lock_idx = (uint32_t)i % shm_mgr->segment_lock_count;
                uint32_t exp = 0;
                while (!atomic_compare_exchange_weak(&shm_mgr->segment_locks[lock_idx], &exp, 1)) { exp = 0; platform_specific_wait(&shm_mgr->segment_locks[lock_idx], 1); }
                /* place at head (store raw pointer in process-local head) */
                shm_mgr->pool_heads[i] = blk;
                shm_mgr->pool_counts[i]++;
                atomic_store(&shm_mgr->segment_locks[lock_idx], 0);
                platform_specific_wake(&shm_mgr->segment_locks[lock_idx], 1);
            } else {
                shm_mgr->pool_heads[i] = blk;
                shm_mgr->pool_counts[i]++;
            }

            /* release global lock and return (保持原有行为：在释放全局锁后返回成功) */
            atomic_store((atomic_uint_t*)shm_mgr->global_lock, 0);
            platform_specific_wake(shm_mgr->global_lock, 1);
            return SPM_IP_SUCCESS;
        }
    }

    /* 否则将该块插入进程内分离空闲链表，便于后续快速查找（wrapper 在进程堆上分配） */
    insert_free_wrapper(shm_mgr, blk);

    atomic_store((atomic_uint_t*)shm_mgr->global_lock, 0);
    platform_specific_wake(shm_mgr->global_lock, 1);
    return SPM_IP_SUCCESS;
}

/* 名称索引辅助函数：元数据区域内的简单实现 */
/* 获取哈希桶函数
 * 根据索引获取对应的哈希桶
 * 参数：
 *   mgr - 共享内存管理器
 *   idx - 桶索引
 * 返回值：
 *   哈希桶指针，如果索引无效则返回 NULL
 */
static struct spm_ip_hash_bucket* get_bucket(spm_ip_shm_mgr_t* mgr, uint32_t idx) {
    if (!mgr || !mgr->metadata) return NULL;
    if (mgr->metadata->name_bucket_count == 0) return NULL;
    /* 计算实际上可以放入保留的 name_index_size 中的桶数量 */
    uint32_t max_buckets = (uint32_t)(mgr->metadata->name_index_size / sizeof(struct spm_ip_hash_bucket));
    if (max_buckets == 0) return NULL;
    if (idx >= max_buckets) return NULL; /* 防御性：索引超出物理范围 */
    uintptr_t base = (uintptr_t)mgr->base_address + mgr->metadata->name_index_offset;
    struct spm_ip_hash_bucket* buckets = (void*)base;
    return &buckets[idx];
}

SPM_IP_API spm_ip_error_t spm_ip_shm_named_allocate(spm_ip_shm_mgr_t* shm_mgr, const char* name, const size_t size, void** address) {
    if (!shm_mgr || !name || !address) return SPM_IP_FAILED;

    size_t nl = strlen(name);
    uint32_t hash = spm_ip_hash_name(name, nl);
    uint32_t bucket_idx;

    /* Ensure capacity (simple load-factor check). We'll perform rehash under global lock if needed. */
    if (shm_mgr->metadata->name_bucket_count > 0 &&
        (shm_mgr->metadata->name_index_count + 1) > shm_mgr->metadata->name_bucket_count) {
        /* attempt rehash (best-effort) */
        /* allocate temporary buckets on heap */
        uint32_t old_count = shm_mgr->metadata->name_bucket_count;
        uint32_t new_count = old_count * 2;
        size_t max_buckets = shm_mgr->metadata->name_index_size / sizeof(struct spm_ip_hash_bucket);
        if (new_count > max_buckets) new_count = (uint32_t)max_buckets;
        if (new_count > old_count) {
            struct spm_ip_hash_bucket* tmp = calloc(new_count, sizeof(struct spm_ip_hash_bucket));
            if (tmp) {
                /* mark rehashing flag */
                shm_mgr->metadata->reserved |= 1ULL;
                acquire_global_lock(shm_mgr);
                /* redistribute */
                struct spm_ip_hash_bucket* old_buckets = (struct spm_ip_hash_bucket*)((uintptr_t)shm_mgr->base_address + shm_mgr->metadata->name_index_offset);
                for (uint32_t i=0;i<old_count;i++) {
                    uint64_t off = old_buckets[i].head_offset;
                    while (off) {
                        struct spm_ip_hash_node* node = offset_to_ptr(shm_mgr, off);
                        uint64_t next = node->next_offset;
                        char* nbuf = (char*)(node + 1);
                        uint32_t nl2 = node->name_length;
                        uint32_t h2 = spm_ip_hash_name(nbuf, nl2);
                        uint32_t ni = h2 % new_count;
                        node->next_offset = tmp[ni].head_offset;
                        tmp[ni].head_offset = off;
                        off = next;
                    }
                }
                /* copy back into reserved bucket area */
                void* dest = (void*)((uintptr_t)shm_mgr->base_address + shm_mgr->metadata->name_index_offset);
                memcpy(dest, tmp, new_count * sizeof(struct spm_ip_hash_bucket));
                /* zero remaining buckets region if any */
                if (new_count < old_count) {
                    memset((uint8_t*)dest + new_count * sizeof(struct spm_ip_hash_bucket), 0,
                           (old_count - new_count) * sizeof(struct spm_ip_hash_bucket));
                }
                shm_mgr->metadata->name_bucket_count = new_count;
                shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);
                /* clear rehash flag */
                shm_mgr->metadata->reserved &= ~1ULL;
                release_global_lock(shm_mgr);
                free(tmp);
            }
        }
    }

    /* allocate data first (so allocator/global lock used for data allocation as before) */
    void* addr;
    if (spm_ip_shm_allocate(shm_mgr, size, &addr) != SPM_IP_SUCCESS) return SPM_IP_FAILED;

    /* allocate node in data area */
    size_t node_size = sizeof(struct spm_ip_hash_node) + nl + 1;
    void* node_mem;
    if (spm_ip_shm_allocate(shm_mgr, node_size, &node_mem) != SPM_IP_SUCCESS) {
        /* rollback data allocation */
        spm_ip_shm_deallocate(shm_mgr, addr);
        return SPM_IP_FAILED;
    }

    struct spm_ip_hash_node* node = (void*)node_mem;
    node->name_length = (uint32_t)nl;
    node->data_offset = ptr_to_offset(shm_mgr, addr);
    char* nbuf = (char*)(node + 1);
    memcpy(nbuf, name, nl+1);
    node->checksum = calculate_checksum_bytes(node, sizeof(*node) + nl +1);

    /* Recompute bucket index now that allocations are complete and any concurrent
     * rehash may have finished. If no buckets are available fail safely and roll
     * back the allocations to avoid dereferencing a NULL bucket pointer.
     */
    if (shm_mgr->metadata->name_bucket_count == 0) {
        /* rollback allocations */
        spm_ip_shm_deallocate(shm_mgr, addr);
        spm_ip_shm_deallocate(shm_mgr, node);
        return SPM_IP_FAILED;
    }
    bucket_idx = hash % shm_mgr->metadata->name_bucket_count;

    /* insert into bucket using bucket-level lock (with defensive bounds checks) */
    struct spm_ip_hash_bucket* b = get_bucket(shm_mgr, bucket_idx);
    if (!b) {
        /* defensive: rollback if bucket pointer invalid */
        spm_ip_shm_deallocate(shm_mgr, addr);
        spm_ip_shm_deallocate(shm_mgr, node);
        return SPM_IP_FAILED;
    }

    /* Ensure the bucket pointer actually lies inside the reserved name-index region.
     * This prevents a corrupted bucket index or bad metadata from causing writes that
     * overlap the global_lock or other metadata fields.
     */
    {
        uintptr_t nb_base = (uintptr_t)shm_mgr->base_address + shm_mgr->metadata->name_index_offset;
        uintptr_t nb_end = nb_base + shm_mgr->metadata->name_index_size;
        if ((uintptr_t)b < nb_base || ((uintptr_t)b + sizeof(*b)) > nb_end) {
            /* rollback allocations */
            spm_ip_shm_deallocate(shm_mgr, addr);
            spm_ip_shm_deallocate(shm_mgr, node);
            return SPM_IP_FAILED;
        }
    }

    /* Validate the node offset lies in the data region before storing it into the bucket. */
    {
        spm_ip_shm_offset_t node_off = ptr_to_offset(shm_mgr, node);
        if (node_off < shm_mgr->metadata->data_offset || node_off >= shm_mgr->size) {
            spm_ip_shm_deallocate(shm_mgr, addr);
            spm_ip_shm_deallocate(shm_mgr, node);
            return SPM_IP_FAILED;
        }

        bucket_lock(shm_mgr, b);
        node->next_offset = b->head_offset;
        b->head_offset = node_off;
        /* Maintain bucket count for bookkeeping */
        b->count++;
        bucket_unlock(b);
    }

    shm_mgr->metadata->name_index_count++;
    shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);

    *address = addr;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_find_address_by_name(spm_ip_shm_mgr_t* shm_mgr, const char* name, void** address) {
    if (!shm_mgr || !name || !address) return SPM_IP_FAILED;
    size_t nl = strlen(name);
    uint32_t hash = spm_ip_hash_name(name, nl);
    if (shm_mgr->metadata->name_bucket_count==0) return SPM_IP_FAILED;
    uint32_t bucket = hash % shm_mgr->metadata->name_bucket_count;
    struct spm_ip_hash_bucket* b = get_bucket(shm_mgr, bucket);
    if (!b) return SPM_IP_FAILED; /* defensive: invalid bucket pointer */
    bucket_lock(shm_mgr, b);
    uint64_t off = b->head_offset;
    while (off) {
        struct spm_ip_hash_node* node = offset_to_ptr(shm_mgr, off);
        if (!node) break;
        char* nbuf = (char*)(node +1);
        if (node->name_length==nl && memcmp(nbuf, name, nl)==0) {
            void* addr = offset_to_ptr(shm_mgr, node->data_offset);
            bucket_unlock(b);
            *address = addr;
            return SPM_IP_SUCCESS;
        }
        off = node->next_offset;
    }
    bucket_unlock(b);
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_shm_named_deallocate(spm_ip_shm_mgr_t* shm_mgr, const char* name) {
    if (!shm_mgr || !name) return SPM_IP_FAILED;
    size_t nl = strlen(name);
    if (shm_mgr->metadata->name_bucket_count==0) return SPM_IP_FAILED;
    uint32_t hash = spm_ip_hash_name(name, nl);
    uint32_t bucket = hash % shm_mgr->metadata->name_bucket_count;
    struct spm_ip_hash_bucket* b = get_bucket(shm_mgr, bucket);
    if (!b) return SPM_IP_FAILED; /* defensive */
    bucket_lock(shm_mgr, b);
    uint64_t prev = 0; uint64_t cur = b->head_offset;
    while (cur) {
        struct spm_ip_hash_node* node = offset_to_ptr(shm_mgr, cur);
        if (!node) break;
        char* nbuf = (char*)(node+1);
        uint64_t next = node->next_offset;
        if (node->name_length==nl && memcmp(nbuf,name,nl)==0) {
            /* remove from list */
            if (prev==0) b->head_offset = next;
            else {
                struct spm_ip_hash_node* pnode = offset_to_ptr(shm_mgr, prev);
                if (pnode) pnode->next_offset = next;
            }
            bucket_unlock(b);
            /* free data */
            void* data = offset_to_ptr(shm_mgr, node->data_offset);
            spm_ip_shm_deallocate(shm_mgr, data);
            /* free node */
            spm_ip_shm_deallocate(shm_mgr, node);
            if (shm_mgr->metadata->name_index_count>0) shm_mgr->metadata->name_index_count--;
            shm_mgr->metadata->checksum = calculate_metadata_checksum(shm_mgr->metadata);
            return SPM_IP_SUCCESS;
        }
        prev = cur; cur = next;
    }
    bucket_unlock(b);
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_get_address_from_offset(spm_ip_shm_mgr_t* shm_mgr, const spm_ip_shm_offset_t offset, void** address) {
    if (!shm_mgr || !address) return SPM_IP_FAILED;
    if (offset==0 || offset >= shm_mgr->size) return SPM_IP_FAILED;
    if (offset < shm_mgr->metadata->data_offset) return SPM_IP_FAILED;
    void* p = offset_to_ptr(shm_mgr, offset);
    if (!p) return SPM_IP_FAILED;
    if (((uintptr_t)p) % SPM_IP_MIN_ALIGNMENT != 0) return SPM_IP_FAILED;
    *address = p;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_get_offset_from_address(spm_ip_shm_mgr_t* shm_mgr, const void* address, spm_ip_shm_offset_t* offset) {
    if (!shm_mgr || !address || !offset) return SPM_IP_FAILED;
    if (address < shm_mgr->base_address) return SPM_IP_FAILED;
    uintptr_t addr = (uintptr_t)address;
    uintptr_t base = (uintptr_t)shm_mgr->base_address;
    if (addr < base + shm_mgr->metadata->data_offset) return SPM_IP_FAILED;
    if (addr >= base + shm_mgr->size) return SPM_IP_FAILED;
    if ((addr - base) % SPM_IP_MIN_ALIGNMENT != 0) return SPM_IP_FAILED;
    *offset = (spm_ip_shm_offset_t)(addr - base);
    return SPM_IP_SUCCESS;
}

SPM_IP_API size_t spm_ip_get_metadata_size(void) {
    return 152;
}

/* Mutex (user-space) implementation stored in shared memory */
struct spm_ip_mutex {
    uint32_t lock;
    uint32_t owner_pid;
    uint32_t lock_count;
    uint32_t waiter_count;
    uint64_t name_offset;
};

SPM_IP_API spm_ip_error_t spm_ip_named_mutex_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex) {
    if (!shm_mgr || !name || !mutex) return SPM_IP_FAILED;
    size_t n = strlen(name);
    size_t sz = sizeof(struct spm_ip_mutex) + n +1;
    void* mem;
    if (spm_ip_shm_allocate(shm_mgr, sz, &mem) != SPM_IP_SUCCESS) return SPM_IP_FAILED;
    struct spm_ip_mutex* m = (struct spm_ip_mutex*)mem;
    memset(m,0,sizeof(*m));
    char* s = (char*)(m+1);
    memcpy(s, name, n+1);
    m->name_offset = ptr_to_offset(shm_mgr, m);
    /* register in sync-object registry */
    if (register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_MUTEX, name, m->name_offset) != SPM_IP_SUCCESS) {
        /* registration failed, but mutex object still valid; continue */
    }
    platform_flush(shm_mgr->base_address, (size_t)shm_mgr->metadata->data_offset);
    *mutex = (spm_ip_mutex_t*)m;
    return SPM_IP_SUCCESS;
}

SPM_IP_API spm_ip_error_t spm_ip_named_mutex_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_mutex_t** mutex) {
    if (!shm_mgr || !name || !mutex) return SPM_IP_FAILED;
    struct spm_ip_sync_object_entry* e = NULL;
    spm_ip_shm_offset_t eoff = 0;

    /* Reader-side retry loop: on Windows there can be a short visibility delay
     * after the creator publishes a registry entry (or performs lazy-publish).
     * Retry for a bounded time waiting for the entry to appear or for the
     * entry to gain a non-zero object_offset.
     */
    const int MAX_WAIT_MS = 50;
    const int SLEEP_MS = 1;
    int waited = 0;
    while (waited < MAX_WAIT_MS) {
        {
            uint64_t _t = current_time_ms();
            uint32_t _cs = atomic_load((atomic_uint_t*)&shm_mgr->metadata->checksum);
            uint32_t _sc = atomic_load((atomic_uint_t*)&shm_mgr->metadata->sync_obj_count);
            fprintf(stderr, "spm_ip_named_mutex_find: waited=%dms time=%llu checksum=%u sync_obj_count=%u\n",
                    waited, (unsigned long long)_t, (unsigned)_cs, (unsigned)_sc);
        }
        if (find_sync_object_by_name(shm_mgr, name, &e, &eoff) == SPM_IP_SUCCESS) {
            if (e->type == SPM_IP_SYNC_TYPE_MUTEX && e->object_offset != 0) {
                void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)e->object_offset);
                if (p) { *mutex = (spm_ip_mutex_t*)p; return SPM_IP_SUCCESS; }
            }
            /* Found an entry but object_offset==0 (lazy publish) or not usable yet.
             * Fall through to wait+retry.
             */
        }
        /* Sleep briefly and retry */
                platform_sleep_ms(SLEEP_MS);
                waited += SLEEP_MS;
    }

    /* fallback: not found or not ready in time */
    return SPM_IP_FAILED;
}
/* 销毁命名互斥量/信号量/条件变量实现
 *
 * 说明：
 *  - 如果同步对象为 inline（e->object_offset != 0），销毁其内部资源并释放共享内存。
 *  - 在修改注册表（将 entry 标记为无效）时持有全局锁，修改后更新 metadata 校验和并释放全局锁。
 *  - 对于 OS 命名对象（e->object_offset == 0），根据平台尝试执行相应的 "unlink/close" 操作（best-effort），
 *    同时将注册表条目标记为无效以避免后续查找命中。
 */

/* Helper: mark registry entry invalid under global lock (updates metadata checksum)
 * Extended behavior:
 *  - Marks the entry invalid (type=0, object_offset=0).
 *  - If the invalidated entry is at the tail of the registry, reclaim trailing
 *    invalidated entries by shrinking sync_obj_count so space becomes available
 *    for future appends. This compaction only runs while holding the global lock.
 */
static void invalidate_sync_object_entry(spm_ip_shm_mgr_t* mgr, struct spm_ip_sync_object_entry* e) {
    if (!mgr || !mgr->metadata || !e) return;
    struct spm_ip_metadata_header* m = mgr->metadata;
    uint8_t* base = (uint8_t*)mgr->base_address;

    /* Mark entry invalid */
    e->type = 0;
    e->object_offset = 0;

    /* Attempt to reclaim trailing invalidated entries if caller holds the global lock.
     * We detect the tail by scanning entries and comparing positions. This is best-effort
     * compaction to make space available without a full registry rebuild.
     */
    uint32_t used = m->sync_obj_count;
    if (used == 0) {
        /* nothing to do */
        m->checksum = calculate_metadata_checksum(m);
        return;
    }

    /* Compute position of this entry relative to sync_obj_offset (defensive) */
    uintptr_t eaddr = (uintptr_t)e;
    uintptr_t base_addr = (uintptr_t)base;
    if (eaddr < base_addr + m->sync_obj_offset || eaddr >= base_addr + m->sync_obj_offset + used) {
        /* entry pointer not within registry region (defensive) */
        m->checksum = calculate_metadata_checksum(m);
        return;
    }
    uint32_t pos = (uint32_t)(eaddr - (base_addr + m->sync_obj_offset));

    /* If this entry is not at or before the tail, still update checksum and return.
     * Otherwise loop to remove trailing invalidated entries.
     */
    /* Helper to find the last entry start position given used bytes */
    /* We'll implement inline: scan from 0 to used to locate last entry start */
    uint32_t scan_pos = 0;
    uint32_t last_pos = 0;
    while (scan_pos + sizeof(struct spm_ip_sync_object_entry) <= used) {
        struct spm_ip_sync_object_entry* ce = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + scan_pos);
        uint32_t cnl = ce->name_length;
        uint32_t csize = (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + cnl + 1);
        if (scan_pos + csize > used) break; /* truncated */
        last_pos = scan_pos;
        scan_pos += csize;
    }

    /* If our invalidated entry isn't at the tail, just update checksum and return.
     * If it is at tail (pos == last_pos), attempt to shrink used by trimming consecutive
     * trailing entries that are invalid (type == 0).
     */
    if (pos != last_pos) {
        m->checksum = calculate_metadata_checksum(m);
        return;
    }

    /* Trim trailing invalidated entries */
    while (used > 0) {
        /* find last entry (re-scan to be safe) */
        uint32_t p = 0;
        uint32_t lp = 0;
        while (p + sizeof(struct spm_ip_sync_object_entry) <= used) {
            struct spm_ip_sync_object_entry* ce = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + p);
            uint32_t cnl = ce->name_length;
            uint32_t csize = (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + cnl + 1);
            if (p + csize > used) break;
            lp = p;
            p += csize;
        }
        if (lp + sizeof(struct spm_ip_sync_object_entry) > used) break; /* nothing valid */
        struct spm_ip_sync_object_entry* le = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + lp);
        uint32_t lnl = le->name_length;
        uint32_t lsize = (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + lnl + 1);
        /* If last entry is invalid (type==0), drop it */
        if (le->type == 0) {
            used -= lsize;
            /* continue to next trailing entry */
        } else {
            break;
        }
    }

    /* Commit reclaimed size if changed */
    if (used != m->sync_obj_count) {
        m->sync_obj_count = used;
        fprintf(stderr, "invalidate_sync_object_entry: reclaimed trailing registry bytes, new sync_obj_count=%u\n", used);
    }

    m->checksum = calculate_metadata_checksum(m);
}

/* Mutex destroy */
SPM_IP_API spm_ip_error_t spm_ip_named_mutex_destroy(spm_ip_shm_mgr_t* shm_mgr, const char* name) {
    if (!shm_mgr || !name) return SPM_IP_FAILED;
    struct spm_ip_sync_object_entry* e = NULL;
    spm_ip_shm_offset_t eoff = 0;
    if (find_sync_object_by_name(shm_mgr, name, &e, &eoff) != SPM_IP_SUCCESS) return SPM_IP_FAILED;
    if (e->type != SPM_IP_SYNC_TYPE_MUTEX) return SPM_IP_FAILED;

    /* If inline object stored in shared memory, destroy and deallocate it */
    if (e->object_offset != 0) {
        /* Protect registry update with global lock */
        acquire_global_lock(shm_mgr);
        /* Re-read entry pointer in case mapping changed (defensive) */
        struct spm_ip_sync_object_entry* re = (struct spm_ip_sync_object_entry*)((uintptr_t)shm_mgr->base_address + eoff);
        if (!re) { release_global_lock(shm_mgr); return SPM_IP_FAILED; }
        /* get pointer to mutex object */
        void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)re->object_offset);
        if (!p) { release_global_lock(shm_mgr); return SPM_IP_FAILED; }
        struct spm_ip_mutex* mut = (struct spm_ip_mutex*)p;
        /* ensure not locked by someone else */
        uint32_t owner = atomic_load((atomic_uint_t*)&mut->owner_pid);
        uint32_t lock = atomic_load((atomic_uint_t*)&mut->lock);
        if (owner != 0 || lock != 0) { release_global_lock(shm_mgr); return SPM_IP_FAILED; }
        /* mark registry entry invalid and update checksum */
        invalidate_sync_object_entry(shm_mgr, re);
        release_global_lock(shm_mgr);
        /* now free the mutex memory (deallocate will acquire global lock internally) */
        return spm_ip_shm_deallocate(shm_mgr, mut);
    } else {
        /* object_offset==0: platform-level named mutex (best-effort) */
#ifdef _WIN32
        char norm_name[SPM_IP_MAX_NAME_LEN+1];
        if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
        /* Try to open the named mutex and close it (best-effort) */
        HANDLE h = OpenMutexA(MUTEX_ALL_ACCESS, FALSE, norm_name);
        acquire_global_lock(shm_mgr);
        invalidate_sync_object_entry(shm_mgr, e);
        release_global_lock(shm_mgr);
        if (h) { CloseHandle(h); return SPM_IP_SUCCESS; }
        /* If cannot open, still consider registry entry removed but return failed to indicate OS resource missing */
        return SPM_IP_FAILED;
#else
        /* POSIX: no well-known OS-named mutex fallback implemented; just invalidate registry if present */
        acquire_global_lock(shm_mgr);
        invalidate_sync_object_entry(shm_mgr, e);
        release_global_lock(shm_mgr);
        return SPM_IP_SUCCESS;
#endif
    }
}

/* spm_ip_named_semaphore_destroy moved below the semaphore struct definition to avoid
   'invalid use of undefined type' build errors. */

/* spm_ip_named_condition_destroy moved below the condition struct definition to avoid
   'invalid use of undefined type' build errors. */

/* 获取当前进程ID函数
 * 返回当前进程的ID，转换为32位无符号整数
 * 返回值：
 *   当前进程ID
 */
static uint32_t get_current_pid_u32(void) {
#ifdef _WIN32
    return (uint32_t)GetCurrentProcessId();
#else
    return (uint32_t)getpid();
#endif
}

/* 检查进程是否运行函数
 * 检查具有给定PID的进程是否仍在运行（尽力而为）
 * 参数：
 *   pid - 要检查的进程ID
 * 返回值：
 *   进程在运行返回 true，否则返回 false
 */
static bool is_process_running(uint32_t pid) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD exit_code = 0;
    BOOL ok = GetExitCodeProcess(h, &exit_code);
    CloseHandle(h);
    return ok && exit_code == STILL_ACTIVE;
#else
    if (pid == 0) return false;
    int r = kill((pid_t)pid, 0);
    return (r == 0) || (errno == EPERM);
#endif
}

/* 恢复崩溃锁函数
 * 尽力而为：扫描数据区域中的互斥量对象，并释放由已崩溃进程持有的锁。
 * 这是一种启发式方法，可能找不到所有同步对象；它旨在作为 open_shm() 期间的紧急恢复步骤。
 * 参数：
 *   mgr - 共享内存管理器
 */
static void spm_ip_recover_crashed_locks(spm_ip_shm_mgr_t* mgr) {
    if (!mgr || !mgr->metadata) return;
    struct spm_ip_metadata_header* m = mgr->metadata;
    uint8_t* base = (uint8_t*)mgr->base_address;
    uint32_t used = m->sync_obj_count;
    uint32_t pos = 0;
    while (pos + sizeof(struct spm_ip_sync_object_entry) <= used) {
        struct spm_ip_sync_object_entry* e = (struct spm_ip_sync_object_entry*)(base + m->sync_obj_offset + pos);
        uint32_t nl = e->name_length;
        if (pos + sizeof(struct spm_ip_sync_object_entry) + nl + 1 > used) break;
        if (e->type == SPM_IP_SYNC_TYPE_MUTEX && e->object_offset != 0) {
            struct spm_ip_mutex* mut = (struct spm_ip_mutex*)offset_to_ptr(mgr, (spm_ip_shm_offset_t)e->object_offset);
            if (mut) {
                uint32_t owner = atomic_load((atomic_uint_t*)&mut->owner_pid);
                if (owner != 0 && !is_process_running(owner)) {
                    /* 清除锁状态 */
                    atomic_store((atomic_uint_t*)&mut->lock, 0);
                    mut->owner_pid = 0;
                    mut->lock_count = 0;
                    uint32_t waiters = atomic_load((atomic_uint_t*)&mut->waiter_count);
                    if (waiters > 0) {
                        platform_specific_wake(&mut->lock, (int)waiters);
                    }
                }
            }
        }
        pos += (uint32_t)(sizeof(struct spm_ip_sync_object_entry) + nl + 1);
    }
}

SPM_IP_API spm_ip_error_t spm_ip_mutex_lock(spm_ip_mutex_t* mutex) {
    if (!mutex) return SPM_IP_FAILED;
    struct spm_ip_mutex* m = (struct spm_ip_mutex*)mutex;
    uint32_t pid = get_current_pid_u32();
    uint32_t expected = 0;
    if (atomic_compare_exchange_strong((atomic_uint_t*)&m->lock, &expected, 1)) {
        m->owner_pid = pid; m->lock_count = 1; return SPM_IP_SUCCESS;
    }
    if (m->owner_pid == pid) { if (m->lock_count < UINT32_MAX) { m->lock_count++; return SPM_IP_SUCCESS;} else return SPM_IP_FAILED; }
    atomic_fetch_add((atomic_uint_t*)&m->waiter_count, 1);
    while (1) {
        expected = 0;
        if (atomic_compare_exchange_strong((atomic_uint_t*)&m->lock, &expected, 1)) {
            atomic_fetch_sub((atomic_uint_t*)&m->waiter_count, 1);
            m->owner_pid = pid; m->lock_count = 1; return SPM_IP_SUCCESS;
        }
        platform_specific_wait(&m->lock, 1);
    }
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_mutex_unlock(spm_ip_mutex_t* mutex) {
    if (!mutex) return SPM_IP_FAILED;
    struct spm_ip_mutex* m = (struct spm_ip_mutex*)mutex;
    uint32_t pid = get_current_pid_u32();
    if (m->owner_pid != pid) return SPM_IP_FAILED;
    if (m->lock_count > 1) { m->lock_count--; return SPM_IP_SUCCESS; }

    /* Clear ownership */
    m->owner_pid = 0;
    m->lock_count = 0;

    /* Decrement waiter count only if there are waiters (avoid underflow). */
    uint32_t prev_waiters = atomic_load((atomic_uint_t*)&m->waiter_count);
    if (prev_waiters > 0) {
        prev_waiters = atomic_fetch_sub((atomic_uint_t*)&m->waiter_count, 1);
    }

    /* Release the lock and wake one waiter if present */
    atomic_store((atomic_uint_t*)&m->lock, 0);
    if (prev_waiters > 0) {
        platform_specific_wake(&m->lock, 1);
    }

    return SPM_IP_SUCCESS;
}

/* 信号量和条件变量：在 POSIX 上支持两种后端：
 *  - 存储在共享内存中的内联 sem_t（使用 sem_init 并设置 pshared=1）
 *  - 通过 sem_open 的操作系统命名信号量 -> sem_t*
 *
 * 该结构体为 sem_open 后端存储一个指针（sem_ptr != NULL），并为共享内存后端存储一个内联 sem 对象（sem_ptr == NULL）。
 */
struct spm_ip_semaphore {
#ifdef _WIN32
    HANDLE handle;        /* Windows 信号量句柄 */
#else
    sem_t* sem_ptr;      /* 使用 sem_open 支持的信号量时非 NULL */
    sem_t  sem_inline;   /* 内联信号量（当 sem_ptr == NULL 时使用） */
#endif
    uint64_t name_offset; /* 名称偏移量 */
};

/* Semaphore destroy implementation (moved here so the full struct definition is visible) */
SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_destroy(spm_ip_shm_mgr_t* shm_mgr, const char* name) {
    if (!shm_mgr || !name) return SPM_IP_FAILED;
    struct spm_ip_sync_object_entry* e = NULL;
    spm_ip_shm_offset_t eoff = 0;
    if (find_sync_object_by_name(shm_mgr, name, &e, &eoff) != SPM_IP_SUCCESS) return SPM_IP_FAILED;
    if (e->type != SPM_IP_SYNC_TYPE_SEMAPHORE) return SPM_IP_FAILED;

    if (e->object_offset != 0) {
        acquire_global_lock(shm_mgr);
        struct spm_ip_sync_object_entry* re = (struct spm_ip_sync_object_entry*)((uintptr_t)shm_mgr->base_address + eoff);
        if (!re) { release_global_lock(shm_mgr); return SPM_IP_FAILED; }
        void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)re->object_offset);
        if (!p) { release_global_lock(shm_mgr); return SPM_IP_FAILED; }
        struct spm_ip_semaphore* s = (struct spm_ip_semaphore*)p;
#ifdef _WIN32
        /* Windows inline semaphore not used in this implementation path; but handle defensively */
        /* mark registry invalid then release lock */
        invalidate_sync_object_entry(shm_mgr, re);
        release_global_lock(shm_mgr);
        /* nothing platform-specific to destroy for a Windows inline-case here */
        (void)s;
        return SPM_IP_SUCCESS;
#else
        /* POSIX inline semaphore: ensure safe to destroy (best-effort) */
        /* mark registry invalid and release global lock before destroying/deallocating */
        invalidate_sync_object_entry(shm_mgr, re);
        release_global_lock(shm_mgr);
        if (s->sem_ptr == NULL) {
            sem_destroy(&s->sem_inline);
            return spm_ip_shm_deallocate(shm_mgr, s);
        } else {
            /* sem_ptr != NULL implies this object was not inline (unexpected), just free */
            return spm_ip_shm_deallocate(shm_mgr, s);
        }
#endif
    } else {
        /* object_offset == 0 => OS-named semaphore: attempt sem_unlink (POSIX) or CloseHandle (Windows) */
#ifdef _WIN32
        char norm_name[SPM_IP_MAX_NAME_LEN+1];
        if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
        HANDLE h = OpenSemaphoreA(SEMAPHORE_ALL_ACCESS, FALSE, norm_name);
        acquire_global_lock(shm_mgr);
        invalidate_sync_object_entry(shm_mgr, e);
        release_global_lock(shm_mgr);
        if (h) { CloseHandle(h); return SPM_IP_SUCCESS; }
        return SPM_IP_FAILED;
#else
        char norm_name[SPM_IP_MAX_NAME_LEN+1];
        if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
        int r = sem_unlink(norm_name);
        acquire_global_lock(shm_mgr);
        invalidate_sync_object_entry(shm_mgr, e);
        release_global_lock(shm_mgr);
        if (r == 0 || errno == ENOENT) return SPM_IP_SUCCESS;
        return SPM_IP_FAILED;
#endif
    }
}

SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore, int init_val) {
    if (!shm_mgr || !name || !semaphore) return SPM_IP_FAILED;
#ifdef _WIN32
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    HANDLE h = CreateSemaphoreA(NULL, init_val, INT_MAX, norm_name);
    if (!h) return SPM_IP_FAILED;
    struct spm_ip_semaphore* s = malloc(sizeof(*s)); s->handle = h; s->name_offset=0;
    /* register name in registry (object_offset unused for OS semaphores) */
    register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_SEMAPHORE, name, 0);
    platform_flush(shm_mgr->base_address, (size_t)shm_mgr->metadata->data_offset);
    *semaphore = (spm_ip_semaphore_t*)s;
    return SPM_IP_SUCCESS;
#else
    /* POSIX: attempt to honor existing registry entry first to avoid creating
     * duplicate semaphore objects that other processes will use.
     *
     * If a registry entry exists with a non-zero object_offset, return a pointer
     * to that inline semaphore instead of allocating a new one. This prevents
     * create/find races where multiple processes create separate inline semaphores
     * but the registry points at one of them, causing post/wait to operate on
     * different semaphore instances (deadlock).
     */

    /* Check registry for existing semaphore entry */
    struct spm_ip_sync_object_entry* existing = NULL;
    if (find_sync_object_by_name(shm_mgr, name, &existing, NULL) == SPM_IP_SUCCESS) {
        if (existing->type == SPM_IP_SYNC_TYPE_SEMAPHORE && existing->object_offset != 0) {
            void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)existing->object_offset);
            if (p) {
                fprintf(stderr, "named_semaphore_create: registry already has semaphore '%s' at offset=%llu -> %p, returning existing\n",
                        name, (unsigned long long)existing->object_offset, p);
                *semaphore = (spm_ip_semaphore_t*)p;
                return SPM_IP_SUCCESS;
            }
        }
    }

    /* No existing usable registry entry: allocate a new inline semaphore in shared memory */
    size_t n = strlen(name);
    size_t sz = sizeof(struct spm_ip_semaphore) + n + 1;
    void* mem;
    /* Allocate raw bytes from shared allocator */
    if (spm_ip_shm_allocate(shm_mgr, sz, &mem) != SPM_IP_SUCCESS) {
        return SPM_IP_FAILED;
    }
    struct spm_ip_semaphore* s = (struct spm_ip_semaphore*)mem;
    /* Initialize inline semaphore in shared memory with pshared = 1 */
    if (sem_init(&s->sem_inline, 1, (unsigned)init_val) != 0) {
        /* rollback allocation */
        spm_ip_shm_deallocate(shm_mgr, mem);
        return SPM_IP_FAILED;
    }
    /* indicate inline backend */
    s->sem_ptr = NULL;
    char* sname = (char*)(s + 1);
    memcpy(sname, name, n + 1);
    s->name_offset = ptr_to_offset(shm_mgr, s);

    /* Attempt to register into the sync-object registry. If registration fails
     * because an existing entry with a non-zero object_offset is present (race),
     * prefer the existing registered object and clean up the one just created.
     */
    if (register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_SEMAPHORE, name, s->name_offset) != SPM_IP_SUCCESS) {
        /* Try to find the existing registry entry and use it if available */
        struct spm_ip_sync_object_entry* e = NULL;
        if (find_sync_object_by_name(shm_mgr, name, &e, NULL) == SPM_IP_SUCCESS && e->type == SPM_IP_SYNC_TYPE_SEMAPHORE && e->object_offset != 0) {
            void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)e->object_offset);
            if (p) {
                /* Cleanup newly created semaphore and return existing one */
                sem_destroy(&s->sem_inline);
                spm_ip_shm_deallocate(shm_mgr, mem);
                fprintf(stderr, "named_semaphore_create: race detected, using existing registry entry at offset=%llu -> %p\n",
                        (unsigned long long)e->object_offset, p);
                *semaphore = (spm_ip_semaphore_t*)p;
                return SPM_IP_SUCCESS;
            }
        }
        /* Registration failed and no usable existing entry found: cleanup and fail */
        sem_destroy(&s->sem_inline);
        spm_ip_shm_deallocate(shm_mgr, mem);
        return SPM_IP_FAILED;
    }

    fprintf(stderr, "named_semaphore_create: name='%s' object_offset=%llu mem_ptr=%p init_val=%d (inline)\n",
            name, (unsigned long long)s->name_offset, (void*)s, init_val);
    *semaphore = (spm_ip_semaphore_t*)s;
    return SPM_IP_SUCCESS;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_named_semaphore_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_semaphore_t** semaphore) {
    if (!shm_mgr || !name || !semaphore) return SPM_IP_FAILED;
    struct spm_ip_sync_object_entry* e = NULL;

    /* Retry loop to tolerate short visibility delays when a creator registers the semaphore. */
    const int MAX_WAIT_MS = 50;
    const int SLEEP_MS = 1;
    int waited = 0;
    while (waited < MAX_WAIT_MS) {
        {
            uint64_t _t = current_time_ms();
            uint32_t _cs = atomic_load((atomic_uint_t*)&shm_mgr->metadata->checksum);
            uint32_t _sc = atomic_load((atomic_uint_t*)&shm_mgr->metadata->sync_obj_count);
            fprintf(stderr, "spm_ip_named_semaphore_find: waited=%dms time=%llu checksum=%u sync_obj_count=%u\n",
                    waited, (unsigned long long)_t, (unsigned)_cs, (unsigned)_sc);
        }
        if (find_sync_object_by_name(shm_mgr, name, &e, NULL) == SPM_IP_SUCCESS) {
            fprintf(stderr, "named_semaphore_find: registry hit for name='%s' type=%u object_offset=%llu\n",
                    name, (unsigned)e->type, (unsigned long long)e->object_offset);
            if (e->type == SPM_IP_SYNC_TYPE_SEMAPHORE) {
#ifdef _WIN32
                char norm_name[SPM_IP_MAX_NAME_LEN+1];
                if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
                HANDLE h = OpenSemaphoreA(SEMAPHORE_ALL_ACCESS, FALSE, norm_name);
                if (!h) return SPM_IP_FAILED;
                struct spm_ip_semaphore* s = malloc(sizeof(*s)); s->handle = h; s->name_offset=0;
                *semaphore = (spm_ip_semaphore_t*)s;
                return SPM_IP_SUCCESS;
#else
                if (e->object_offset != 0) {
                    /* Return pointer to the semaphore object stored in shared memory */
                    void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)e->object_offset);
                    if (!p) {
                        fprintf(stderr, "named_semaphore_find: offset_to_ptr returned NULL for offset=%llu\n", (unsigned long long)e->object_offset);
                        return SPM_IP_FAILED;
                    }
                    struct spm_ip_semaphore* s = (struct spm_ip_semaphore*)p;
                    fprintf(stderr, "named_semaphore_find: returning inline sem at %p (name_offset=%llu)\n", p, (unsigned long long)e->object_offset);
                    *semaphore = (spm_ip_semaphore_t*)p;
                    return SPM_IP_SUCCESS;
                } else {
                    /* Registry entry present but object_offset==0: fall back to OS-named semaphore via sem_open */
                    char norm_name[SPM_IP_MAX_NAME_LEN+1];
                    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
                    sem_t* sem = sem_open(norm_name, 0);
                    if (sem != SEM_FAILED) {
                        struct spm_ip_semaphore* s = malloc(sizeof(*s));
                        if (!s) {
                            sem_close(sem);
                            return SPM_IP_FAILED;
                        }
                        s->sem_ptr = sem;
                        s->name_offset = 0;
                        fprintf(stderr, "named_semaphore_find: falling back to sem_open for name='%s', sem=%p\n", name, (void*)sem);
                        *semaphore = (spm_ip_semaphore_t*)s;
                        return SPM_IP_SUCCESS;
                    } else {
                        fprintf(stderr, "named_semaphore_find: sem_open fallback failed for name='%s'\n", name);
                        return SPM_IP_FAILED;
                    }
                }
#endif
            }
        } else {
            fprintf(stderr, "named_semaphore_find: registry miss for name='%s' (attempt, waited=%dms)\n", name, waited);
        }

        platform_sleep_ms(SLEEP_MS);
        waited += SLEEP_MS;
    }

    /* not found in registry or unsupported case after waiting */
    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_post(spm_ip_semaphore_t* semaphore) {
    if (!semaphore) return SPM_IP_FAILED;
#ifdef _WIN32
    struct spm_ip_semaphore* s = (void*)semaphore;
    if (!ReleaseSemaphore(s->handle,1,NULL)) return SPM_IP_FAILED;
    return SPM_IP_SUCCESS;
#else
    struct spm_ip_semaphore* s = (void*)semaphore;
    sem_t* target = s->sem_ptr ? s->sem_ptr : &s->sem_inline;
    if (sem_post(target) == 0) return SPM_IP_SUCCESS;
    return SPM_IP_FAILED;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_wait(spm_ip_semaphore_t* semaphore) {
    if (!semaphore) return SPM_IP_FAILED;
#ifdef _WIN32
    struct spm_ip_semaphore* s=(void*)semaphore;
    DWORD r = WaitForSingleObject(s->handle, INFINITE);
    return (r==WAIT_OBJECT_0)?SPM_IP_SUCCESS:SPM_IP_FAILED;
#else
    struct spm_ip_semaphore* s=(void*)semaphore;
    sem_t* target = s->sem_ptr ? s->sem_ptr : &s->sem_inline;
    return (sem_wait(target) == 0) ? SPM_IP_SUCCESS : SPM_IP_FAILED;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_semaphore_try_wait(spm_ip_semaphore_t* semaphore, bool* success) {
    if (!semaphore || !success) return SPM_IP_FAILED;
#ifdef _WIN32
    struct spm_ip_semaphore* s=(void*)semaphore;
    DWORD r = WaitForSingleObject(s->handle, 0);
    *success = (r==WAIT_OBJECT_0);
    return SPM_IP_SUCCESS;
#else
    struct spm_ip_semaphore* s=(void*)semaphore;
    sem_t* target = s->sem_ptr ? s->sem_ptr : &s->sem_inline;
    int r = sem_trywait(target);
    *success = (r==0);
    return SPM_IP_SUCCESS;
#endif
}

/* 条件变量：使用操作系统原语简化（POSIX 共享内存中的 pthread_cond 或 Windows 事件） */
struct spm_ip_condition {
#ifdef _WIN32
    HANDLE handle;                   /* Windows 事件句柄 */
#else
    pthread_cond_t cond;             /* POSIX 条件变量 */
    pthread_mutex_t mutex;           /* 与 pthread_cond_wait 一起使用的内部互斥量 */
#endif
    uint64_t name_offset;            /* 名称偏移量 */
};

/* Condition destroy implementation (moved here so the full struct definition is visible) */
SPM_IP_API spm_ip_error_t spm_ip_named_condition_destroy(spm_ip_shm_mgr_t* shm_mgr, const char* name) {
    if (!shm_mgr || !name) return SPM_IP_FAILED;
    struct spm_ip_sync_object_entry* e = NULL;
    spm_ip_shm_offset_t eoff = 0;
    if (find_sync_object_by_name(shm_mgr, name, &e, &eoff) != SPM_IP_SUCCESS) return SPM_IP_FAILED;
    if (e->type != SPM_IP_SYNC_TYPE_COND) return SPM_IP_FAILED;

    if (e->object_offset != 0) {
        acquire_global_lock(shm_mgr);
        struct spm_ip_sync_object_entry* re = (struct spm_ip_sync_object_entry*)((uintptr_t)shm_mgr->base_address + eoff);
        if (!re) { release_global_lock(shm_mgr); return SPM_IP_FAILED; }
        void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)re->object_offset);
        if (!p) { release_global_lock(shm_mgr); return SPM_IP_FAILED; }
        struct spm_ip_condition* c = (struct spm_ip_condition*)p;
        /* mark registry invalid and release lock before destroying objects */
        invalidate_sync_object_entry(shm_mgr, re);
        release_global_lock(shm_mgr);
#ifdef _WIN32
        /* Windows inline condition not expected here; nothing to do */
        (void)c;
        return spm_ip_shm_deallocate(shm_mgr, c);
#else
        /* POSIX: destroy pthread cond and its internal mutex, then free shared memory */
        pthread_mutex_destroy(&c->mutex);
        pthread_cond_destroy(&c->cond);
        return spm_ip_shm_deallocate(shm_mgr, c);
#endif
    } else {
        /* object_offset == 0 => OS-named condition/event: attempt platform unlink/close and invalidate registry */
#ifdef _WIN32
        char norm_name[SPM_IP_MAX_NAME_LEN+1];
        if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
        HANDLE h = OpenEventA(EVENT_ALL_ACCESS, FALSE, norm_name);
        acquire_global_lock(shm_mgr);
        invalidate_sync_object_entry(shm_mgr, e);
        release_global_lock(shm_mgr);
        if (h) { CloseHandle(h); return SPM_IP_SUCCESS; }
        return SPM_IP_FAILED;
#else
        /* POSIX: no fallback support for named condition (registry entry with offset==0 is unsupported) */
        acquire_global_lock(shm_mgr);
        invalidate_sync_object_entry(shm_mgr, e);
        release_global_lock(shm_mgr);
        return SPM_IP_SUCCESS;
#endif
    }
}

SPM_IP_API spm_ip_error_t spm_ip_named_condition_create(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition) {
    if (!shm_mgr || !name || !condition) return SPM_IP_FAILED;
#ifdef _WIN32
    char norm_name[SPM_IP_MAX_NAME_LEN+1];
    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
    HANDLE h = CreateEventA(NULL, TRUE, FALSE, norm_name);
    if (!h) {
        DWORD gle = GetLastError();
        fprintf(stderr, "spm_ip_named_condition_create: CreateEventA failed name='%s' GetLastError=%lu\n", name, (unsigned long)gle);
        return SPM_IP_FAILED;
    } else {
        fprintf(stderr, "spm_ip_named_condition_create: CreateEventA succeeded handle=%p name='%s'\n", (void*)h, name);
    }
    struct spm_ip_condition* c = malloc(sizeof(*c)); c->handle = h; c->name_offset=0;
    register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_COND, name, 0);
    platform_flush(shm_mgr->base_address, (size_t)shm_mgr->metadata->data_offset);
    *condition = (spm_ip_condition_t*)c; return SPM_IP_SUCCESS;
#else
    /* POSIX: allocate condition object in shared memory so it can be discovered by other processes.
     * This mirrors the semaphore inline-backend approach: allocate an inline condition in shared memory,
     * initialize pthread cond/mutex with PTHREAD_PROCESS_SHARED, register it and handle races.
     */
    size_t n = strlen(name);
    size_t sz = sizeof(struct spm_ip_condition) + n + 1;
    void* mem;
    if (spm_ip_shm_allocate(shm_mgr, sz, &mem) != SPM_IP_SUCCESS) {
        return SPM_IP_FAILED;
    }
    struct spm_ip_condition* c = (struct spm_ip_condition*)mem;
    /* initialize cond attr */
    pthread_condattr_t cattr;
    if (pthread_condattr_init(&cattr) != 0) { spm_ip_shm_deallocate(shm_mgr, mem); return SPM_IP_FAILED; }
    if (pthread_condattr_setpshared(&cattr, PTHREAD_PROCESS_SHARED) != 0) {
        pthread_condattr_destroy(&cattr);
        spm_ip_shm_deallocate(shm_mgr, mem);
        return SPM_IP_FAILED;
    }
    if (pthread_cond_init(&c->cond, &cattr) != 0) {
        pthread_condattr_destroy(&cattr);
        spm_ip_shm_deallocate(shm_mgr, mem);
        return SPM_IP_FAILED;
    }
    pthread_condattr_destroy(&cattr);

    /* initialize internal mutex for condition variable with PTHREAD_PROCESS_SHARED */
    pthread_mutexattr_t mattr;
    if (pthread_mutexattr_init(&mattr) != 0) { pthread_cond_destroy(&c->cond); spm_ip_shm_deallocate(shm_mgr, mem); return SPM_IP_FAILED; }
    if (pthread_mutexattr_setpshared(&mattr, PTHREAD_PROCESS_SHARED) != 0) { pthread_mutexattr_destroy(&mattr); pthread_cond_destroy(&c->cond); spm_ip_shm_deallocate(shm_mgr, mem); return SPM_IP_FAILED; }
    if (pthread_mutex_init(&c->mutex, &mattr) != 0) { pthread_mutexattr_destroy(&mattr); pthread_cond_destroy(&c->cond); spm_ip_shm_deallocate(shm_mgr, mem); return SPM_IP_FAILED; }
    pthread_mutexattr_destroy(&mattr);

    /* store name and offset */
    char* sname = (char*)(c + 1);
    memcpy(sname, name, n + 1);
    c->name_offset = ptr_to_offset(shm_mgr, c);

    /* Attempt to register into the sync-object registry. If registration fails
     * because an existing entry with a non-zero object_offset is present (race),
     * prefer the existing registered object and clean up the one just created.
     */
    if (register_sync_object(shm_mgr, SPM_IP_SYNC_TYPE_COND, name, c->name_offset) != SPM_IP_SUCCESS) {
        struct spm_ip_sync_object_entry* e = NULL;
        if (find_sync_object_by_name(shm_mgr, name, &e, NULL) == SPM_IP_SUCCESS && e->type == SPM_IP_SYNC_TYPE_COND && e->object_offset != 0) {
            void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)e->object_offset);
            if (p) {
                /* cleanup newly created condition and return existing one */
                pthread_mutex_destroy(&c->mutex);
                pthread_cond_destroy(&c->cond);
                spm_ip_shm_deallocate(shm_mgr, mem);
                fprintf(stderr, "named_condition_create: race detected, using existing registry entry at offset=%llu -> %p\n",
                        (unsigned long long)e->object_offset, p);
                *condition = (spm_ip_condition_t*)p;
                return SPM_IP_SUCCESS;
            }
        }
        /* Registration failed and no usable existing entry found: cleanup and fail */
        pthread_mutex_destroy(&c->mutex);
        pthread_cond_destroy(&c->cond);
        spm_ip_shm_deallocate(shm_mgr, mem);
        return SPM_IP_FAILED;
    }

    fprintf(stderr, "named_condition_create: name='%s' object_offset=%llu mem_ptr=%p (inline)\n",
            name, (unsigned long long)c->name_offset, (void*)c);
    *condition = (spm_ip_condition_t*)c;
    return SPM_IP_SUCCESS;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_named_condition_find(spm_ip_shm_mgr_t* shm_mgr, const char* name, spm_ip_condition_t** condition) {
    if (!shm_mgr || !name || !condition) return SPM_IP_FAILED;
    struct spm_ip_sync_object_entry* e = NULL;

    /* Retry loop to tolerate short visibility delays when a creator registers or lazy-publishes the condition. */
    const int MAX_WAIT_MS = 50;
    const int SLEEP_MS = 1;
    int waited = 0;
    while (waited < MAX_WAIT_MS) {
        {
            uint64_t _t = current_time_ms();
            uint32_t _cs = atomic_load((atomic_uint_t*)&shm_mgr->metadata->checksum);
            uint32_t _sc = atomic_load((atomic_uint_t*)&shm_mgr->metadata->sync_obj_count);
            fprintf(stderr, "spm_ip_named_condition_find: waited=%dms time=%llu checksum=%u sync_obj_count=%u\n",
                    waited, (unsigned long long)_t, (unsigned)_cs, (unsigned)_sc);
        }
        if (find_sync_object_by_name(shm_mgr, name, &e, NULL) == SPM_IP_SUCCESS) {
            if (e->type == SPM_IP_SYNC_TYPE_COND) {
#ifdef _WIN32
                {
                    char norm_name[SPM_IP_MAX_NAME_LEN+1];
                    if (!spm_ip_normalize_name(name, norm_name, sizeof(norm_name))) return SPM_IP_FAILED;
                    HANDLE h = OpenEventA(EVENT_ALL_ACCESS, FALSE, norm_name);
                    if (!h) return SPM_IP_FAILED;
                    struct spm_ip_condition* c = malloc(sizeof(*c)); c->handle = h; c->name_offset=0;
                    *condition = (spm_ip_condition_t*)c; return SPM_IP_SUCCESS;
                }
#else
                if (e->object_offset != 0) {
                    void* p = offset_to_ptr(shm_mgr, (spm_ip_shm_offset_t)e->object_offset);
                    if (!p) {
                        fprintf(stderr, "named_condition_find: offset_to_ptr returned NULL for offset=%llu\n",
                                (unsigned long long)e->object_offset);
                        return SPM_IP_FAILED;
                    }
                    struct spm_ip_condition* c = (struct spm_ip_condition*)p;
                    fprintf(stderr, "named_condition_find: returning inline condition at %p (name_offset=%llu)\n",
                            p, (unsigned long long)e->object_offset);
                    *condition = (spm_ip_condition_t*)p;
                    return SPM_IP_SUCCESS;
                } else {
                    /* No inline object registered; POSIX fallback for condition discovery is not supported */
                    fprintf(stderr, "named_condition_find: registry entry for '%s' has object_offset==0, POSIX fallback unsupported (waited=%dms)\n", name, waited);
                    return SPM_IP_FAILED;
                }
#endif
            }
        } else {
            fprintf(stderr, "named_condition_find: registry miss for name='%s' (attempt, waited=%dms)\n", name, waited);
        }

        platform_sleep_ms(SLEEP_MS);
        waited += SLEEP_MS;
    }

    return SPM_IP_FAILED;
}

SPM_IP_API spm_ip_error_t spm_ip_condition_notify_all(spm_ip_condition_t* condition) {
    if (!condition) return SPM_IP_FAILED;
#ifdef _WIN32
    struct spm_ip_condition* c=(void*)condition;
    /* Use SetEvent for reliable cross-process notification (PulseEvent is unreliable). */
    if (!SetEvent(c->handle)) {
        DWORD gle = GetLastError();
        fprintf(stderr, "spm_ip_condition_notify_all: SetEvent failed handle=%p GetLastError=%lu\n", (void*)c->handle, (unsigned long)gle);
        return SPM_IP_FAILED;
    } else {
        fprintf(stderr, "spm_ip_condition_notify_all: SetEvent succeeded handle=%p\n", (void*)c->handle);
    }
    return SPM_IP_SUCCESS;
#else
    struct spm_ip_condition* c=(void*)condition;
    if (pthread_cond_broadcast(&c->cond)==0) return SPM_IP_SUCCESS;
    return SPM_IP_FAILED;
#endif
}

SPM_IP_API spm_ip_error_t spm_ip_condition_wait(spm_ip_condition_t* condition, spm_ip_mutex_t* mutex) {
    if (!condition || !mutex) return SPM_IP_FAILED;
#ifdef _WIN32
    /* Windows: release the caller's mutex before waiting and re-acquire it after wait.
     * This mirrors POSIX semantics (unlock while waiting) and prevents the deadlock
     * where the child holds the mutex and the parent cannot acquire it to perform notify.
     */
    struct spm_ip_condition* c=(void*)condition;
    /* Release user mutex before waiting */
    if (spm_ip_mutex_unlock(mutex) != SPM_IP_SUCCESS) {
        return SPM_IP_FAILED;
    }
    fprintf(stderr, "spm_ip_condition_wait: waiting on handle=%p (mutex released)\n", (void*)c->handle);
    DWORD r = WaitForSingleObject(c->handle, INFINITE);
    DWORD gle = GetLastError();
    fprintf(stderr, "spm_ip_condition_wait: WaitForSingleObject returned %lu GetLastError=%lu\n", (unsigned long)r, (unsigned long)gle);
    /* Re-acquire user mutex before returning (best-effort). */
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        /* failed to re-lock -> report failure */
        return SPM_IP_FAILED;
    }
    return (r==WAIT_OBJECT_0)?SPM_IP_SUCCESS:SPM_IP_FAILED;
#else
    struct spm_ip_condition* c=(void*)condition;
    struct spm_ip_mutex* m=(void*)mutex;
    /* Use internal pthread mutex to wait; release user-space mutex around wait */
    pthread_mutex_lock(&c->mutex);
    spm_ip_mutex_unlock(mutex);
    int r = pthread_cond_wait(&c->cond, &c->mutex);
    pthread_mutex_unlock(&c->mutex);
    spm_ip_mutex_lock(mutex);
    return (r==0)?SPM_IP_SUCCESS:SPM_IP_FAILED;
#endif
}

/* End of file */