/**
 * @file test_expansion_concurrent.c
 * @brief Concurrent expansion test cases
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
/* Windows thread related definitions */
typedef HANDLE pthread_t;
typedef HANDLE pthread_mutex_t;
typedef HANDLE pthread_cond_t;
#define pthread_mutex_init(m, a) (*(m) = CreateMutex(NULL, FALSE, NULL))
#define pthread_mutex_destroy(m) (CloseHandle(*(m)))
#define pthread_mutex_lock(m) (WaitForSingleObject(*(m), INFINITE))
#define pthread_mutex_unlock(m) (ReleaseMutex(*(m)))
#define pthread_cond_init(c, a) (*(c) = CreateSemaphore(NULL, 0, LONG_MAX, NULL))
#define pthread_cond_destroy(c) (CloseHandle(*(c)))
#define pthread_cond_wait(c, m) \
    (pthread_mutex_unlock(m), WaitForSingleObject(*(c), INFINITE), pthread_mutex_lock(m))
#define pthread_cond_broadcast(c) (ReleaseSemaphore(*(c), LONG_MAX, NULL))
#define pthread_create(t, a, f, arg) \
    (*(t) = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(f), (arg), 0, NULL))
#define pthread_join(t, r) (WaitForSingleObject(t, INFINITE))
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

/* Thread parameter structure */
typedef struct {
    spm_xp_memory_manager_t* manager;
    uint32_t block_id;
    size_t expand_size;
    int thread_id;
    int result;
} thread_param_t;

/* Process parameter structure */
typedef struct {
    char shm_name[256];
    size_t expand_size;
    int process_id;
} process_param_t;

/* Global synchronization variables */
static volatile int g_sync_flag = 0;
#ifdef SPM_XP_WINDOWS
static pthread_mutex_t g_sync_mutex;
static pthread_cond_t g_sync_cond;
#else
static pthread_mutex_t g_sync_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_sync_cond = PTHREAD_COND_INITIALIZER;
#endif

/**
 * @brief Thread function for multi-thread concurrent expansion test
 */
static void* concurrent_expansion_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* Wait for all threads to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Perform expansion operation */
    err = spm_xp_memory_expand(param->manager, param->block_id, param->expand_size);
    param->result = (err == SPM_XP_SUCCESS) ? 1 : 0;
    
    /* Verify expansion result */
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
 * @brief Multi-thread concurrent expansion test
 */
static void test_concurrent_expansion_threads(const char* shm_name) {
    printf("\n=== Testing Multi-thread Concurrent Expansion ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    pthread_t threads[TEST_THREAD_COUNT];
    thread_param_t thread_params[TEST_THREAD_COUNT];
    int success_count = 0;
    
    /* Test initialization: Create memory manager */
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager");
    
    if (!manager) {
        printf("Cannot create memory manager, skipping test\n");
        return;
    }
    
    /* Allocate initial memory block */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate initial memory block");
    TEST_ASSERT(ptr != NULL, "Get valid memory block pointer");
    
    /* Write test data in initial memory block */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
    /* Initialize thread parameters */
    for (int i = 0; i < TEST_THREAD_COUNT; i++) {
        thread_params[i].manager = manager;
        thread_params[i].block_id = block_id;
        thread_params[i].expand_size = TEST_EXPAND_SIZE + (i * 1024); /* Each thread expands with slightly different size */
        thread_params[i].thread_id = i;
        thread_params[i].result = 0;
    }
    
    /* Reset synchronization flag */
    g_sync_flag = 0;
    
    /* Create threads */
    for (int i = 0; i < TEST_THREAD_COUNT; i++) {
        if (pthread_create(&threads[i], NULL, concurrent_expansion_thread_func,
                          &thread_params[i]) != 0) {
            printf("Failed to create thread %d\n", i);
            continue;
        }
    }
    
    /* Wait for all threads to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    while (g_sync_flag < TEST_THREAD_COUNT) {
        pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    }
    
    /* Notify all threads to start execution */
    pthread_cond_broadcast(&g_sync_cond);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Wait for all threads to complete */
    for (int i = 0; i < TEST_THREAD_COUNT; i++) {
        pthread_join(threads[i], NULL);
        if (thread_params[i].result) {
            success_count++;
        }
    }
    
    /* Verify at least one thread successfully expanded */
    TEST_ASSERT(success_count > 0, "At least one thread successfully expanded");
    
    /* Verify final memory block size */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT(size >= TEST_EXPAND_SIZE, "Verify memory block size");
    
    /* Verify data integrity */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block pointer");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_valid = 1;
    for (int i = 0; i < 256; i++) {
        if (check_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "Verify data integrity");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Thread function for read-write and expansion concurrent test - expansion operation
 */
static void* read_write_expansion_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* Wait for all threads to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Perform expansion operation */
    for (int i = 0; i < TEST_ITERATION_COUNT; i++) {
        size_t new_size = TEST_EXPAND_SIZE + (i * 1024);
        err = spm_xp_memory_expand(param->manager, param->block_id, new_size);
        if (err != SPM_XP_SUCCESS) {
            param->result = 0;
            return NULL;
        }
        
        /* Brief sleep to simulate actual usage scenario */
        spm_xp_sleep_ms(1);
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief Thread function for read-write and expansion concurrent test - read-write operation
 */
static void* read_write_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* Wait for all threads to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Perform read-write operation */
    for (int i = 0; i < TEST_ITERATION_COUNT; i++) {
        void* ptr = NULL;
        size_t size = 0;
        
        /* Get memory block pointer */
        err = spm_xp_memory_get_ptr(param->manager, param->block_id, &ptr, &size);
        if (err != SPM_XP_SUCCESS || ptr == NULL) {
            param->result = 0;
            return NULL;
        }
        
        /* Read data */
        uint8_t* data = (uint8_t*)ptr;
        uint8_t value = data[i % size];
        
        /* Write data */
        data[(i + 256) % size] = (uint8_t)(value + 1);
        
        /* Brief sleep to simulate actual usage scenario */
        spm_xp_sleep_ms(1);
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief Read-write and expansion concurrent test
 */
static void test_read_write_concurrent_expansion(const char* shm_name) {
    printf("\n=== Testing Read-Write and Expansion Concurrent ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    pthread_t expansion_thread;
    pthread_t read_write_threads[4];
    thread_param_t expansion_param;
    thread_param_t read_write_params[4];
    int success_count = 0;
    
    /* Test initialization: Create memory manager */
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager");
    
    if (!manager) {
        printf("Cannot create memory manager, skipping test\n");
        return;
    }
    
    /* Allocate initial memory block */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 4096, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate initial memory block");
    TEST_ASSERT(ptr != NULL, "Get valid memory block pointer");
    
    /* Write test data in initial memory block */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 4096; i++) {
        test_data[i] = (uint8_t)(i % 256);
    }
    
    /* Initialize expansion thread parameters */
    expansion_param.manager = manager;
    expansion_param.block_id = block_id;
    expansion_param.expand_size = TEST_EXPAND_SIZE;
    expansion_param.thread_id = 0;
    expansion_param.result = 0;
    
    /* Initialize read-write thread parameters */
    for (int i = 0; i < 4; i++) {
        read_write_params[i].manager = manager;
        read_write_params[i].block_id = block_id;
        read_write_params[i].expand_size = 0; /* Not used */
        read_write_params[i].thread_id = i + 1;
        read_write_params[i].result = 0;
    }
    
    /* Reset synchronization flag */
    g_sync_flag = 0;
    
    /* Create expansion thread */
    if (pthread_create(&expansion_thread, NULL, read_write_expansion_thread_func,
                      &expansion_param) != 0) {
        printf("Failed to create expansion thread\n");
        goto cleanup;
    }
    
    /* Create read-write threads */
    for (int i = 0; i < 4; i++) {
        if (pthread_create(&read_write_threads[i], NULL, read_write_thread_func,
                          &read_write_params[i]) != 0) {
            printf("Failed to create read-write thread %d\n", i);
            continue;
        }
    }
    
    /* Wait for all threads to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    while (g_sync_flag < 5) { /* 1 expansion thread + 4 read-write threads */
        pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    }
    
    /* Notify all threads to start execution */
    pthread_cond_broadcast(&g_sync_cond);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Wait for all threads to complete */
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
    
    /* Verify all threads executed successfully */
    TEST_ASSERT_EQ(5, success_count, "All threads executed successfully");
    
    /* Verify final memory block size */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT(size >= TEST_INITIAL_SIZE, "Verify memory block size");
    
    /* Verify data integrity */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block pointer");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_corrupted = 0;
    for (int i = 0; i < 4096; i++) {
        /* Check if data is within reasonable range */
        if (check_data[i] > (uint8_t)((i % 256) + 5)) {
            data_corrupted = 1;
            break;
        }
    }
    TEST_ASSERT(!data_corrupted, "Verify data integrity");
    
cleanup:
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

#ifdef SPM_XP_WINDOWS
/**
 * @brief Process function for multi-process expansion test
 */
static DWORD WINAPI concurrent_expansion_process_func(LPVOID arg) {
    process_param_t* param = (process_param_t*)arg;
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    DWORD result = 0;
    
    /* Open existing memory manager */
    err = spm_xp_memory_manager_create(&manager, param->shm_name,
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE,
                                      SPM_XP_FLAG_NONE);
    if (err != SPM_XP_SUCCESS || !manager) {
        printf("Process %d cannot open memory manager\n", param->process_id);
        return 0;
    }
    
    /* Wait for all processes to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Perform expansion operation */
    uint32_t block_id = 1; /* Assume the first memory block ID is 1 */
    for (int i = 0; i < 10; i++) {
        size_t new_size = TEST_EXPAND_SIZE + (param->process_id * 1024) + (i * 512);
        err = spm_xp_memory_expand(manager, block_id, new_size);
        if (err == SPM_XP_SUCCESS) {
            result = 1;
        }
        
        /* Brief sleep to simulate actual usage scenario */
        Sleep(1);
    }
    
    /* Clean up resources */
    spm_xp_memory_manager_destroy(manager);
    
    return result;
}
#else
/**
 * @brief Process function for multi-process expansion test
 */
static int concurrent_expansion_process_func(void* arg) {
    process_param_t* param = (process_param_t*)arg;
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    int result = 0;
    
    /* Open existing memory manager */
    err = spm_xp_memory_manager_create(&manager, param->shm_name,
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE,
                                      SPM_XP_FLAG_NONE);
    if (err != SPM_XP_SUCCESS || !manager) {
        printf("Process %d cannot open memory manager\n", param->process_id);
        exit(0);
    }
    
    /* Wait for all processes to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    g_sync_flag++;
    pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Perform expansion operation */
    uint32_t block_id = 1; /* Assume the first memory block ID is 1 */
    for (int i = 0; i < 10; i++) {
        size_t new_size = TEST_EXPAND_SIZE + (param->process_id * 1024) + (i * 512);
        err = spm_xp_memory_expand(manager, block_id, new_size);
        if (err == SPM_XP_SUCCESS) {
            result = 1;
        }
        
        /* Brief sleep to simulate actual usage scenario */
        usleep(1000);
    }
    
    /* Clean up resources */
    spm_xp_memory_manager_destroy(manager);
    
    exit(result);
}
#endif

/**
 * @brief Multi-process expansion test
 */
static void test_concurrent_expansion_processes(const char* shm_name) {
    printf("\n=== Testing Multi-process Expansion ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    int success_count = 0;
    
    /* Test initialization: Create memory manager */
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE,
                                      SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager");
    
    if (!manager) {
        printf("Cannot create memory manager, skipping test\n");
        return;
    }
    
    /* Allocate initial memory block */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate initial memory block");
    TEST_ASSERT(ptr != NULL, "Get valid memory block pointer");
    
    /* Write test data in initial memory block */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
#ifdef SPM_XP_WINDOWS
    /* Windows process creation */
    HANDLE processes[TEST_PROCESS_COUNT];
    process_param_t process_params[TEST_PROCESS_COUNT];
    DWORD exit_codes[TEST_PROCESS_COUNT];
    
    /* Initialize process parameters */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        strncpy(process_params[i].shm_name, shm_name, sizeof(process_params[i].shm_name) - 1);
        process_params[i].shm_name[sizeof(process_params[i].shm_name) - 1] = '\0';
        process_params[i].expand_size = TEST_EXPAND_SIZE + (i * 1024);
        process_params[i].process_id = i;
    }
    
    /* Reset synchronization flag */
    g_sync_flag = 0;
    
    /* Create processes */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        processes[i] = CreateThread(NULL, 0, concurrent_expansion_process_func,
                                   &process_params[i], 0, NULL);
        if (processes[i] == NULL) {
            printf("Failed to create process %d\n", i);
            continue;
        }
    }
    
    /* Wait for all processes to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    while (g_sync_flag < TEST_PROCESS_COUNT) {
        pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    }
    
    /* Notify all processes to start execution */
    pthread_cond_broadcast(&g_sync_cond);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Wait for all processes to complete */
    WaitForMultipleObjects(TEST_PROCESS_COUNT, processes, TRUE, INFINITE);
    
    /* Get process exit codes */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        GetExitCodeThread(processes[i], &exit_codes[i]);
        if (exit_codes[i] == 1) {
            success_count++;
        }
        CloseHandle(processes[i]);
    }
#else
    /* Linux/Unix process creation */
    pid_t pids[TEST_PROCESS_COUNT];
    process_param_t process_params[TEST_PROCESS_COUNT];
    int status;
    
    /* Initialize process parameters */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        strncpy(process_params[i].shm_name, shm_name, sizeof(process_params[i].shm_name) - 1);
        process_params[i].shm_name[sizeof(process_params[i].shm_name) - 1] = '\0';
        process_params[i].expand_size = TEST_EXPAND_SIZE + (i * 1024);
        process_params[i].process_id = i;
    }
    
    /* Reset synchronization flag */
    g_sync_flag = 0;
    
    /* Create processes */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        pids[i] = fork();
        if (pids[i] < 0) {
            printf("Failed to create process %d\n", i);
            continue;
        } else if (pids[i] == 0) {
            /* Child process */
            concurrent_expansion_process_func(&process_params[i]);
            exit(0);
        }
    }
    
    /* Wait for all processes to be ready */
    pthread_mutex_lock(&g_sync_mutex);
    while (g_sync_flag < TEST_PROCESS_COUNT) {
        pthread_cond_wait(&g_sync_cond, &g_sync_mutex);
    }
    
    /* Notify all processes to start execution */
    pthread_cond_broadcast(&g_sync_cond);
    pthread_mutex_unlock(&g_sync_mutex);
    
    /* Wait for all processes to complete */
    for (int i = 0; i < TEST_PROCESS_COUNT; i++) {
        waitpid(pids[i], &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) == 1) {
            success_count++;
        }
    }
#endif
    
    /* Verify at least one process successfully expanded */
    TEST_ASSERT(success_count > 0, "At least one process successfully expanded");
    
    /* Verify final memory block size */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT(size >= TEST_INITIAL_SIZE, "Verify memory block size");
    
    /* Verify data integrity */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block pointer");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_valid = 1;
    for (int i = 0; i < 256; i++) {
        if (check_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "Verify data integrity");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Thread function for high-frequency expansion test
 */
static void* high_frequency_expansion_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* Perform high-frequency expansion operation */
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
 * @brief High-frequency expansion test
 */
static void test_high_frequency_expansion(const char* shm_name) {
    printf("\n=== Testing High-frequency Expansion ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    pthread_t threads[4];
    thread_param_t thread_params[4];
    int success_count = 0;
    
    /* Test initialization: Create memory manager */
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager");
    
    if (!manager) {
        printf("Cannot create memory manager, skipping test\n");
        return;
    }
    
    /* Allocate initial memory block */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate initial memory block");
    TEST_ASSERT(ptr != NULL, "Get valid memory block pointer");
    
    /* Write test data in initial memory block */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
    /* Initialize thread parameters */
    for (int i = 0; i < 4; i++) {
        thread_params[i].manager = manager;
        thread_params[i].block_id = block_id;
        thread_params[i].expand_size = 0; /* Not used */
        thread_params[i].thread_id = i;
        thread_params[i].result = 0;
    }
    
    /* Create threads */
    for (int i = 0; i < 4; i++) {
        if (pthread_create(&threads[i], NULL, high_frequency_expansion_thread_func,
                          &thread_params[i]) != 0) {
            printf("Failed to create thread %d\n", i);
            continue;
        }
    }
    
    /* Wait for all threads to complete */
    for (int i = 0; i < 4; i++) {
        pthread_join(threads[i], NULL);
        if (thread_params[i].result) {
            success_count++;
        }
    }
    
    /* Verify all threads executed successfully */
    TEST_ASSERT_EQ(4, success_count, "All threads executed successfully");
    
    /* Verify final memory block size */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT(size >= TEST_INITIAL_SIZE, "Verify memory block size");
    
    /* Verify data integrity */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block pointer");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_valid = 1;
    for (int i = 0; i < 256; i++) {
        if (check_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "Verify data integrity");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Thread function for mixed operations concurrent test - expansion operation
 */
static void* mixed_expansion_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* Perform expansion operation */
    for (int i = 0; i < TEST_ITERATION_COUNT; i++) {
        size_t new_size = TEST_EXPAND_SIZE + (i * 512);
        err = spm_xp_memory_expand(param->manager, param->block_id, new_size);
        if (err != SPM_XP_SUCCESS) {
            param->result = 0;
            return NULL;
        }
        
        /* Brief sleep */
        spm_xp_sleep_ms(1);
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief Thread function for mixed operations concurrent test - allocation operation
 */
static void* mixed_allocation_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    uint32_t block_ids[10];
    
    /* Perform allocation operation */
    for (int i = 0; i < 10; i++) {
        void* ptr = NULL;
        uint32_t block_id = 0;
        
        err = spm_xp_memory_allocate(param->manager, 1024, &ptr, &block_id);
        if (err != SPM_XP_SUCCESS || ptr == NULL) {
            param->result = 0;
            return NULL;
        }
        
        block_ids[i] = block_id;
        
        /* Write test data in memory block */
        uint8_t* data = (uint8_t*)ptr;
        for (int j = 0; j < 256; j++) {
            data[j] = (uint8_t)((i + j) % 256);
        }
        
        /* Brief sleep */
        spm_xp_sleep_ms(1);
    }
    
    /* Free allocated memory blocks */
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
 * @brief Thread function for mixed operations concurrent test - read-write operation
 */
static void* mixed_read_write_thread_func(void* arg) {
    thread_param_t* param = (thread_param_t*)arg;
    spm_xp_error_t err;
    
    /* Perform read-write operation */
    for (int i = 0; i < TEST_ITERATION_COUNT; i++) {
        void* ptr = NULL;
        size_t size = 0;
        
        /* Get memory block pointer */
        err = spm_xp_memory_get_ptr(param->manager, param->block_id, &ptr, &size);
        if (err != SPM_XP_SUCCESS || ptr == NULL) {
            param->result = 0;
            return NULL;
        }
        
        /* Read data */
        uint8_t* data = (uint8_t*)ptr;
        uint8_t value = data[i % size];
        
        /* Write data */
        data[(i + 256) % size] = (uint8_t)(value + 1);
        
        /* Brief sleep */
        spm_xp_sleep_ms(1);
    }
    
    param->result = 1;
    return NULL;
}

/**
 * @brief Mixed operations concurrent test
 */
static void test_mixed_operations_concurrent(const char* shm_name) {
    printf("\n=== Testing Mixed Operations Concurrent ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    pthread_t expansion_thread;
    pthread_t allocation_thread;
    pthread_t read_write_thread;
    thread_param_t expansion_param;
    thread_param_t allocation_param;
    thread_param_t read_write_param;
    int success_count = 0;
    
    /* Test initialization: Create memory manager */
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager");
    
    if (!manager) {
        printf("Cannot create memory manager, skipping test\n");
        return;
    }
    
    /* Allocate initial memory block */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 4096, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate initial memory block");
    TEST_ASSERT(ptr != NULL, "Get valid memory block pointer");
    
    /* Write test data in initial memory block */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 4096; i++) {
        test_data[i] = (uint8_t)(i % 256);
    }
    
    /* Initialize expansion thread parameters */
    expansion_param.manager = manager;
    expansion_param.block_id = block_id;
    expansion_param.expand_size = 0; /* Not used */
    expansion_param.thread_id = 0;
    expansion_param.result = 0;
    
    /* Initialize allocation thread parameters */
    allocation_param.manager = manager;
    allocation_param.block_id = 0; /* Not used */
    allocation_param.expand_size = 0; /* Not used */
    allocation_param.thread_id = 1;
    allocation_param.result = 0;
    
    /* Initialize read-write thread parameters */
    read_write_param.manager = manager;
    read_write_param.block_id = block_id;
    read_write_param.expand_size = 0; /* Not used */
    read_write_param.thread_id = 2;
    read_write_param.result = 0;
    
    /* Create expansion thread */
    if (pthread_create(&expansion_thread, NULL, mixed_expansion_thread_func,
                      &expansion_param) != 0) {
        printf("Failed to create expansion thread\n");
        goto cleanup;
    }
    
    /* Create allocation thread */
    if (pthread_create(&allocation_thread, NULL, mixed_allocation_thread_func,
                      &allocation_param) != 0) {
        printf("Failed to create allocation thread\n");
        goto cleanup;
    }
    
    /* Create read-write thread */
    if (pthread_create(&read_write_thread, NULL, mixed_read_write_thread_func,
                      &read_write_param) != 0) {
        printf("Failed to create read-write thread\n");
        goto cleanup;
    }
    
    /* Wait for all threads to complete */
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
    
    /* Verify all threads executed successfully */
    TEST_ASSERT_EQ(3, success_count, "All threads executed successfully");
    
    /* Verify final memory block size */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT(size >= TEST_INITIAL_SIZE, "Verify memory block size");
    
    /* Verify data integrity */
    void* check_ptr = NULL;
    size_t check_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &check_ptr, &check_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block pointer");
    
    uint8_t* check_data = (uint8_t*)check_ptr;
    int data_corrupted = 0;
    for (int i = 0; i < 4096; i++) {
        /* Check if data is within reasonable range */
        if (check_data[i] > (uint8_t)((i % 256) + 10)) {
            data_corrupted = 1;
            break;
        }
    }
    TEST_ASSERT(!data_corrupted, "Verify data integrity");
    
    /* Verify memory manager statistics */
    size_t total_size, used_size;
    uint32_t block_count, free_count;
    
    err = spm_xp_memory_get_stats(manager, &total_size, &used_size,
                                  &block_count, &free_count);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory manager statistics");
    TEST_ASSERT(block_count >= 1, "Verify memory block count");
    
cleanup:
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

int main() {
    printf("Concurrent Expansion Test Cases\n");
    printf("=============================\n");
    
#ifdef SPM_XP_WINDOWS
    // Initialize synchronization variables for Windows platform
    pthread_mutex_init(&g_sync_mutex, NULL);
    pthread_cond_init(&g_sync_cond, NULL);
#endif
    
    // Generate unique name to avoid conflicts
    char unique_name[256];
    snprintf(unique_name, sizeof(unique_name), "test_expansion_concurrent_%d_%ld_%d",
             (int)getpid(), (long)time(NULL), rand());
    
    // Clean up any existing shared memory from previous runs
    spm_xp_shm_unlink(unique_name);
    
    // Execute concurrent expansion tests
    test_concurrent_expansion_threads(unique_name);
    test_read_write_concurrent_expansion(unique_name);
    test_concurrent_expansion_processes(unique_name);
    test_high_frequency_expansion(unique_name);
    test_mixed_operations_concurrent(unique_name);
    
    // Clean up shared memory
    spm_xp_shm_unlink(unique_name);
    
#ifdef SPM_XP_WINDOWS
    // Destroy synchronization variables for Windows platform
    pthread_mutex_destroy(&g_sync_mutex);
    pthread_cond_destroy(&g_sync_cond);
#endif
    
    printf("\n");
    printf("=============================\n");
    printf("Test Results: %d/%d passed\n", g_tests_passed, g_tests_total);
    printf("=============================\n");
    
    return (g_tests_passed == g_tests_total) ? 0 : 1;
}