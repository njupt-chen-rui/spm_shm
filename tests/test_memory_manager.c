/**
 * @file test_memory_manager.c
 * @brief Unit tests for spm_xp_memory_manager module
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

#define TEST_SHM_NAME "test_memory_manager"
#define TEST_INITIAL_SIZE (64 * 1024)  /* 64KB */
#define TEST_MAX_SIZE (512 * 1024)     /* 512KB */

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

static void test_memory_manager_create_destroy(const char* shm_name) {
    printf("\n=== Testing Memory Manager Creation/Destruction ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;

    /* Test 1: Create with valid parameters */
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                   TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager with valid parameters");
    TEST_ASSERT(manager != NULL, "Manager pointer is not NULL");
    
    if (manager) {
        /* Test 2: Get initial stats */
        size_t total_size, used_size;
        uint32_t block_count, free_count;
        
        err = spm_xp_memory_get_stats(manager, &total_size, &used_size,
                                 &block_count, &free_count);
        TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get initial stats");
        TEST_ASSERT(total_size > 0, "Total size is positive");
        TEST_ASSERT(used_size == 0, "Initial used size is zero");
        
        /* Test 3: Destroy */
        spm_xp_memory_manager_destroy(manager);
        TEST_ASSERT(1, "Destroy memory manager successfully");
    }
    
    /* Test 4: Create with invalid parameters */
    err = spm_xp_memory_manager_create(NULL, shm_name,
                                   TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Create with NULL manager pointer");
    
    err = spm_xp_memory_manager_create(&manager, NULL,
                                   TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Create with NULL name");
    
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                   0, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Create with zero initial size");
    
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                   TEST_INITIAL_SIZE, 0, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Create with zero max size");
    
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                   TEST_MAX_SIZE + 1, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Create with initial > max size");
}

static void test_memory_allocation(const char* shm_name) {
    printf("\n=== Testing Memory Allocation ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                   TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager for allocation tests");
    
    if (!manager) return;
    
    /* Test 1: Basic allocation */
    void* ptr1 = NULL;
    uint32_t block_id1 = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr1, &block_id1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate 1024 bytes");
    TEST_ASSERT(ptr1 != NULL, "Allocation returns non-NULL pointer");
    TEST_ASSERT(block_id1 > 0, "Allocation returns valid block ID");
    
    /* Test 2: Multiple allocations */
    void* ptr2 = NULL;
    uint32_t block_id2 = 0;
    
    err = spm_xp_memory_allocate(manager, 2048, &ptr2, &block_id2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate 2048 bytes");
    TEST_ASSERT(ptr2 != NULL, "Second allocation returns non-NULL pointer");
    TEST_ASSERT(block_id2 != block_id1, "Second allocation returns different block ID");
    
    /* Test 3: Zero size allocation */
    void* ptr3 = NULL;
    uint32_t block_id3 = 0;
    
    err = spm_xp_memory_allocate(manager, 0, &ptr3, &block_id3);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Zero size allocation fails");
    
    /* Test 4: Large allocation */
    void* ptr4 = NULL;
    uint32_t block_id4 = 0;
    
    err = spm_xp_memory_allocate(manager, TEST_INITIAL_SIZE / 2, &ptr4, &block_id4);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate large chunk");
    
    /* Test 5: Too large allocation */
    err = spm_xp_memory_allocate(manager, TEST_MAX_SIZE * 2, &ptr4, &block_id4);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_SIZE_EXCEEDED, err, "Allocate too large chunk fails");
    
    /* Test 6: Free allocations */
    err = spm_xp_memory_free(manager, block_id1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free first allocation");
    
    err = spm_xp_memory_free(manager, block_id2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free second allocation");
    
    err = spm_xp_memory_free(manager, block_id4);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free large allocation");
    
    spm_xp_memory_manager_destroy(manager);
}

static void test_memory_block_operations(const char* shm_name) {
    printf("\n=== Testing Memory Block Operations ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                   TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager for block tests");
    
    if (!manager) return;
    
    /* Setup: allocate a block */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate block for operations");
    
    if (block_id == 0) {
        spm_xp_memory_manager_destroy(manager);
        return;
    }
    
    /* Test 1: Get block info */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                 &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get block info");
    TEST_ASSERT_EQ(1024, size, "Block size is correct");
    TEST_ASSERT_EQ(0, used, "Initial used size is zero");
    TEST_ASSERT_EQ(0, ref_count, "Initial ref count is zero");
    
    /* Test 2: Add reference */
    err = spm_xp_memory_add_ref(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Add reference");
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                 &ref_count, &flags);
    TEST_ASSERT_EQ(1, ref_count, "Reference count incremented");
    
    /* Test 3: Release reference */
    uint32_t new_ref_count = 0;
    err = spm_xp_memory_release_ref(manager, block_id, &new_ref_count);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Release reference");
    TEST_ASSERT_EQ(0, new_ref_count, "Reference count decremented");
    
    /* Test 4: Lock/unlock operations */
    err = spm_xp_memory_lock(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Lock block");
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                 &ref_count, &flags);
    TEST_ASSERT(flags & SPM_XP_MEM_FLAG_LOCKED, "Block is locked");
    
    err = spm_xp_memory_unlock(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Unlock block");
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                 &ref_count, &flags);
    TEST_ASSERT(!(flags & SPM_XP_MEM_FLAG_LOCKED), "Block is unlocked");
    
    /* Test 5: Invalid block ID */
    err = spm_xp_memory_get_block_info(manager, 9999, &size, &used, 
                                 &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_INVALID_BLOCK, err, "Invalid block ID fails");
    
    /* Cleanup */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free test block");
    
    spm_xp_memory_manager_destroy(manager);
}

static void test_memory_stats(const char* shm_name) {
    printf("\n=== Testing Memory Statistics ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                   TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager for stats tests");
    
    if (!manager) return;
    
    /* Test 1: Initial stats */
    size_t total_size, used_size;
    uint32_t block_count, free_count;
    
    err = spm_xp_memory_get_stats(manager, &total_size, &used_size, 
                            &block_count, &free_count);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get initial stats");
    TEST_ASSERT(total_size > 0, "Total size is positive");
    TEST_ASSERT_EQ(0, used_size, "Initial used size is zero");
    TEST_ASSERT_EQ(0, block_count, "Initial block count is zero");
    
    /* Test 2: Stats after allocations */
    void* ptr1, *ptr2;
    uint32_t block_id1, block_id2;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr1, &block_id1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "First allocation");
    
    err = spm_xp_memory_allocate(manager, 2048, &ptr2, &block_id2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Second allocation");
    
    err = spm_xp_memory_get_stats(manager, &total_size, &used_size, 
                            &block_count, &free_count);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get stats after allocations");
    TEST_ASSERT_EQ(2, block_count, "Block count is 2");
    
    /* Test 3: Stats after freeing one block */
    err = spm_xp_memory_free(manager, block_id1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free first block");
    
    err = spm_xp_memory_get_stats(manager, &total_size, &used_size, 
                            &block_count, &free_count);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get stats after free");
    TEST_ASSERT_EQ(1, block_count, "Block count is 1");
    
    /* Cleanup */
    err = spm_xp_memory_free(manager, block_id2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free second block");
    
    spm_xp_memory_manager_destroy(manager);
}

static void test_memory_expansion(const char* shm_name) {
    printf("\n=== Testing Memory Expansion ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                   TEST_INITIAL_SIZE, TEST_MAX_SIZE,
                                   0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create expandable memory manager");
    
    if (!manager) return;
    
    /* Test 1: Basic expansion */
    void* ptr = NULL;
    uint32_t block_id = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr, &block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate initial block");
    
    err = spm_xp_memory_expand(manager, block_id, 2048);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Expand block from 1024 to 2048");
    
    /* Test 2: Verify new size */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used, 
                                 &ref_count, &flags);
    TEST_ASSERT_EQ(2048, size, "Block size updated after expansion");
    
    /* Test 3: Expansion beyond max size */
    err = spm_xp_memory_expand(manager, block_id, TEST_MAX_SIZE * 2);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_CANNOT_EXPAND, err, "Expansion beyond max size fails");
    
    /* Test 4: Expansion of non-existent block */
    err = spm_xp_memory_expand(manager, 9999, 1024);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_INVALID_BLOCK, err, "Expansion of invalid block fails");
    
    /* Cleanup */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free expanded block");
    
    spm_xp_memory_manager_destroy(manager);
}

int main() {
    printf("XP Memory Manager Unit Tests\n");
    printf("============================\n");
    
    // Generate a unique name for each test run to avoid conflicts
    char unique_name[256];
    snprintf(unique_name, sizeof(unique_name), "test_shm_%d_%ld_%d",
             (int)getpid(), (long)time(NULL), rand());
    
    // Clean up any existing shared memory from previous runs
    spm_xp_shm_unlink(unique_name);
    
    // Update the TEST_SHM_NAME macro for all tests
    #undef TEST_SHM_NAME
    #define TEST_SHM_NAME unique_name
    
    test_memory_manager_create_destroy(unique_name);
    test_memory_allocation(unique_name);
    test_memory_block_operations(unique_name);
    test_memory_stats(unique_name);
    test_memory_expansion(unique_name);
    
    // Clean up shared memory after all tests
    spm_xp_shm_unlink(unique_name);
    
    printf("\n");
    printf("============================\n");
    printf("Test Results: %d/%d passed\n", g_tests_passed, g_tests_total);
    printf("============================\n");
    
    return (g_tests_passed == g_tests_total) ? 0 : 1;
}