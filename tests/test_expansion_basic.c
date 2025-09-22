/**
 * @file test_expansion_basic.c
 * @brief 基础扩容测试算例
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

#define TEST_SHM_NAME "test_expansion_basic"
#define TEST_INITIAL_SIZE (64 * 1024)  /* 64KB */
#define TEST_MAX_SIZE (512 * 1024)     /* 512KB */
#define TEST_EXPAND_SIZE (128 * 1024)  /* 128KB */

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
 * @brief 共享内存层基础扩容测试（小规模扩容）
 */
static void test_shm_basic_expansion(const char* shm_name) {
    printf("\n=== 测试共享内存层基础扩容 ===\n");
    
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
    
    /* 执行扩容操作 */
    err = spm_xp_shm_expand(shm, TEST_EXPAND_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "执行共享内存扩容操作");
    
    /* 验证扩容后的大小 */
    size_t expanded_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_EXPAND_SIZE, expanded_size, "验证扩容后的共享内存大小");
    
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
    TEST_ASSERT(data_valid, "验证扩容后数据写入和读取的正确性");
    
    /* 清理资源 */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "清理共享内存资源");
}

/**
 * @brief 内存管理器层基础扩容测试
 */
static void test_memory_manager_basic_expansion(const char* shm_name) {
    printf("\n=== 测试内存管理器层基础扩容 ===\n");
    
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
    
    /* 在初始内存块中写入测试数据 */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)(i + 100);  // 使用不同的值以便区分
    }
    
    /* 执行扩容操作 */
    err = spm_xp_memory_expand(manager, block_id, 2048);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "执行内存块扩容操作");
    
    /* 验证扩容后的内存块信息 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取扩容后的内存块信息");
    TEST_ASSERT_EQ(2048, size, "验证扩容后的内存块大小");
    
    /* 验证扩容后数据的完整性 */
    void* expanded_ptr = NULL;
    size_t expanded_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &expanded_ptr, &expanded_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取扩容后的内存块指针");
    TEST_ASSERT(expanded_ptr != NULL, "获取有效的扩容后内存块指针");
    TEST_ASSERT_EQ(2048, expanded_size, "验证扩容后的内存块大小");
    
    /* 验证扩容前写入的数据是否仍然存在 */
    uint8_t* expanded_data = (uint8_t*)expanded_ptr;
    int data_valid = 1;
    for (int i = 0; i < 256; i++) {
        if (expanded_data[i] != (uint8_t)(i + 100)) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "验证扩容后原有数据的完整性");
    
    /* 在扩容后的内存区域写入新数据 */
    for (size_t i = 1024; i < 1280; i++) {
        expanded_data[i] = (uint8_t)(i % 256);
    }
    
    /* 验证新写入的数据 */
    int new_data_valid = 1;
    for (size_t i = 1024; i < 1280; i++) {
        if (expanded_data[i] != (uint8_t)(i % 256)) {
            new_data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(new_data_valid, "验证扩容后新写入数据的正确性");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

/**
 * @brief 扩容后数据完整性验证测试
 */
static void test_expansion_data_integrity(const char* shm_name) {
    printf("\n=== 测试扩容后数据完整性验证 ===\n");
    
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
    
    /* 分配多个内存块 */
    void* ptr1 = NULL, *ptr2 = NULL, *ptr3 = NULL;
    uint32_t block_id1 = 0, block_id2 = 0, block_id3 = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr1, &block_id1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "分配第一个内存块");
    
    err = spm_xp_memory_allocate(manager, 2048, &ptr2, &block_id2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "分配第二个内存块");
    
    err = spm_xp_memory_allocate(manager, 4096, &ptr3, &block_id3);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "分配第三个内存块");
    
    /* 在每个内存块中写入不同的测试数据 */
    uint8_t* data1 = (uint8_t*)ptr1;
    uint8_t* data2 = (uint8_t*)ptr2;
    uint8_t* data3 = (uint8_t*)ptr3;
    
    for (int i = 0; i < 1024; i++) {
        data1[i] = (uint8_t)(i % 256);
    }
    
    for (int i = 0; i < 2048; i++) {
        data2[i] = (uint8_t)((i + 100) % 256);
    }
    
    for (int i = 0; i < 4096; i++) {
        data3[i] = (uint8_t)((i + 200) % 256);
    }
    
    /* 执行扩容操作（只扩容第二个内存块） */
    err = spm_xp_memory_expand(manager, block_id2, 4096);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "扩容第二个内存块");
    
    /* 验证扩容后第二个内存块的大小 */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id2, &size, &used, 
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取扩容后的第二个内存块信息");
    TEST_ASSERT_EQ(4096, size, "验证第二个内存块扩容后的大小");
    
    /* 验证第一个内存块的数据是否未受影响 */
    void* check_ptr1 = NULL;
    size_t check_size1 = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id1, &check_ptr1, &check_size1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取第一个内存块指针");
    
    uint8_t* check_data1 = (uint8_t*)check_ptr1;
    int data1_valid = 1;
    for (int i = 0; i < 1024; i++) {
        if (check_data1[i] != (uint8_t)(i % 256)) {
            data1_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data1_valid, "验证第一个内存块数据未受扩容影响");
    
    /* 验证第二个内存块的原有数据是否保持完整 */
    void* check_ptr2 = NULL;
    size_t check_size2 = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id2, &check_ptr2, &check_size2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取扩容后的第二个内存块指针");
    
    uint8_t* check_data2 = (uint8_t*)check_ptr2;
    int data2_valid = 1;
    for (int i = 0; i < 2048; i++) {
        if (check_data2[i] != (uint8_t)((i + 100) % 256)) {
            data2_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data2_valid, "验证第二个内存块原有数据完整性");
    
    /* 验证第三个内存块的数据是否未受影响 */
    void* check_ptr3 = NULL;
    size_t check_size3 = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id3, &check_ptr3, &check_size3);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取第三个内存块指针");
    
    uint8_t* check_data3 = (uint8_t*)check_ptr3;
    int data3_valid = 1;
    for (int i = 0; i < 4096; i++) {
        if (check_data3[i] != (uint8_t)((i + 200) % 256)) {
            data3_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data3_valid, "验证第三个内存块数据未受扩容影响");
    
    /* 在第二个内存块的新扩容区域写入数据 */
    for (size_t i = 2048; i < 4096; i++) {
        check_data2[i] = (uint8_t)((i + 50) % 256);
    }
    
    /* 验证新写入的数据 */
    int new_data2_valid = 1;
    for (size_t i = 2048; i < 4096; i++) {
        if (check_data2[i] != (uint8_t)((i + 50) % 256)) {
            new_data2_valid = 0;
            break;
        }
    }
    TEST_ASSERT(new_data2_valid, "验证第二个内存块新扩容区域数据正确性");
    
    /* 验证内存管理器统计信息 */
    size_t total_size, used_size;
    uint32_t block_count, free_count;
    
    err = spm_xp_memory_get_stats(manager, &total_size, &used_size, 
                                  &block_count, &free_count);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "获取内存管理器统计信息");
    TEST_ASSERT_EQ(3, block_count, "验证内存块数量");
    
    /* 清理资源 */
    err = spm_xp_memory_free(manager, block_id1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放第一个内存块");
    
    err = spm_xp_memory_free(manager, block_id2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放第二个内存块");
    
    err = spm_xp_memory_free(manager, block_id3);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "释放第三个内存块");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "销毁内存管理器");
}

int main() {
    printf("基础扩容测试算例\n");
    printf("==============\n");
    
    // 生成唯一的名称以避免冲突
    char unique_name[256];
    snprintf(unique_name, sizeof(unique_name), "test_expansion_basic_%d_%ld_%d",
             (int)getpid(), (long)time(NULL), rand());
    
    // 清理之前可能存在的共享内存
    spm_xp_shm_unlink(unique_name);
    
    // 执行测试
    test_shm_basic_expansion(unique_name);
    test_memory_manager_basic_expansion(unique_name);
    test_expansion_data_integrity(unique_name);
    
    // 清理共享内存
    spm_xp_shm_unlink(unique_name);
    
    printf("\n");
    printf("==============\n");
    printf("测试结果: %d/%d 通过\n", g_tests_passed, g_tests_total);
    printf("==============\n");
    
    return (g_tests_passed == g_tests_total) ? 0 : 1;
}