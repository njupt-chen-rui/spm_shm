/**
 * @file spm_xp_sync_manager.h
 * @brief Cross-platform shared memory synchronization manager interface
 */

#ifndef SPM_XP_SYNC_MANAGER_H
#define SPM_XP_SYNC_MANAGER_H

#include "spm_xp_shm.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* 读写锁 */
typedef struct spm_xp_rwlock {
    spm_xp_mutex_t* mutex;           /* 互斥锁 */
    spm_xp_semaphore_t* read_sem;     /* 读信号量 */
    spm_xp_semaphore_t* write_sem;    /* 写信号量 */
    volatile uint32_t readers;    /* 读者数量 */
    volatile uint32_t writers;    /* 写者数量 */
    volatile uint32_t waiting_writers; /* 等待的写者数量 */
} spm_xp_rwlock_t;

/* 读写锁指针类型 */
typedef spm_xp_rwlock_t* spm_xp_rwlock_ptr_t;

/* 事务类型 */
typedef enum {
    SPM_XP_TX_READ_ONLY = 0,         /* 只读事务 */
    SPM_XP_TX_READ_WRITE = 1,        /* 读写事务 */
    SPM_XP_TX_EXCLUSIVE = 2          /* 独占事务 */
} spm_xp_transaction_type_t;

/* 事务状态 */
typedef enum {
    SPM_XP_TX_ACTIVE = 0,            /* 活动状态 */
    SPM_XP_TX_COMMITTED = 1,         /* 已提交 */
    SPM_XP_TX_ROLLED_BACK = 2,       /* 已回滚 */
    SPM_XP_TX_TIMEOUT = 3            /* 超时 */
} spm_xp_transaction_status_t;

/* 事务管理器 */
typedef struct spm_xp_transaction {
    uint64_t id;                 /* 事务ID */
    uint32_t type;               /* 事务类型 */
    uint64_t start_time;        /* 开始时间 */
    uint64_t timeout;            /* 超时时间 */
    uint32_t* blocks;            /* 涉及的内存块 */
    uint32_t block_count;        /* 内存块数量 */
    spm_xp_rwlock_t** locks;         /* 持有的锁 */
    uint32_t lock_count;        /* 锁数量 */
    volatile uint32_t status;    /* 事务状态 */
} spm_xp_transaction_t;

/* 同步管理器 */
typedef struct spm_xp_sync_manager {
    spm_xp_mutex_t* global_mutex;    /* 全局互斥锁 */
    spm_xp_rwlock_t** rwlocks;       /* 读写锁数组 */
    uint32_t rwlock_count;       /* 读写锁数量 */
    uint32_t max_rwlocks;        /* 最大读写锁数量 */
    spm_xp_transaction_t* transactions; /* 事务数组 */
    uint32_t transaction_count;  /* 事务数量 */
    uint32_t max_transactions;  /* 最大事务数量 */
    volatile uint64_t next_transaction_id; /* 下一个事务ID */
} spm_xp_sync_manager_t;

/* 创建读写锁 */
spm_xp_error_t spm_xp_rwlock_create(
    spm_xp_rwlock_t** rwlock,
    const char* name,
    bool create_new
);

/* 销毁读写锁 */
void spm_xp_rwlock_destroy(spm_xp_rwlock_t* rwlock);

/* 获取读锁 */
spm_xp_error_t spm_xp_rwlock_read_lock(
    spm_xp_rwlock_t* rwlock,
    uint32_t timeout_ms
);

/* 释放读锁 */
spm_xp_error_t spm_xp_rwlock_read_unlock(
    spm_xp_rwlock_t* rwlock
);

/* 获取写锁 */
spm_xp_error_t spm_xp_rwlock_write_lock(
    spm_xp_rwlock_t* rwlock,
    uint32_t timeout_ms
);

/* 释放写锁 */
spm_xp_error_t spm_xp_rwlock_write_unlock(
    spm_xp_rwlock_t* rwlock
);

/* 尝试获取读锁 */
spm_xp_error_t spm_xp_rwlock_try_read_lock(
    spm_xp_rwlock_t* rwlock
);

/* 尝试获取写锁 */
spm_xp_error_t spm_xp_rwlock_try_write_lock(
    spm_xp_rwlock_t* rwlock
);

/* 创建同步管理器 */
spm_xp_error_t spm_xp_sync_manager_create(
    spm_xp_sync_manager_t** manager,
    const char* name,
    uint32_t max_rwlocks,
    uint32_t max_transactions,
    uint32_t flags
);

/* 销毁同步管理器 */
void spm_xp_sync_manager_destroy(spm_xp_sync_manager_t* manager);

/* 分配读写锁 */
spm_xp_error_t spm_xp_sync_manager_allocate_rwlock(
    spm_xp_sync_manager_t* manager,
    uint32_t* rwlock_id
);

/* 释放读写锁 */
spm_xp_error_t spm_xp_sync_manager_free_rwlock(
    spm_xp_sync_manager_t* manager,
    uint32_t rwlock_id
);

/* 获取读写锁 */
spm_xp_error_t spm_xp_sync_manager_get_rwlock(
    spm_xp_sync_manager_t* manager,
    uint32_t rwlock_id,
    spm_xp_rwlock_t** rwlock
);

/* 开始事务 */
spm_xp_error_t spm_xp_sync_manager_begin_transaction(
    spm_xp_sync_manager_t* manager,
    uint32_t type,
    uint64_t timeout_ms,
    spm_xp_transaction_t** transaction
);

/* 提交事务 */
spm_xp_error_t spm_xp_sync_manager_commit_transaction(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction
);

/* 回滚事务 */
spm_xp_error_t spm_xp_sync_manager_rollback_transaction(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction
);

/* 添加内存块到事务 */
spm_xp_error_t spm_xp_sync_manager_transaction_add_block(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction,
    uint32_t block_id
);

/* 添加锁到事务 */
spm_xp_error_t spm_xp_sync_manager_transaction_add_rwlock(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction,
    uint32_t rwlock_id,
    bool is_write_lock
);

/* 检查事务状态 */
spm_xp_error_t spm_xp_sync_manager_check_transaction(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction,
    uint32_t* status
);

/* 获取事务统计信息 */
spm_xp_error_t spm_xp_sync_manager_get_stats(
    spm_xp_sync_manager_t* manager,
    uint32_t* active_transactions,
    uint32_t* rwlock_usage_count,
    uint32_t* max_concurrent_transactions
);

/* 同步管理器错误码 */
#define SPM_XP_SYNC_ERROR_INVALID_RWLOCK    -3000  /* 无效的读写锁 */
#define SPM_XP_SYNC_ERROR_OUT_OF_RWLOCKS     -3001  /* 读写锁不足 */
#define SPM_XP_SYNC_ERROR_RWLOCK_LOCKED     -3002  /* 读写锁已锁定 */
#define SPM_XP_SYNC_ERROR_DEADLOCK           -3003  /* 死锁检测 */
#define SPM_XP_SYNC_ERROR_INVALID_TRANSACTION -3004  /* 无效的事务 */
#define SPM_XP_SYNC_ERROR_OUT_OF_TRANSACTIONS -3005  /* 事务不足 */
#define SPM_XP_SYNC_ERROR_TRANSACTION_TIMEOUT -3006  /* 事务超时 */
#define SPM_XP_SYNC_ERROR_TRANSACTION_ABORTED -3007  /* 事务中止 */

#endif /* SPM_XP_SYNC_MANAGER_H */