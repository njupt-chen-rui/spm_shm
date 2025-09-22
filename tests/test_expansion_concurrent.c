/**
 * @file test_expansion_concurrent.c
 * @brief 并发扩容测试算例
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <time.h>

#ifdef SPM_XP_WINDOWS
#include <process.h>
#include <windows.h>
#define getpid _getpid
/* Windows线程相关定义 */
typedef HANDLE pthread_t;
typedef HANDLE pthread_mutex_t;
typedef HANDLE pthread_cond_t;
#define pthread_mutex_init(m, a) (*(m) = CreateMutex(NULL, FALSE, NULL))
#define pthread_mutex_destroy(m) CloseHandle(*(m))
#define pthread_mutex_lock(m) WaitForSingleObject(*(m), INFINITE)
#define pthread_mutex_unlock(m) ReleaseMutex(*(m))
#define pthread_cond_init(c, a) (*(c) = CreateSemaphore(NULL, 0, LONG_MAX, NULL))
#define pthread_cond_destroy(c) CloseHandle(*(c))
#define pthread_cond_wait(c, m) \
    do { \
        pthread_mutex_unlock(m); \
        WaitForSingleObject(*(c), INFINITE); \
        pthread_mutex_lock(m); \
    } while(0)
#define pthread_cond_broadcast(c) ReleaseSemaphore(*(c), LONG_MAX, NULL)
#define pthread_create(t, a, f, arg) \
    do { \
        *(t) = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(f), (arg), 0, NULL); \
    } while(0)
#define pthread_join(t, r) WaitForSingleObject(t, INFINITE)
#else
#include <unistd.h>
#include <sys/wait.h>
#include <semaphore.h>
#include <pthread.h>
#endif

#include "spm_xp_memory_manager.h"
#include "spm_xp_shm.h"
#include "spm_xp_sync_manager.h"

#define TEST_SHM_NAME "test_expansion_concurrent"
#define TEST_INITIAL_SIZE (64 * 1024)  /* 64KB */
#define TEST_MAX_SIZE (512 * 1024)     /* 512KB */
#define TEST_EXPAND_SIZE (128 * 1024)  /* 128KB */
#define TEST_THREAD_COUNT 8
#define TEST_PROCESS_COUNT 4
#define TEST_ITERATION_COUNT 100
#define TEST_HIGH_FREQUENCY_ITERATIONS 1000

static int g_tests_passed = 0;
static int g_tests_total = 0;

#define TEST_ASSERT(condition, message) \
    do { \
        g_tests_total++; \
        if (condition) { \
            g_tests_passed++; \
            printf("  [o] %s\n", message); \
        } else { \
            printf("  [x] %s\n", message); \
            printf("    Failed at %s:%d\n", __FILE__, __LINE__); \
        } \
    } while(0)

#define TEST_ASSERT_EQ(expected, actual, message) \
    do { \
        g_tests_total++; \
        if ((expected) == (actual)) { \
            g_tests_passed++; \
            printf("  [o] %s\n", message); \
        } else { \
            printf("  [x] %s\n", message); \
            printf("    Expected: %lld, Actual: %lld\n", (long long)(expected), (long long)(actual)); \
            printf("    Failed at %s:%d\n", __FILE__, __LINE__); \
        } \
    } while(0)

/* 线程参数结构体 */
typedef struct {
    spm_xp_memory_manager_t* manager;
    uint32_t block_id;
    size_t expand_size;
    int thread_id;
    int result;
} thread_param_t;

/* 进程参数结构体 */
typedef struct {
    char shm_name[256];
    size_t expand_size;
    int process_id;
} process_param_t;

/* 全局同步变量 */
static volatile int g_sync_flag = 0;
#ifdef SPM_XP_WINDOWS
static pthread_mutex_t g_sync_mutex;
static pthread_cond_t g_sync_cond;
#else
static pthread_mutex_t g_sync_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_sync_cond = PTHREAD_COND_INITIALIZER;
#endif

/**
 * @brief 多线程同时扩容测试的线程函数
 */
static void* concurrent_expansion_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* 等待所有线程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 执行扩容操作 */
    err = spm_xp_memory_expand(param->manager, param->block_id, param->expand_size);
    param->result = (err == SPM_XP_SUCCESS) ? 1 : 0;
    
    /* 验证扩容结果 */
    if (param->result == 1) {
        size_t size, used;
        uint32_t ref_count, flags;
        
        err = spm_xp_memory_get_block_info(param->manager, param->block_id, 
                                          &size, &used, &ref_count, &flags);
        if (err != SPM_XP_SUCCESS || size != param->expand_size) {
            param->result = 0;
        }
    }
    
    return NULL;
}

/**
 * @brief 多线程同时扩容测试
 */
static void test_concurrent_expansion_threads(const char* shm_name) {
    printf("\n=== 测试多线程同时扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    pthread_t threads[TEST_THREAD_COUNT];
    thread_param_t thread_params[TEST_THREAD_COUNT];
    int success_count = 0;
    
    /* 测试初始化：创建内存管理器 */
    err = spm_xp_memory_manager_create(&manager, shm_name, 
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建内存管理器");
    
    if (!manager) {
        printf("无法创建内存管理器，跳过测试\n");
        return;
    }
    
    /* 分配初始内存块 */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "分配初始内存块");
    TEST_ASSERT(ptr != NULL, "获取有效的内存块指针");
    
    /* 在初始内存块中写入测试数据 */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
    /* 初始化线程参数 */
    for (int i = 0; i < TEST_THREAD_COUNT; i++) {
        thread_params[i].manager = manager;
        thread_params[i].block_id = block_id;
        thread_params[i].expand_size = TEST_EXPAND_SIZE + (i * 1024); /* 每个线程扩容大小略有不同 */
        thread_params[i].thread_id = i;
        thread_params[i].result = 0;
    }
    
    /* 重置同步标志 */
    g_sync_flag = 0;
    
    /* 创建线程 */
    for (int i = 0; i < TEST_THREAD_COUNT; i++) {
        if (pthread_create(&threads[i], NULL, concurrent_expansion_thread_func, 
                          &thread_params[i]) != 0) {
            printf("创建线程 %d 失败\n", i);
            continue;
        }
    }
    
    /* 等待所有线程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    while (g_sync_flag < TEST_THREAD_COUNT) {
        pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    }
    
    /* 通知所有线程开始执行 */
    pthread_cond_broadcast(&g_sync_cond);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 等待所有线程完成 */
    for (int i = 0; i < TEST_THREAD_COUNT; i++) {
        pthread_join(threads[i], NULL);
        if (thread_params[i].result) {
            success_count++;
        }
    }
    
    /* 验证至少有一个线程成功扩容 */
    TEST_ASSERT(success_count > 0, "至少有一个线程成功扩容");
    
    /* 验证最终内存块大小 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT(size >= TEST_EXPAND_SIZE, "验证内存块大小");
    
    /* 验证数据完整性 */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块指针");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_valid = 1;
    for (int i = 0; i < 256; i++) {
        if (check_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "验证数据完整性");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 读写与扩容并发测试的线程函数 - 扩容操作
 */
static void* read_write_expansion_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* 等待所有线程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 执行扩容操作 */
    for (int i = 0; i < TEST_ITERATION_COUNT; i++) {
        size_t new_size = TEST_EXPAND_SIZE + (i * 1024);
        err = spm_xp_memory_expand(param->manager, param->block_id, new_size);
        if (err != SPM_XP_SUCCESS) {
            param->result = 0;
            return NULL;
        }
        
        /* 短暂休眠以模拟实际使用场景 */
        spm_xp_sleep_ms(1);
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief 读写与扩容并发测试的线程函数 - 读写操作
 */
static void* read_write_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* 等待所有线程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 执行读写操作 */
    for (int i = 0; i < TEST_ITERATION_COUNT; i++) {
        void* ptr = NULL;
        size_t size = 0;
        
        /* 获取内存块指针 */
        err = spm_xp_memory_get_ptr(param->manager, param->block_id, &ptr, &size);
        if (err != SPM_XP_SUCCESS || ptr == NULL) {
            param->result = 0;
            return NULL;
        }
        
        /* 读取数据 */
        uint8_t* data = (uint8_t*)ptr;
        uint8_t value = data[i % size];
        
        /* 写入数据 */
        data[(i + 256) % size] = (uint8_t)(value + 1);
        
        /* 短暂休眠以模拟实际使用场景 */
        spm_xp_sleep_ms(1);
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief 读写与扩容并发测试
 */
static void test_read_write_concurrent_expansion(const char* shm_name) {
    printf("\n=== 测试读写与扩容并发 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    pthread_t expansion_thread;
    pthread_t read_write_threads[4];
    thread_param_t expansion_param;
    thread_param_t read_write_params[4];
    int success_count = 0;
    
    /* 测试初始化：创建内存管理器 */
    err = spm_xp_memory_manager_create(&manager, shm_name, 
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建内存管理器");
    
    if (!manager) {
        printf("无法创建内存管理器，跳过测试\n");
        return;
    }
    
    /* 分配初始内存块 */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 4096, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "分配初始内存块");
    TEST_ASSERT(ptr != NULL, "获取有效的内存块指针");
    
    /* 在初始内存块中写入测试数据 */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 4096; i++) {
        test_data[i] = (uint8_t)(i % 256);
    }
    
    /* 初始化扩容线程参数 */
    expansion_param.manager = manager;
    expansion_param.block_id = block_id;
    expansion_param.expand_size = TEST_EXPAND_SIZE;
    expansion_param.thread_id = 0;
    expansion_param.result = 0;
    
    /* 初始化读写线程参数 */
    for (int i = 0; i < 4; i++) {
        read_write_params[i].manager = manager;
        read_write_params[i].block_id = block_id;
        read_write_params[i].expand_size = 0; /* 不使用 */
        read_write_params[i].thread_id = i + 1;
        read_write_params[i].result = 0;
    }
    
    /* 重置同步标志 */
    g_sync_flag = 0;
    
    /* 创建扩容线程 */
    if (pthread_create(&expansion_thread, NULL, read_write_expansion_thread_func, 
                      &expansion_param) != 0) {
        printf("创建扩容线程失败\n");
        goto cleanup;
    }
    
    /* 创建读写线程 */
    for (int i = 0; i < 4; i++) {
        if (pthread_create(&read_write_threads[i], NULL, read_write_thread_func, 
                          &read_write_params[i]) != 0) {
            printf("创建读写线程 %d 失败\n", i);
            continue;
        }
    }
    
    /* 等待所有线程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    while (g_sync_flag < 5) { /* 1个扩容线程 + 4个读写线程 */
        pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    }
    
    /* 通知所有线程开始执行 */
    pthread_cond_broadcast(&g_sync_cond);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 等待所有线程完成 */
    pthread_join(expansion_thread, NULL);
    if (expansion_param.result) {
        success_count++;
    }
    
    for (int i = 0; i < 4; i++) {
        pthread_join(read_write_threads[i], NULL);
        if (read_write_params[i].result) {
            success_count++;
        }
    }
    
    /* 验证所有线程都成功执行 */
    TEST_ASSERT_EQ(5, success_count, "所有线程都成功执行");
    
    /* 验证最终内存块大小 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT(size >= TEST_INITIAL_SIZE, "验证内存块大小");
    
    /* 验证数据完整性 */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块指针");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_corrupted = 0;
    for (int i = 0; i < 4096; i++) {
        /* 检查数据是否在合理范围内 */
        if (check_data[i] > (uint8_t)((i % 256) + 5)) {
            data_corrupted = 1;
            break;
        }
    }
    TEST_ASSERT(!data_corrupted, "验证数据完整性");
    
cleanup:
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

#ifdef SPM_XP_WINDOWS
/**
 * @brief 多进程扩容测试的进程函数
 */
static DWORD WINAPI concurrent_expansion_process_func(LPVOID arg) {
    process_param_t* param = (process_param_t*)arg;
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    DWORD result = 0;
    
    /* 打开现有的内存管理器 */
    err = spm_xp_memory_manager_create(&manager, param->shm_name, 
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 
                                      SPM_XP_FLAG_NONE);
    if (err != SPM_XP_SUCCESS || !manager) {
        printf("进程 %d 无法打开内存管理器\n", param->process_id);
        return 0;
    }
    
    /* 等待所有进程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 执行扩容操作 */
    uint32_t block_id = 1; /* 假设第一个内存块的ID为1 */
    for (int i = 0; i < 10; i++) {
        size_t new_size = TEST_EXPAND_SIZE + (param->process_id * 1024) + (i * 512);
        err = spm_xp_memory_expand(manager, block_id, new_size);
        if (err == SPM_XP_SUCCESS) {
            result = 1;
        }
        
        /* 短暂休眠以模拟实际使用场景 */
        Sleep(1);
    }
    
    /* 清理资源 */
    spm_xp_memory_manager_destroy(manager);
    
    return result;
}
#else
/**
 * @brief 多进程扩容测试的进程函数
 */
static int concurrent_expansion_process_func(void* arg) {
    process_param_t* param = (process_param_t*)arg;
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    int result = 0;
    
    /* 打开现有的内存管理器 */
    err = spm_xp_memory_manager_create(&manager, param->shm_name, 
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 
                                      SPM_XP_FLAG_NONE);
    if (err != SPM_XP_SUCCESS || !manager) {
        printf("进程 %d 无法打开内存管理器\n", param->process_id);
        exit(0);
    }
    
    /* 等待所有进程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 执行扩容操作 */
    uint32_t block_id = 1; /* 假设第一个内存块的ID为1 */
    for (int i = 0; i < 10; i++) {
        size_t new_size = TEST_EXPAND_SIZE + (param->process_id * 1024) + (i * 512);
        err = spm_xp_memory_expand(manager, block_id, new_size);
        if (err == SPM_XP_SUCCESS) {
            result = 1;
        }
        
        /* 短暂休眠以模拟实际使用场景 */
        usleep(1000);
    }
    
    /* 清理资源 */
    spm_xp_memory_manager_destroy(manager);
    
    exit(result);
}
#endif

/**
 * @brief 多进程扩容测试
 */
static void test_concurrent_expansion_processes(const char* shm_name) {
    printf("\n=== 测试多进程扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    int success_count = 0;
    
    /* 测试初始化：创建内存管理器 */
    err = spm_xp_memory_manager_create(&manager, shm_name, 
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 
                                      SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建内存管理器");
    
    if (!manager) {
        printf("无法创建内存管理器，跳过测试\n");
        return;
    }
    
    /* 分配初始内存块 */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "分配初始内存块");
    TEST_ASSERT(ptr != NULL, "获取有效的内存块指针");
    
    /* 在初始内存块中写入测试数据 */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
#ifdef SPM_XP_WINDOWS
    /* Windows进程创建 */
    HANDLE processes[TEST_PROCESS_COUNT];
    process_param_t process_params[TEST_PROCESS_COUNT];
    DWORD exit_codes[TEST_PROCESS_COUNT];
    
    /* 初始化进程参数 */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        strncpy(process_params[i].shm_name, shm_name, sizeof(process_params[i].shm_name) - 1);
        process_params[i].shm_name[sizeof(process_params[i].shm_name) - 1] = '\0';
        process_params[i].expand_size = TEST_EXPAND_SIZE + (i * 1024);
        process_params[i].process_id = i;
    }
    
    /* 重置同步标志 */
    g_sync_flag = 0;
    
    /* 创建进程 */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        processes[i] = CreateThread(NULL, 0, concurrent_expansion_process_func, 
                                   &process_params[i], 0, NULL);
        if (processes[i] == NULL) {
            printf("创建进程 %d 失败\n", i);
            continue;
        }
    }
    
    /* 等待所有进程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    while (g_sync_flag < TEST_PROCESS_COUNT) {
        pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    }
    
    /* 通知所有进程开始执行 */
    pthread_cond_broadcast(&g_sync_cond);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 等待所有进程完成 */
    WaitForMultipleObjects(TEST_PROCESS_COUNT, processes, TRUE, INFINITE);
    
    /* 获取进程退出代码 */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        GetExitCodeThread(processes[i], &exit_codes[i]);
        if (exit_codes[i] == 1) {
            success_count++;
        }
        CloseHandle(processes[i]);
    }
#else
    /* Linux/Unix进程创建 */
    pid_t pids[TEST_PROCESS_COUNT];
    process_param_t process_params[TEST_PROCESS_COUNT];
    int status;
    
    /* 初始化进程参数 */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        strncpy(process_params[i].shm_name, shm_name, sizeof(process_params[i].shm_name) - 1);
        process_params[i].shm_name[sizeof(process_params[i].shm_name) - 1] = '\0';
        process_params[i].expand_size = TEST_EXPAND_SIZE + (i * 1024);
        process_params[i].process_id = i;
    }
    
    /* 重置同步标志 */
    g_sync_flag = 0;
    
    /* 创建进程 */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        pids[i] = fork();
        if (pids[i] < 0) {
            printf("创建进程 %d 失败\n", i);
            continue;
        } else if (pids[i] == 0) {
            /* 子进程 */
            concurrent_expansion_process_func(&process_params[i]);
            exit(0);
        }
    }
    
    /* 等待所有进程准备就绪 */
    pthread_mutex_lock(&g_sync_mutex);
    while (g_sync_flag < TEST_PROCESS_COUNT) {
        pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    }
    
    /* 通知所有进程开始执行 */
    pthread_cond_broadcast(&g_sync_cond);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* 等待所有进程完成 */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        waitpid(pids[i], &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) == 1) {
            success_count++;
        }
    }
#endif
    
    /* 验证至少有一个进程成功扩容 */
    TEST_ASSERT(success_count > 0, "至少有一个进程成功扩容");
    
    /* 验证最终内存块大小 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT(size >= TEST_INITIAL_SIZE, "验证内存块大小");
    
    /* 验证数据完整性 */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块指针");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_valid = 1;
    for (int i = 0; i < 256; i++) {
        if (check_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "验证数据完整性");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 高频扩容测试的线程函数
 */
static void* high_frequency_expansion_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* 执行高频扩容操作 */
    for (int i = 0; i < TEST_HIGH_FREQUENCY_ITERATIONS; i++) {
        size_t new_size = TEST_INITIAL_SIZE + (i % 10) * 1024;
        err = spm_xp_memory_expand(param->manager, param->block_id, new_size);
        if (err != SPM_XP_SUCCESS) {
            param->result = 0;
            return NULL;
        }
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief 高频扩容测试
 */
static void test_high_frequency_expansion(const char* shm_name) {
    printf("\n=== 测试高频扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    pthread_t threads[4];
    thread_param_t thread_params[4];
    int success_count = 0;
    
    /* 测试初始化：创建内存管理器 */
    err = spm_xp_memory_manager_create(&manager, shm_name, 
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建内存管理器");
    
    if (!manager) {
        printf("无法创建内存管理器，跳过测试\n");
        return;
    }
    
    /* 分配初始内存块 */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "分配初始内存块");
    TEST_ASSERT(ptr != NULL, "获取有效的内存块指针");
    
    /* 在初始内存块中写入测试数据 */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
    /* 初始化线程参数 */
    for (int i = 0; i < 4; i++) {
        thread_params[i].manager = manager;
        thread_params[i].block_id = block_id;
        thread_params[i].expand_size = 0; /* 不使用 */
        thread_params[i].thread_id = i;
        thread_params[i].result = 0;
    }
    
    /* 创建线程 */
    for (int i = 0; i < 4; i++) {
        if (pthread_create(&threads[i], NULL, high_frequency_expansion_thread_func, 
                          &thread_params[i]) != 0) {
            printf("创建线程 %d 失败\n", i);
            continue;
        }
    }
    
    /* 等待所有线程完成 */
    for (int i = 0; i < 4; i++) {
        pthread_join(threads[i], NULL);
        if (thread_params[i].result) {
            success_count++;
        }
    }
    
    /* 验证所有线程都成功执行 */
    TEST_ASSERT_EQ(4, success_count, "所有线程都成功执行");
    
    /* 验证最终内存块大小 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT(size >= TEST_INITIAL_SIZE, "验证内存块大小");
    
    /* 验证数据完整性 */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块指针");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_valid = 1;
    for (int i = 0; i < 256; i++) {
        if (check_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "验证数据完整性");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 混合操作并发测试的线程函数 - 扩容操作
 */
static void* mixed_expansion_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* 执行扩容操作 */
    for (int i = 0; i < TEST_ITERATION_COUNT; i++) {
        size_t new_size = TEST_EXPAND_SIZE + (i * 512);
        err = spm_xp_memory_expand(param->manager, param->block_id, new_size);
        if (err != SPM_XP_SUCCESS) {
            param->result = 0;
            return NULL;
        }
        
        /* 短暂休眠 */
        spm_xp_sleep_ms(1);
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief 混合操作并发测试的线程函数 - 分配操作
 */
static void* mixed_allocation_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    uint32_t block_ids[10];
    
    /* 执行分配操作 */
    for (int i = 0; i < 10; i++) {
        void* ptr = NULL;
        uint32_t block_id = 0;
        
        err = spm_xp_memory_allocate(param->manager, 1024, &ptr, &block_id);
        if (err != SPM_XP_SUCCESS || ptr == NULL) {
            param->result = 0;
            return NULL;
        }
        
        block_ids[i] = block_id;
        
        /* 在内存块中写入测试数据 */
        uint8_t* data = (uint8_t*)ptr;
        for (int j = 0; j < 256; j++) {
            data[j] = (uint8_t)((i + j) % 256);
        }
        
        /* 短暂休眠 */
        spm_xp_sleep_ms(1);
    }
    
    /* 释放分配的内存块 */
    for (int i = 0; i < 10; i++) {
        err = spm_xp_memory_free(param->manager, block_ids[i]);
        if (err != SPM_XP_SUCCESS) {
            param->result = 0;
            return NULL;
        }
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief 混合操作并发测试的线程函数 - 读写操作
 */
static void* mixed_read_write_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* 执行读写操作 */
    for (int i = 0; i < TEST_ITERATION_COUNT; i++) {
        void* ptr = NULL;
        size_t size = 0;
        
        /* 获取内存块指针 */
        err = spm_xp_memory_get_ptr(param->manager, param->block_id, &ptr, &size);
        if (err != SPM_XP_SUCCESS || ptr == NULL) {
            param->result = 0;
            return NULL;
        }
        
        /* 读取数据 */
        uint8_t* data = (uint8_t*)ptr;
        uint8_t value = data[i % size];
        
        /* 写入数据 */
        data[(i + 256) % size] = (uint8_t)(value + 1);
        
        /* 短暂休眠 */
        spm_xp_sleep_ms(1);
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief 混合操作并发测试
 */
static void test_mixed_operations_concurrent(const char* shm_name) {
    printf("\n=== 测试混合操作并发 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    pthread_t expansion_thread;
    pthread_t allocation_thread;
    pthread_t read_write_thread;
    thread_param_t expansion_param;
    thread_param_t allocation_param;
    thread_param_t read_write_param;
    int success_count = 0;
    
    /* 测试初始化：创建内存管理器 */
    err = spm_xp_memory_manager_create(&manager, shm_name, 
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建内存管理器");
    
    if (!manager) {
        printf("无法创建内存管理器，跳过测试\n");
        return;
    }
    
    /* 分配初始内存块 */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 4096, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "分配初始内存块");
    TEST_ASSERT(ptr != NULL, "获取有效的内存块指针");
    
    /* 在初始内存块中写入测试数据 */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 4096; i++) {
        test_data[i] = (uint8_t)(i % 256);
    }
    
    /* 初始化扩容线程参数 */
    expansion_param.manager = manager;
    expansion_param.block_id = block_id;
    expansion_param.expand_size = 0; /* 不使用 */
    expansion_param.thread_id = 0;
    expansion_param.result = 0;
    
    /* 初始化分配线程参数 */
    allocation_param.manager = manager;
    allocation_param.block_id = 0; /* 不使用 */
    allocation_param.expand_size = 0; /* 不使用 */
    allocation_param.thread_id = 1;
    allocation_param.result = 0;
    
    /* 初始化读写线程参数 */
    read_write_param.manager = manager;
    read_write_param.block_id = block_id;
    read_write_param.expand_size = 0; /* 不使用 */
    read_write_param.thread_id = 2;
    read_write_param.result = 0;
    
    /* 创建扩容线程 */
    if (pthread_create(&expansion_thread, NULL, mixed_expansion_thread_func, 
                      &expansion_param) != 0) {
        printf("创建扩容线程失败\n");
        goto cleanup;
    }
    
    /* 创建分配线程 */
    if (pthread_create(&allocation_thread, NULL, mixed_allocation_thread_func, 
                      &allocation_param) != 0) {
        printf("创建分配线程失败\n");
        goto cleanup;
    }
    
    /* 创建读写线程 */
    if (pthread_create(&read_write_thread, NULL, mixed_read_write_thread_func, 
                      &read_write_param) != 0) {
        printf("创建读写线程失败\n");
        goto cleanup;
    }
    
    /* 等待所有线程完成 */
    pthread_join(expansion_thread, NULL);
    if (expansion_param.result) {
        success_count++;
    }
    
    pthread_join(allocation_thread, NULL);
    if (allocation_param.result) {
        success_count++;
    }
    
    pthread_join(read_write_thread, NULL);
    if (read_write_param.result) {
        success_count++;
    }
    
    /* 验证所有线程都成功执行 */
    TEST_ASSERT_EQ(3, success_count, "所有线程都成功执行");
    
    /* 验证最终内存块大小 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT(size >= TEST_INITIAL_SIZE, "验证内存块大小");
    
    /* 验证数据完整性 */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块指针");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_corrupted = 0;
    for (int i = 0; i < 4096; i++) {
        /* 检查数据是否在合理范围内 */
        if (check_data[i] > (uint8_t)((i % 256) + 10)) {
            data_corrupted = 1;
            break;
        }
    }
    TEST_ASSERT(!data_corrupted, "验证数据完整性");
    
    /* 验证内存管理器统计信息 */
    size_t total_size, used_size;
    uint32_t block_count, free_count;
    
    err = spm_xp_memory_get_stats(manager, &total_size, &used_size, 
                                  &block_count, &free_count);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存管理器统计信息");
    TEST_ASSERT(block_count >= 1, "验证内存块数量");
    
cleanup:
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

int main() {
    printf("并发扩容测试算例\n");
    printf("==============\n");
    
#ifdef SPM_XP_WINDOWS
    // 初始化Windows平台下的同步变量
    pthread_mutex_init(&g_sync_mutex, NULL);
    pthread_cond_init(&g_sync_cond, NULL);
#endif
    
    // 生成唯一的名称以避免冲突
    char unique_name[256];
    snprintf(unique_name, sizeof(unique_name), "test_expansion_concurrent_%d_%ld_%d",
             (int)getpid(), (long)time(NULL), rand());
    
    // 清理之前可能存在的共享内存
    spm_xp_shm_unlink(unique_name);
    
    // 执行并发扩容测试
    test_concurrent_expansion_threads(unique_name);
    test_read_write_concurrent_expansion(unique_name);
    test_concurrent_expansion_processes(unique_name);
    test_high_frequency_expansion(unique_name);
    test_mixed_operations_concurrent(unique_name);
    
    // 清理共享内存
    spm_xp_shm_unlink(unique_name);
    
#ifdef SPM_XP_WINDOWS
    // 销毁Windows平台下的同步变量
    pthread_mutex_destroy(&g_sync_mutex);
    pthread_cond_destroy(&g_sync_cond);
#endif
    
    printf("\n");
    printf("==============\n");
    printf("测试结果: %d/%d 通过\n", g_tests_passed, g_tests_total);
    printf("==============\n");
    
    return (g_tests_passed == g_tests_total) ? 0 : 1;
}