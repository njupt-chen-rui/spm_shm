
/**
 * @file spm_xp_sync_manager.c
 * @brief Cross-platform shared memory synchronization manager implementation
 */

#include "spm_xp_sync_manager.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>

/* 定义超时常量 */
#define SPM_XP_TIMEOUT_INFINITE  0xFFFFFFFF

/* 默认最大读写锁数量 */
#define SPM_XP_SYNC_DEFAULT_MAX_RWLOCKS  32

/* 默认最大事务数量 */
#define SPM_XP_SYNC_DEFAULT_MAX_TRANSACTIONS  64

/* 事务超时检查间隔（毫秒） */
#define SPM_XP_TX_TIMEOUT_CHECK_INTERVAL  100

/* 创建读写锁 */
spm_xp_error_t spm_xp_rwlock_create(
    spm_xp_rwlock_t** rwlock,
    const char* name,
    bool create_new
) {
    if (!rwlock || !name) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    spm_xp_rwlock_t* lock = calloc(1, sizeof(spm_xp_rwlock_t));
    if (!lock) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 创建互斥锁 */
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "%s_mutex", name);
    spm_xp_error_t err = spm_xp_mutex_create(&lock->mutex, mutex_name, create_new);
    if (err != SPM_XP_SUCCESS) {
        free(lock);
        return err;
    }
    
    /* 创建读信号量 */
    char read_sem_name[256];
    snprintf(read_sem_name, sizeof(read_sem_name), "%s_read_sem", name);
    err = spm_xp_semaphore_create(&lock->read_sem, read_sem_name, 1, 1, create_new);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_mutex_destroy(lock->mutex);
        free(lock);
        return err;
    }
    
    /* 创建写信号量 */
    char write_sem_name[256];
    snprintf(write_sem_name, sizeof(write_sem_name), "%s_write_sem", name);
    err = spm_xp_semaphore_create(&lock->write_sem, write_sem_name, 1, 1, create_new);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_semaphore_destroy(lock->read_sem);
        spm_xp_mutex_destroy(lock->mutex);
        free(lock);
        return err;
    }
    
    /* 初始化锁状态 */
    lock->readers = 0;
    lock->writers = 0;
    lock->waiting_writers = 0;
    
    *rwlock = lock;
    return SPM_XP_SUCCESS;
}

/* 销毁读写锁 */
void spm_xp_rwlock_destroy(spm_xp_rwlock_t* rwlock) {
    if (rwlock) {
        if (rwlock->write_sem) {
            spm_xp_semaphore_destroy(rwlock->write_sem);
        }
        if (rwlock->read_sem) {
            spm_xp_semaphore_destroy(rwlock->read_sem);
        }
        if (rwlock->mutex) {
            spm_xp_mutex_destroy(rwlock->mutex);
        }
        free(rwlock);
    }
}

/* 获取读锁 */
spm_xp_error_t spm_xp_rwlock_read_lock(
    spm_xp_rwlock_t* rwlock,
    uint32_t timeout_ms
) {
    if (!rwlock) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(rwlock->mutex, timeout_ms);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 如果有写者或等待的写者，等待 */
    while (rwlock->writers > 0 || rwlock->waiting_writers > 0) {
        /* 释放互斥锁 */
        spm_xp_mutex_unlock(rwlock->mutex);
        
        /* 等待读信号量 */
        err = spm_xp_semaphore_wait(rwlock->read_sem, timeout_ms);
        if (err != SPM_XP_SUCCESS) {
            return err;
        }
        
        /* 重新获取互斥锁 */
        err = spm_xp_mutex_lock(rwlock->mutex, timeout_ms);
        if (err != SPM_XP_SUCCESS) {
            /* 释放读信号量 */
            spm_xp_semaphore_post(rwlock->read_sem);
            return err;
        }
    }
    
    /* 增加读者计数 */
    rwlock->readers++;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(rwlock->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 释放读锁 */
spm_xp_error_t spm_xp_rwlock_read_unlock(
    spm_xp_rwlock_t* rwlock
) {
    if (!rwlock) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(rwlock->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 减少读者计数 */
    if (rwlock->readers > 0) {
        rwlock->readers--;
        
        /* 如果没有读者了，且有等待的写者，释放写信号量 */
        if (rwlock->readers == 0 && rwlock->waiting_writers > 0) {
            spm_xp_semaphore_post(rwlock->write_sem);
        }
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(rwlock->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 获取写锁 */
spm_xp_error_t spm_xp_rwlock_write_lock(
    spm_xp_rwlock_t* rwlock,
    uint32_t timeout_ms
) {
    if (!rwlock) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(rwlock->mutex, timeout_ms);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 增加等待的写者计数 */
    rwlock->waiting_writers++;
    
    /* 如果有读者或写者，等待 */
    while (rwlock->readers > 0 || rwlock->writers > 0) {
        /* 释放互斥锁 */
        spm_xp_mutex_unlock(rwlock->mutex);
        
        /* 等待写信号量 */
        err = spm_xp_semaphore_wait(rwlock->write_sem, timeout_ms);
        if (err != SPM_XP_SUCCESS) {
            /* 重新获取互斥锁 */
            spm_xp_mutex_lock(rwlock->mutex, SPM_XP_TIMEOUT_INFINITE);
            /* 减少等待的写者计数 */
            rwlock->waiting_writers--;
            /* 释放互斥锁 */
            spm_xp_mutex_unlock(rwlock->mutex);
            return err;
        }
        
        /* 重新获取互斥锁 */
        err = spm_xp_mutex_lock(rwlock->mutex, timeout_ms);
        if (err != SPM_XP_SUCCESS) {
            /* 释放写信号量 */
            spm_xp_semaphore_post(rwlock->write_sem);
            /* 重新获取互斥锁 */
            spm_xp_mutex_lock(rwlock->mutex, SPM_XP_TIMEOUT_INFINITE);
            /* 减少等待的写者计数 */
            rwlock->waiting_writers--;
            /* 释放互斥锁 */
            spm_xp_mutex_unlock(rwlock->mutex);
            return err;
        }
    }
    
    /* 减少等待的写者计数 */
    rwlock->waiting_writers--;
    
    /* 增加写者计数 */
    rwlock->writers++;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(rwlock->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 释放写锁 */
spm_xp_error_t spm_xp_rwlock_write_unlock(
    spm_xp_rwlock_t* rwlock
) {
    if (!rwlock) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(rwlock->mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 减少写者计数 */
    if (rwlock->writers > 0) {
        rwlock->writers--;
        
        /* 如果有等待的写者，释放写信号量 */
        if (rwlock->waiting_writers > 0) {
            spm_xp_semaphore_post(rwlock->write_sem);
        } else {
            /* 否则，释放读信号量 */
            spm_xp_semaphore_post(rwlock->read_sem);
        }
    }
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(rwlock->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 尝试获取读锁 */
spm_xp_error_t spm_xp_rwlock_try_read_lock(
    spm_xp_rwlock_t* rwlock
) {
    if (!rwlock) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_trylock(rwlock->mutex);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 如果有写者或等待的写者，失败 */
    if (rwlock->writers > 0 || rwlock->waiting_writers > 0) {
        spm_xp_mutex_unlock(rwlock->mutex);
        return SPM_XP_ERROR_TIMEOUT;
    }
    
    /* 增加读者计数 */
    rwlock->readers++;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(rwlock->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 尝试获取写锁 */
spm_xp_error_t spm_xp_rwlock_try_write_lock(
    spm_xp_rwlock_t* rwlock
) {
    if (!rwlock) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_trylock(rwlock->mutex);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 如果有读者或写者，失败 */
    if (rwlock->readers > 0 || rwlock->writers > 0) {
        spm_xp_mutex_unlock(rwlock->mutex);
        return SPM_XP_ERROR_TIMEOUT;
    }
    
    /* 增加写者计数 */
    rwlock->writers++;
    
    /* 释放互斥锁 */
    spm_xp_mutex_unlock(rwlock->mutex);
    
    return SPM_XP_SUCCESS;
}

/* 创建同步管理器 */
spm_xp_error_t spm_xp_sync_manager_create(
    spm_xp_sync_manager_t** manager,
    const char* name,
    uint32_t max_rwlocks,
    uint32_t max_transactions,
    uint32_t flags
) {
    if (!manager || !name) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 设置默认值 */
    if (max_rwlocks == 0) {
        max_rwlocks = SPM_XP_SYNC_DEFAULT_MAX_RWLOCKS;
    }
    
    if (max_transactions == 0) {
        max_transactions = SPM_XP_SYNC_DEFAULT_MAX_TRANSACTIONS;
    }
    
    spm_xp_sync_manager_t* mgr = calloc(1, sizeof(spm_xp_sync_manager_t));
    if (!mgr) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 创建全局互斥锁 */
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "%s_global_mutex", name);
    spm_xp_error_t err = spm_xp_mutex_create(&mgr->global_mutex, mutex_name, true);
    if (err != SPM_XP_SUCCESS) {
        free(mgr);
        return err;
    }
    
    /* 分配读写锁数组 */
    mgr->rwlocks = calloc(max_rwlocks, sizeof(spm_xp_rwlock_t*));
    if (!mgr->rwlocks) {
        spm_xp_mutex_destroy(mgr->global_mutex);
        free(mgr);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 分配事务数组 */
    mgr->transactions = calloc(max_transactions, sizeof(spm_xp_transaction_t));
    if (!mgr->transactions) {
        free(mgr->rwlocks);
        spm_xp_mutex_destroy(mgr->global_mutex);
        free(mgr);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 初始化管理器 */
    mgr->rwlock_count = 0;
    mgr->max_rwlocks = max_rwlocks;
    mgr->transaction_count = 0;
    mgr->max_transactions = max_transactions;
    mgr->next_transaction_id = 1;
    
    *manager = mgr;
    return SPM_XP_SUCCESS;
}

/* 销毁同步管理器 */
void spm_xp_sync_manager_destroy(spm_xp_sync_manager_t* manager) {
    if (manager) {
        /* 销毁所有读写锁 */
        for (uint32_t i = 0; i < manager->rwlock_count; i++) {
            if (manager->rwlocks[i]) {
                spm_xp_rwlock_destroy(manager->rwlocks[i]);
            }
        }
        
        /* 销毁所有事务 */
        for (uint32_t i = 0; i < manager->transaction_count; i++) {
            if (manager->transactions[i].blocks) {
                free(manager->transactions[i].blocks);
            }
            if (manager->transactions[i].locks) {
                free(manager->transactions[i].locks);
            }
        }
        
        /* 释放资源 */
        if (manager->transactions) {
            free(manager->transactions);
        }
        if (manager->rwlocks) {
            free(manager->rwlocks);
        }
        if (manager->global_mutex) {
            spm_xp_mutex_destroy(manager->global_mutex);
        }
        free(manager);
    }
}

/* 分配读写锁 */
spm_xp_error_t spm_xp_sync_manager_allocate_rwlock(
    spm_xp_sync_manager_t* manager,
    uint32_t* rwlock_id
) {
    if (!manager || !rwlock_id) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 检查是否有可用的读写锁 */
    if (manager->rwlock_count >= manager->max_rwlocks) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_OUT_OF_RWLOCKS;
    }
    
    /* 创建新的读写锁 */
    char lock_name[256];
    snprintf(lock_name, sizeof(lock_name), "rwlock_%u", manager->rwlock_count);
    
    err = spm_xp_rwlock_create(&manager->rwlocks[manager->rwlock_count], lock_name, true);
    if (err != SPM_XP_SUCCESS) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return err;
    }
    
    *rwlock_id = manager->rwlock_count;
    manager->rwlock_count++;
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}

/* 释放读写锁 */
spm_xp_error_t spm_xp_sync_manager_free_rwlock(
    spm_xp_sync_manager_t* manager,
    uint32_t rwlock_id
) {
    if (!manager || rwlock_id >= manager->rwlock_count) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 销毁读写锁 */
    spm_xp_rwlock_destroy(manager->rwlocks[rwlock_id]);
    manager->rwlocks[rwlock_id] = NULL;
    
    /* 如果是最后一个读写锁，减少计数 */
    if (rwlock_id == manager->rwlock_count - 1) {
        manager->rwlock_count--;
    }
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}

/* 获取读写锁 */
spm_xp_error_t spm_xp_sync_manager_get_rwlock(
    spm_xp_sync_manager_t* manager,
    uint32_t rwlock_id,
    spm_xp_rwlock_t** rwlock
) {
    if (!manager || !rwlock || rwlock_id >= manager->rwlock_count) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    *rwlock = manager->rwlocks[rwlock_id];
    return SPM_XP_SUCCESS;
}

/* 开始事务 */
spm_xp_error_t spm_xp_sync_manager_begin_transaction(
    spm_xp_sync_manager_t* manager,
    uint32_t type,
    uint64_t timeout_ms,
    spm_xp_transaction_t** transaction
) {
    if (!manager || !transaction || type > SPM_XP_TX_EXCLUSIVE) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 检查是否有可用的事务槽 */
    if (manager->transaction_count >= manager->max_transactions) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_OUT_OF_TRANSACTIONS;
    }
    
    /* 分配新事务 */
    uint32_t tx_id = manager->transaction_count;
    spm_xp_transaction_t* tx = &manager->transactions[tx_id];
    
    /* 初始化事务 */
    tx->id = manager->next_transaction_id++;
    tx->type = type;
    tx->start_time = 0; /* 暂时设置为0，实际应用中应该使用时间戳函数 */
    tx->timeout = timeout_ms;
    tx->blocks = NULL;
    tx->block_count = 0;
    tx->locks = NULL;
    tx->lock_count = 0;
    tx->status = SPM_XP_TX_ACTIVE;
    
    /* 增加事务计数 */
    manager->transaction_count++;
    
    *transaction = tx;
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}

/* 提交事务 */
spm_xp_error_t spm_xp_sync_manager_commit_transaction(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction
) {
    if (!manager || !transaction) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 检查事务是否有效 */
    bool found = false;
    uint32_t tx_index = 0;
    
    for (uint32_t i = 0; i < manager->transaction_count; i++) {
        if (&manager->transactions[i] == transaction) {
            found = true;
            tx_index = i;
            break;
        }
    }
    
    if (!found) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_INVALID_TRANSACTION;
    }
    
    /* 检查事务状态 */
    if (transaction->status != SPM_XP_TX_ACTIVE) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_TRANSACTION_ABORTED;
    }
    
    /* 释放所有锁 */
    for (uint32_t i = 0; i < transaction->lock_count; i++) {
        if (transaction->locks[i]->writers > 0) {
            spm_xp_rwlock_write_unlock(transaction->locks[i]);
        } else {
            spm_xp_rwlock_read_unlock(transaction->locks[i]);
        }
    }
    
    /* 更新事务状态 */
    transaction->status = SPM_XP_TX_COMMITTED;
    
    /* 释放事务资源 */
    if (transaction->blocks) {
        free(transaction->blocks);
        transaction->blocks = NULL;
    }
    
    if (transaction->locks) {
        free(transaction->locks);
        transaction->locks = NULL;
    }
    
    /* 如果是最后一个事务，减少计数 */
    if (tx_index == manager->transaction_count - 1) {
        manager->transaction_count--;
    }
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}

/* 回滚事务 */
spm_xp_error_t spm_xp_sync_manager_rollback_transaction(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction
) {
    if (!manager || !transaction) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 检查事务是否有效 */
    bool found = false;
    uint32_t tx_index = 0;
    
    for (uint32_t i = 0; i < manager->transaction_count; i++) {
        if (&manager->transactions[i] == transaction) {
            found = true;
            tx_index = i;
            break;
        }
    }
    
    if (!found) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_INVALID_TRANSACTION;
    }
    
    /* 检查事务状态 */
    if (transaction->status != SPM_XP_TX_ACTIVE) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_TRANSACTION_ABORTED;
    }
    
    /* 释放所有锁 */
    for (uint32_t i = 0; i < transaction->lock_count; i++) {
        if (transaction->locks[i]->writers > 0) {
            spm_xp_rwlock_write_unlock(transaction->locks[i]);
        } else {
            spm_xp_rwlock_read_unlock(transaction->locks[i]);
        }
    }
    
    /* 更新事务状态 */
    transaction->status = SPM_XP_TX_ROLLED_BACK;
    
    /* 释放事务资源 */
    if (transaction->blocks) {
        free(transaction->blocks);
        transaction->blocks = NULL;
    }
    
    if (transaction->locks) {
        free(transaction->locks);
        transaction->locks = NULL;
    }
    
    /* 如果是最后一个事务，减少计数 */
    if (tx_index == manager->transaction_count - 1) {
        manager->transaction_count--;
    }
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}

/* 添加内存块到事务 */
spm_xp_error_t spm_xp_sync_manager_transaction_add_block(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction,
    uint32_t block_id
) {
    if (!manager || !transaction) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 检查事务是否有效 */
    bool found = false;
    
    for (uint32_t i = 0; i < manager->transaction_count; i++) {
        if (&manager->transactions[i] == transaction) {
            found = true;
            break;
        }
    }
    
    if (!found) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_INVALID_TRANSACTION;
    }
    
    /* 检查事务状态 */
    if (transaction->status != SPM_XP_TX_ACTIVE) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_TRANSACTION_ABORTED;
    }
    
    /* 重新分配内存块数组 */
    uint32_t* new_blocks = realloc(transaction->blocks, (transaction->block_count + 1) * sizeof(uint32_t));
    if (!new_blocks) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    transaction->blocks = new_blocks;
    transaction->blocks[transaction->block_count] = block_id;
    transaction->block_count++;
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}

/* 添加锁到事务 */
spm_xp_error_t spm_xp_sync_manager_transaction_add_rwlock(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction,
    uint32_t rwlock_id,
    bool is_write_lock
) {
    if (!manager || !transaction || rwlock_id >= manager->rwlock_count) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 检查事务是否有效 */
    bool found = false;
    
    for (uint32_t i = 0; i < manager->transaction_count; i++) {
        if (&manager->transactions[i] == transaction) {
            found = true;
            break;
        }
    }
    
    if (!found) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_INVALID_TRANSACTION;
    }
    
    /* 检查事务状态 */
    if (transaction->status != SPM_XP_TX_ACTIVE) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_TRANSACTION_ABORTED;
    }
    
    /* 获取读写锁 */
    spm_xp_rwlock_t* rwlock = manager->rwlocks[rwlock_id];
    
    /* 获取锁 */
    if (is_write_lock) {
        err = spm_xp_rwlock_write_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    } else {
        err = spm_xp_rwlock_read_lock(rwlock, SPM_XP_TIMEOUT_INFINITE);
    }
    
    if (err != SPM_XP_SUCCESS) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return err;
    }
    
    /* 重新分配锁数组 */
    spm_xp_rwlock_t** new_locks = realloc(transaction->locks, (transaction->lock_count + 1) * sizeof(spm_xp_rwlock_t*));
    if (!new_locks) {
        /* 释放锁 */
        if (is_write_lock) {
            spm_xp_rwlock_write_unlock(rwlock);
        } else {
            spm_xp_rwlock_read_unlock(rwlock);
        }
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    transaction->locks = new_locks;
    /* 复制锁指针 */
    transaction->locks[transaction->lock_count] = rwlock;
    transaction->lock_count++;
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}

/* 检查事务状态 */
spm_xp_error_t spm_xp_sync_manager_check_transaction(
    spm_xp_sync_manager_t* manager,
    spm_xp_transaction_t* transaction,
    uint32_t* status
) {
    if (!manager || !transaction || !status) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 检查事务是否有效 */
    bool found = false;
    
    for (uint32_t i = 0; i < manager->transaction_count; i++) {
        if (&manager->transactions[i] == transaction) {
            found = true;
            break;
        }
    }
    
    if (!found) {
        spm_xp_mutex_unlock(manager->global_mutex);
        return SPM_XP_SYNC_ERROR_INVALID_TRANSACTION;
    }
    
    /* 检查事务是否超时 */
    if (transaction->status == SPM_XP_TX_ACTIVE && transaction->timeout > 0) {
        uint64_t current_time = spm_xp_get_timestamp_us();
        uint64_t elapsed_time = (current_time - transaction->start_time) / 1000; /* 转换为毫秒 */
        
        if (elapsed_time > transaction->timeout) {
            transaction->status = SPM_XP_TX_TIMEOUT;
        }
    }
    
    *status = transaction->status;
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}

/* 获取事务统计信息 */
spm_xp_error_t spm_xp_sync_manager_get_stats(
    spm_xp_sync_manager_t* manager,
    uint32_t* active_transactions,
    uint32_t* rwlock_usage_count,
    uint32_t* max_concurrent_transactions
) {
    if (!manager) {
        return SPM_XP_ERROR_INVALID_PARAM;
    }
    
    /* 获取全局互斥锁 */
    spm_xp_error_t err = spm_xp_mutex_lock(manager->global_mutex, SPM_XP_TIMEOUT_INFINITE);
    if (err != SPM_XP_SUCCESS) {
        return err;
    }
    
    /* 计算活动事务数 */
    uint32_t active = 0;
    for (uint32_t i = 0; i < manager->transaction_count; i++) {
        if (manager->transactions[i].status == SPM_XP_TX_ACTIVE) {
            active++;
        }
    }
    
    /* 计算读写锁使用数 */
    uint32_t rwlock_usage = 0;
    for (uint32_t i = 0; i < manager->rwlock_count; i++) {
        if (manager->rwlocks[i] && 
            (manager->rwlocks[i]->readers > 0 || manager->rwlocks[i]->writers > 0)) {
            rwlock_usage++;
        }
    }
    
    /* 返回统计信息 */
    if (active_transactions) {
        *active_transactions = active;
    }
    
    if (rwlock_usage_count) {
        *rwlock_usage_count = rwlock_usage;
    }
    
    if (max_concurrent_transactions) {
        *max_concurrent_transactions = manager->max_transactions;
    }
    
    /* 释放全局互斥锁 */
    spm_xp_mutex_unlock(manager->global_mutex);
    
    return SPM_XP_SUCCESS;
}
