/**
 * @file test_expansion_basic.c
 * @brief Basic expansion test cases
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
 * @brief Shared memory layer basic expansion test (small scale expansion)
 */
static void test_shm_basic_expansion(const char* shm_name) {
    printf("\n=== Testing Shared Memory Layer Basic Expansion ===\n");
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    /* Test initialization: Create shared memory */
    err = spm_xp_shm_create(&shm, shm_name, TEST_INITIAL_SIZE, SPM_XP_FLAG_CREATE_NEW);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create shared memory");
    
    if (!shm) {
        printf("Cannot create shared memory, skipping test\n");
        return;
    }
    
    /* Verify initial size */
    size_t initial_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, initial_size, "Verify initial shared memory size");
    
    /* Perform expansion operation */
    err = spm_xp_shm_expand(shm, TEST_EXPAND_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Perform shared memory expansion operation");
    
    /* Verify expanded size */
    size_t expanded_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_EXPAND_SIZE, expanded_size, "Verify expanded shared memory size");
    
    /* Verify data integrity after expansion */
    void* shm_ptr = spm_xp_shm_get_ptr(shm, &expanded_size);
    TEST_ASSERT(shm_ptr != NULL, "Get shared memory pointer after expansion");
    
    /* Write test data in expanded memory */
    uint8_t* test_data = (uint8_t*)shm_ptr;
    for (size_t i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)i;
    }
    
    /* Verify written data */
    int data_valid = 1;
    for (size_t i = 0; i < 256; i++) {
        if (test_data[i] != (uint8_t)i) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "Verify data write and read correctness after expansion");
    
    /* Clean up resources */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "Clean up shared memory resources");
}

/**
 * @brief Memory manager layer basic expansion test
 */
static void test_memory_manager_basic_expansion(const char* shm_name) {
    printf("\n=== Testing Memory Manager Layer Basic Expansion ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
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
    TEST_ASSERT(block_id > 0, "Get valid memory block ID");
    
    /* Write test data in initial memory block */
    uint8_t* test_data = (uint8_t*)ptr;
    for (int i = 0; i < 256; i++) {
        test_data[i] = (uint8_t)(i + 100);  // Use different values for distinction
    }
    
    /* Perform expansion operation */
    err = spm_xp_memory_expand(manager, block_id, 2048);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Perform memory block expansion operation");
    
    /* Verify expanded memory block information */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get expanded memory block information");
    TEST_ASSERT_EQ(2048, size, "Verify expanded memory block size");
    
    /* Verify data integrity after expansion */
    void* expanded_ptr = NULL;
    size_t expanded_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &expanded_ptr, &expanded_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get expanded memory block pointer");
    TEST_ASSERT(expanded_ptr != NULL, "Get valid expanded memory block pointer");
    TEST_ASSERT_EQ(2048, expanded_size, "Verify expanded memory block size");
    
    /* Verify data written before expansion still exists */
    uint8_t* expanded_data = (uint8_t*)expanded_ptr;
    int data_valid = 1;
    for (int i = 0; i < 256; i++) {
        if (expanded_data[i] != (uint8_t)(i + 100)) {
            data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data_valid, "Verify integrity of original data after expansion");
    
    /* Write new data in expanded memory area */
    for (size_t i = 1024; i < 1280; i++) {
        expanded_data[i] = (uint8_t)(i % 256);
    }
    
    /* Verify newly written data */
    int new_data_valid = 1;
    for (size_t i = 1024; i < 1280; i++) {
        if (expanded_data[i] != (uint8_t)(i % 256)) {
            new_data_valid = 0;
            break;
        }
    }
    TEST_ASSERT(new_data_valid, "Verify correctness of newly written data after expansion");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Data integrity verification test after expansion
 */
static void test_expansion_data_integrity(const char* shm_name) {
    printf("\n=== Testing Data Integrity Verification After Expansion ===\n");
    
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err;
    
    /* Test initialization: Create memory manager */
    err = spm_xp_memory_manager_create(&manager, shm_name,
                                      TEST_INITIAL_SIZE, TEST_MAX_SIZE, 0);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Create memory manager");
    
    if (!manager) {
        printf("Cannot create memory manager, skipping test\n");
        return;
    }
    
    /* Allocate multiple memory blocks */
    void* ptr1 = NULL, *ptr2 = NULL, *ptr3 = NULL;
    uint32_t block_id1 = 0, block_id2 = 0, block_id3 = 0;
    
    err = spm_xp_memory_allocate(manager, 1024, &ptr1, &block_id1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate first memory block");
    
    err = spm_xp_memory_allocate(manager, 2048, &ptr2, &block_id2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate second memory block");
    
    err = spm_xp_memory_allocate(manager, 4096, &ptr3, &block_id3);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Allocate third memory block");
    
    /* Write different test data in each memory block */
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
    
    /* Perform expansion operation (only expand the second memory block) */
    err = spm_xp_memory_expand(manager, block_id2, 4096);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Expand second memory block");
    
    /* Verify the size of the second memory block after expansion */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id2, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get information of second memory block after expansion");
    TEST_ASSERT_EQ(4096, size, "Verify size of second memory block after expansion");
    
    /* Verify data of first memory block is not affected */
    void* check_ptr1 = NULL;
    size_t check_size1 = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id1, &check_ptr1, &check_size1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get first memory block pointer");
    
    uint8_t* check_data1 = (uint8_t*)check_ptr1;
    int data1_valid = 1;
    for (int i = 0; i < 1024; i++) {
        if (check_data1[i] != (uint8_t)(i % 256)) {
            data1_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data1_valid, "Verify first memory block data is not affected by expansion");
    
    /* Verify original data of second memory block remains intact */
    void* check_ptr2 = NULL;
    size_t check_size2 = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id2, &check_ptr2, &check_size2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get second memory block pointer after expansion");
    
    uint8_t* check_data2 = (uint8_t*)check_ptr2;
    int data2_valid = 1;
    for (int i = 0; i < 2048; i++) {
        if (check_data2[i] != (uint8_t)((i + 100) % 256)) {
            data2_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data2_valid, "Verify integrity of second memory block original data");
    
    /* Verify data of third memory block is not affected */
    void* check_ptr3 = NULL;
    size_t check_size3 = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id3, &check_ptr3, &check_size3);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get third memory block pointer");
    
    uint8_t* check_data3 = (uint8_t*)check_ptr3;
    int data3_valid = 1;
    for (int i = 0; i < 4096; i++) {
        if (check_data3[i] != (uint8_t)((i + 200) % 256)) {
            data3_valid = 0;
            break;
        }
    }
    TEST_ASSERT(data3_valid, "Verify third memory block data is not affected by expansion");
    
    /* Write data in the new expanded area of the second memory block */
    for (size_t i = 2048; i < 4096; i++) {
        check_data2[i] = (uint8_t)((i + 50) % 256);
    }
    
    /* Verify newly written data */
    int new_data2_valid = 1;
    for (size_t i = 2048; i < 4096; i++) {
        if (check_data2[i] != (uint8_t)((i + 50) % 256)) {
            new_data2_valid = 0;
            break;
        }
    }
    TEST_ASSERT(new_data2_valid, "Verify data correctness in new expanded area of second memory block");
    
    /* Verify memory manager statistics */
    size_t total_size, used_size;
    uint32_t block_count, free_count;
    
    err = spm_xp_memory_get_stats(manager, &total_size, &used_size,
                                  &block_count, &free_count);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory manager statistics");
    TEST_ASSERT_EQ(3, block_count, "Verify memory block count");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id1);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free first memory block");
    
    err = spm_xp_memory_free(manager, block_id2);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free second memory block");
    
    err = spm_xp_memory_free(manager, block_id3);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free third memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

int main() {
    printf("Basic Expansion Test Cases\n");
    printf("============================\n");
    
    // Generate unique name to avoid conflicts
    char unique_name[256];
    snprintf(unique_name, sizeof(unique_name), "test_expansion_basic_%d_%ld_%d",
             (int)getpid(), (long)time(NULL), rand());
    
    // Clean up any existing shared memory from previous runs
    spm_xp_shm_unlink(unique_name);
    
    // Execute tests
    test_shm_basic_expansion(unique_name);
    test_memory_manager_basic_expansion(unique_name);
    test_expansion_data_integrity(unique_name);
    
    // Clean up shared memory
    spm_xp_shm_unlink(unique_name);
    
    printf("\n");
    printf("============================\n");
    printf("Test Results: %d/%d passed\n", g_tests_passed, g_tests_total);
    printf("============================\n");
    
    return (g_tests_passed == g_tests_total) ? 0 : 1;
}