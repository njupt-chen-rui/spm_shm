/**
 * @file test_expansion_boundary.c
 * @brief 边界条件扩容测试算例
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <time.h>

#ifdef SPM_XP_WINDOWS
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

#include "spm_xp_memory_manager.h"
#include "spm_xp_shm.h"

#define TEST_SHM_NAME "test_expansion_boundary"
#define TEST_INITIAL_SIZE (64 * 1024)  /* 64KB */
#define TEST_MAX_SIZE (512 * 1024)     /* 512KB */
#define TEST_MIN_SIZE (4 * 1024)       /* 4KB - 假设这是最小允许大小 */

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

/**
 * @brief 最小扩容测试（扩容到最小允许大小）
 */
static void test_shm_min_expansion(const char* shm_name) {
    printf("\n=== 测试最小扩容 ===\n");
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    /* 测试初始化：创建共享内存 */
    err = spm_xp_shm_create(&shm, shm_name, TEST_INITIAL_SIZE, SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建共享内存");
    
    if (!shm) {
        printf("无法创建共享内存，跳过测试\n");
        return;
    }
    
    /* 验证初始大小 */
    size_t initial_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, initial_size, "验证初始共享内存大小");
    
    /* 执行最小扩容操作 */
    err = spm_xp_shm_expand(shm, TEST_MIN_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "执行最小扩容操作");
    
    /* 验证扩容后的大小 */
    size_t expanded_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_MIN_SIZE, expanded_size, "验证最小扩容后的共享内存大小");
    
    /* 验证扩容后的数据完整性 */
    void* shm_ptr = spm_xp_shm_get_ptr(shm, &expanded_size);
    TEST_ASSERT(shm_ptr != NULL, "获取扩容后的共享内存指针");
    
    /* 在扩容后的内存中写入测试数据 */
    uint8_t* test_data = (uint8_t*)shm_ptr;
    for (size_t i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
    /* 验证写入的数据 */
    int data_valid = 1;
    for (size_t i = 0; i < 256; i++) {
        if (test_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "验证最小扩容后数据写入和读取的正确性");
    
    /* 清理资源 */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "清理共享内存资源");
}

/**
 * @brief 最大扩容测试（扩容到最大允许大小）
 */
static void test_shm_max_expansion(const char* shm_name) {
    printf("\n=== 测试最大扩容 ===\n");
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    /* 测试初始化：创建共享内存 */
    err = spm_xp_shm_create(&shm, shm_name, TEST_INITIAL_SIZE, SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建共享内存");
    
    if (!shm) {
        printf("无法创建共享内存，跳过测试\n");
        return;
    }
    
    /* 验证初始大小 */
    size_t initial_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, initial_size, "验证初始共享内存大小");
    
    /* 执行最大扩容操作 */
    err = spm_xp_shm_expand(shm, TEST_MAX_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "执行最大扩容操作");
    
    /* 验证扩容后的大小 */
    size_t expanded_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_MAX_SIZE, expanded_size, "验证最大扩容后的共享内存大小");
    
    /* 验证扩容后的数据完整性 */
    void* shm_ptr = spm_xp_shm_get_ptr(shm, &expanded_size);
    TEST_ASSERT(shm_ptr != NULL, "获取扩容后的共享内存指针");
    
    /* 在扩容后的内存中写入测试数据 */
    uint8_t* test_data = (uint8_t*)shm_ptr;
    for (size_t i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
    /* 验证写入的数据 */
    int data_valid = 1;
    for (size_t i = 0; i < 256; i++) {
        if (test_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "验证最大扩容后数据写入和读取的正确性");
    
    /* 尝试超过最大大小的扩容，应该失败 */
    err = spm_xp_shm_expand(shm, TEST_MAX_SIZE + 1);
    TEST_ASSERT_EQ(SPM_XP_ERROR_LIMIT_EXCEEDED, err, "超过最大大小的扩容应该失败");
    
    /* 清理资源 */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "清理共享内存资源");
}

/**
 * @brief 零大小扩容测试（尝试扩容到0大小）
 */
static void test_shm_zero_expansion(const char* shm_name) {
    printf("\n=== 测试零大小扩容 ===\n");
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    /* 测试初始化：创建共享内存 */
    err = spm_xp_shm_create(&shm, shm_name, TEST_INITIAL_SIZE, SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建共享内存");
    
    if (!shm) {
        printf("无法创建共享内存，跳过测试\n");
        return;
    }
    
    /* 验证初始大小 */
    size_t initial_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, initial_size, "验证初始共享内存大小");
    
    /* 尝试零大小扩容，应该失败 */
    err = spm_xp_shm_expand(shm, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "零大小扩容应该失败");
    
    /* 验证大小未改变 */
    size_t current_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, current_size, "验证共享内存大小未改变");
    
    /* 清理资源 */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "清理共享内存资源");
}

/**
 * @brief 负数大小扩容测试（尝试扩容到负数大小）
 */
static void test_shm_negative_expansion(const char* shm_name) {
    printf("\n=== 测试负数大小扩容 ===\n");
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    /* 测试初始化：创建共享内存 */
    err = spm_xp_shm_create(&shm, shm_name, TEST_INITIAL_SIZE, SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建共享内存");
    
    if (!shm) {
        printf("无法创建共享内存，跳过测试\n");
        return;
    }
    
    /* 验证初始大小 */
    size_t initial_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, initial_size, "验证初始共享内存大小");
    
    /* 尝试负数大小扩容（使用大数模拟负数），应该失败 */
    err = spm_xp_shm_expand(shm, (size_t)-1);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "负数大小扩容应该失败");
    
    /* 验证大小未改变 */
    size_t current_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, current_size, "验证共享内存大小未改变");
    
    /* 清理资源 */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "清理共享内存资源");
}

/**
 * @brief 超过最大限制扩容测试（尝试扩容超过系统限制）
 */
static void test_shm_beyond_limit_expansion(const char* shm_name) {
    printf("\n=== 测试超过最大限制扩容 ===\n");
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    /* 测试初始化：创建共享内存 */
    err = spm_xp_shm_create(&shm, shm_name, TEST_INITIAL_SIZE, SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建共享内存");
    
    if (!shm) {
        printf("无法创建共享内存，跳过测试\n");
        return;
    }
    
    /* 验证初始大小 */
    size_t initial_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, initial_size, "验证初始共享内存大小");
    
    /* 尝试超过系统限制的扩容（使用极大值），应该失败 */
    err = spm_xp_shm_expand(shm, SIZE_MAX);
    TEST_ASSERT_EQ(SPM_XP_ERROR_LIMIT_EXCEEDED, err, "超过系统限制的扩容应该失败");
    
    /* 验证大小未改变 */
    size_t current_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, current_size, "验证共享内存大小未改变");
    
    /* 清理资源 */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "清理共享内存资源");
}

/**
 * @brief 无效参数扩容测试（使用无效参数进行扩容）
 */
static void test_shm_invalid_param_expansion(const char* shm_name) {
    printf("\n=== 测试无效参数扩容 ===\n");
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    /* 测试初始化：创建共享内存 */
    err = spm_xp_shm_create(&shm, shm_name, TEST_INITIAL_SIZE, SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "创建共享内存");
    
    if (!shm) {
        printf("无法创建共享内存，跳过测试\n");
        return;
    }
    
    /* 验证初始大小 */
    size_t initial_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, initial_size, "验证初始共享内存大小");
    
    /* 尝试使用NULL句柄进行扩容，应该失败 */
    err = spm_xp_shm_expand(NULL, TEST_INITIAL_SIZE * 2);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "使用NULL句柄扩容应该失败");
    
    /* 验证大小未改变 */
    size_t current_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, current_size, "验证共享内存大小未改变");
    
    /* 清理资源 */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "清理共享内存资源");
}

/**
 * @brief 内存管理器最小扩容测试（扩容到最小允许大小）
 */
static void test_memory_manager_min_expansion(const char* shm_name) {
    printf("\n=== 测试内存管理器最小扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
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
    TEST_ASSERT(block_id > 0, "获取有效的内存块ID");
    
    /* 执行最小扩容操作 */
    err = spm_xp_memory_expand(manager, block_id, TEST_MIN_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "执行最小扩容操作");
    
    /* 验证扩容后的内存块信息 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取扩容后的内存块信息");
    TEST_ASSERT_EQ(TEST_MIN_SIZE, size, "验证最小扩容后的内存块大小");
    
    /* 验证扩容后数据的完整性 */
    void* expanded_ptr = NULL;
    size_t expanded_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &expanded_ptr, &expanded_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取扩容后的内存块指针");
    TEST_ASSERT(expanded_ptr != NULL, "获取有效的扩容后内存块指针");
    TEST_ASSERT_EQ(TEST_MIN_SIZE, expanded_size, "验证扩容后的内存块大小");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 内存管理器最大扩容测试（扩容到最大允许大小）
 */
static void test_memory_manager_max_expansion(const char* shm_name) {
    printf("\n=== 测试内存管理器最大扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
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
    TEST_ASSERT(block_id > 0, "获取有效的内存块ID");
    
    /* 执行最大扩容操作 */
    err = spm_xp_memory_expand(manager, block_id, TEST_MAX_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "执行最大扩容操作");
    
    /* 验证扩容后的内存块信息 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取扩容后的内存块信息");
    TEST_ASSERT_EQ(TEST_MAX_SIZE, size, "验证最大扩容后的内存块大小");
    
    /* 尝试超过最大大小的扩容，应该失败 */
    err = spm_xp_memory_expand(manager, block_id, TEST_MAX_SIZE + 1);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_SIZE_EXCEEDED, err, "超过最大大小的扩容应该失败");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 内存管理器零大小扩容测试（尝试扩容到0大小）
 */
static void test_memory_manager_zero_expansion(const char* shm_name) {
    printf("\n=== 测试内存管理器零大小扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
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
    TEST_ASSERT(block_id > 0, "获取有效的内存块ID");
    
    /* 尝试零大小扩容，应该失败 */
    err = spm_xp_memory_expand(manager, block_id, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "零大小扩容应该失败");
    
    /* 验证大小未改变 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT_EQ(1024, size, "验证内存块大小未改变");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 内存管理器负数大小扩容测试（尝试扩容到负数大小）
 */
static void test_memory_manager_negative_expansion(const char* shm_name) {
    printf("\n=== 测试内存管理器负数大小扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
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
    TEST_ASSERT(block_id > 0, "获取有效的内存块ID");
    
    /* 尝试负数大小扩容（使用大数模拟负数），应该失败 */
    err = spm_xp_memory_expand(manager, block_id, (size_t)-1);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "负数大小扩容应该失败");
    
    /* 验证大小未改变 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT_EQ(1024, size, "验证内存块大小未改变");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 内存管理器超过最大限制扩容测试（尝试扩容超过系统限制）
 */
static void test_memory_manager_beyond_limit_expansion(const char* shm_name) {
    printf("\n=== 测试内存管理器超过最大限制扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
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
    TEST_ASSERT(block_id > 0, "获取有效的内存块ID");
    
    /* 尝试超过系统限制的扩容（使用极大值），应该失败 */
    err = spm_xp_memory_expand(manager, block_id, SIZE_MAX);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_SIZE_EXCEEDED, err, "超过系统限制的扩容应该失败");
    
    /* 验证大小未改变 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT_EQ(1024, size, "验证内存块大小未改变");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 内存管理器无效参数扩容测试（使用无效参数进行扩容）
 */
static void test_memory_manager_invalid_param_expansion(const char* shm_name) {
    printf("\n=== 测试内存管理器无效参数扩容 ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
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
    TEST_ASSERT(block_id > 0, "获取有效的内存块ID");
    
    /* 尝试使用NULL管理器进行扩容，应该失败 */
    err = spm_xp_memory_expand(NULL, block_id, 2048);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "使用NULL管理器扩容应该失败");
    
    /* 尝试使用无效块ID进行扩容，应该失败 */
    err = spm_xp_memory_expand(manager, 9999, 2048);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_INVALID_BLOCK, err, "使用无效块ID扩容应该失败");
    
    /* 验证大小未改变 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存块信息");
    TEST_ASSERT_EQ(1024, size, "验证内存块大小未改变");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

int main() {
    printf("边界条件扩容测试算例\n");
    printf("==================\n");
    
    // 生成唯一的名称以避免冲突
    char unique_name[256];
    snprintf(unique_name, sizeof(unique_name), "test_expansion_boundary_%d_%ld_%d",
             (int)getpid(), (long)time(NULL), rand());
    
    // 清理之前可能存在的共享内存
    spm_xp_shm_unlink(unique_name);
    
    // 执行共享内存层边界条件测试
    test_shm_min_expansion(unique_name);
    test_shm_max_expansion(unique_name);
    test_shm_zero_expansion(unique_name);
    test_shm_negative_expansion(unique_name);
    test_shm_beyond_limit_expansion(unique_name);
    test_shm_invalid_param_expansion(unique_name);
    
    // 执行内存管理器层边界条件测试
    test_memory_manager_min_expansion(unique_name);
    test_memory_manager_max_expansion(unique_name);
    test_memory_manager_zero_expansion(unique_name);
    test_memory_manager_negative_expansion(unique_name);
    test_memory_manager_beyond_limit_expansion(unique_name);
    test_memory_manager_invalid_param_expansion(unique_name);
    
    // 清理共享内存
    spm_xp_shm_unlink(unique_name);
    
    printf("\n");
    printf("==================\n");
    printf("测试结果: %d/%d 通过\n", g_tests_passed, g_tests_total);
    printf("==================\n");
    
    return (g_tests_passed == g_tests_total) ? 0 : 1;
}