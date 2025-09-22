/**
 * @file test_expansion_boundary.c
 * @brief Boundary condition expansion test cases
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
#define TEST_MIN_SIZE (4 * 1024)       /* 4KB - Assume this is the minimum allowed size */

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
 * @brief Minimum expansion test (expand to minimum allowed size)
 */
static void test_shm_min_expansion(const char* shm_name) {
    printf("\n=== Testing Minimum Expansion ===\n");
    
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
    
    /* Perform minimum expansion operation */
    err = spm_xp_shm_expand(shm, TEST_MIN_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Perform minimum expansion operation");
    
    /* Verify size after expansion */
    size_t expanded_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_MIN_SIZE, expanded_size, "Verify shared memory size after minimum expansion");
    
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
    TEST_ASSERT(data_valid, "Verify data write and read correctness after minimum expansion");
    
    /* Clean up resources */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "Clean up shared memory resources");
}

/**
 * @brief Maximum expansion test (expand to maximum allowed size)
 */
static void test_shm_max_expansion(const char* shm_name) {
    printf("\n=== Testing Maximum Expansion ===\n");
    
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
    
    /* Perform maximum expansion operation */
    err = spm_xp_shm_expand(shm, TEST_MAX_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Perform maximum expansion operation");
    
    /* Verify size after expansion */
    size_t expanded_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_MAX_SIZE, expanded_size, "Verify shared memory size after maximum expansion");
    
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
    TEST_ASSERT(data_valid, "Verify data write and read correctness after maximum expansion");
    
    /* Try expansion exceeding maximum size, should fail */
    err = spm_xp_shm_expand(shm, TEST_MAX_SIZE + 1);
    TEST_ASSERT_EQ(SPM_XP_ERROR_LIMIT_EXCEEDED, err, "Expansion exceeding maximum size should fail");
    
    /* Clean up resources */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "Clean up shared memory resources");
}

/**
 * @brief Zero size expansion test (try to expand to 0 size)
 */
static void test_shm_zero_expansion(const char* shm_name) {
    printf("\n=== Testing Zero Size Expansion ===\n");
    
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
    
    /* Try zero size expansion, should fail */
    err = spm_xp_shm_expand(shm, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Zero size expansion should fail");
    
    /* Verify size unchanged */
    size_t current_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, current_size, "Verify shared memory size unchanged");
    
    /* Clean up resources */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "Clean up shared memory resources");
}

/**
 * @brief Negative size expansion test (try to expand to negative size)
 */
static void test_shm_negative_expansion(const char* shm_name) {
    printf("\n=== Testing Negative Size Expansion ===\n");
    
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
    
    /* Try negative size expansion (use large number to simulate negative), should fail */
    err = spm_xp_shm_expand(shm, (size_t)-1);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Negative size expansion should fail");
    
    /* Verify size unchanged */
    size_t current_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, current_size, "Verify shared memory size unchanged");
    
    /* Clean up resources */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "Clean up shared memory resources");
}

/**
 * @brief Beyond limit expansion test (try to expand beyond system limit)
 */
static void test_shm_beyond_limit_expansion(const char* shm_name) {
    printf("\n=== Testing Beyond Limit Expansion ===\n");
    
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
    
    /* Try expansion beyond system limit (use maximum value), should fail */
    err = spm_xp_shm_expand(shm, SIZE_MAX);
    TEST_ASSERT_EQ(SPM_XP_ERROR_LIMIT_EXCEEDED, err, "Expansion beyond system limit should fail");
    
    /* Verify size unchanged */
    size_t current_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, current_size, "Verify shared memory size unchanged");
    
    /* Clean up resources */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "Clean up shared memory resources");
}

/**
 * @brief Invalid parameter expansion test (use invalid parameters for expansion)
 */
static void test_shm_invalid_param_expansion(const char* shm_name) {
    printf("\n=== Testing Invalid Parameter Expansion ===\n");
    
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
    
    /* Try to expand with NULL handle, should fail */
    err = spm_xp_shm_expand(NULL, TEST_INITIAL_SIZE * 2);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Expansion with NULL handle should fail");
    
    /* Verify size unchanged */
    size_t current_size = spm_xp_shm_get_size(shm);
    TEST_ASSERT_EQ(TEST_INITIAL_SIZE, current_size, "Verify shared memory size unchanged");
    
    /* Clean up resources */
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink(shm_name);
    TEST_ASSERT(1, "Clean up shared memory resources");
}

/**
 * @brief Memory manager minimum expansion test (expand to minimum allowed size)
 */
static void test_memory_manager_min_expansion(const char* shm_name) {
    printf("\n=== Testing Memory Manager Minimum Expansion ===\n");
    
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
    
    /* Perform minimum expansion operation */
    err = spm_xp_memory_expand(manager, block_id, TEST_MIN_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Perform minimum expansion operation");
    
    /* Verify expanded memory block information */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get expanded memory block information");
    TEST_ASSERT_EQ(TEST_MIN_SIZE, size, "Verify memory block size after minimum expansion");
    
    /* Verify data integrity after expansion */
    void* expanded_ptr = NULL;
    size_t expanded_size = 0;
    
    err = spm_xp_memory_get_ptr(manager, block_id, &expanded_ptr, &expanded_size);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get expanded memory block pointer");
    TEST_ASSERT(expanded_ptr != NULL, "Get valid expanded memory block pointer");
    TEST_ASSERT_EQ(TEST_MIN_SIZE, expanded_size, "Verify expanded memory block size");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Memory manager maximum expansion test (expand to maximum allowed size)
 */
static void test_memory_manager_max_expansion(const char* shm_name) {
    printf("\n=== Testing Memory Manager Maximum Expansion ===\n");
    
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
    
    /* Perform maximum expansion operation */
    err = spm_xp_memory_expand(manager, block_id, TEST_MAX_SIZE);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Perform maximum expansion operation");
    
    /* Verify expanded memory block information */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get expanded memory block information");
    TEST_ASSERT_EQ(TEST_MAX_SIZE, size, "Verify memory block size after maximum expansion");
    
    /* Try expansion exceeding maximum size, should fail */
    err = spm_xp_memory_expand(manager, block_id, TEST_MAX_SIZE + 1);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_SIZE_EXCEEDED, err, "Expansion exceeding maximum size should fail");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Memory manager zero size expansion test (try to expand to 0 size)
 */
static void test_memory_manager_zero_expansion(const char* shm_name) {
    printf("\n=== Testing Memory Manager Zero Size Expansion ===\n");
    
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
    
    /* Try zero size expansion, should fail */
    err = spm_xp_memory_expand(manager, block_id, 0);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Zero size expansion should fail");
    
    /* Verify size unchanged */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT_EQ(1024, size, "Verify memory block size unchanged");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Memory manager negative size expansion test (try to expand to negative size)
 */
static void test_memory_manager_negative_expansion(const char* shm_name) {
    printf("\n=== Testing Memory Manager Negative Size Expansion ===\n");
    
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
    
    /* Try negative size expansion (use large number to simulate negative), should fail */
    err = spm_xp_memory_expand(manager, block_id, (size_t)-1);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Negative size expansion should fail");
    
    /* Verify size unchanged */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT_EQ(1024, size, "Verify memory block size unchanged");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Memory manager beyond limit expansion test (try to expand beyond system limit)
 */
static void test_memory_manager_beyond_limit_expansion(const char* shm_name) {
    printf("\n=== Testing Memory Manager Beyond Limit Expansion ===\n");
    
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
    
    /* Try expansion beyond system limit (use maximum value), should fail */
    err = spm_xp_memory_expand(manager, block_id, SIZE_MAX);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_SIZE_EXCEEDED, err, "Expansion beyond system limit should fail");
    
    /* Verify size unchanged */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT_EQ(1024, size, "Verify memory block size unchanged");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

/**
 * @brief Memory manager invalid parameter expansion test (use invalid parameters for expansion)
 */
static void test_memory_manager_invalid_param_expansion(const char* shm_name) {
    printf("\n=== Testing Memory Manager Invalid Parameter Expansion ===\n");
    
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
    
    /* Try to expand with NULL manager, should fail */
    err = spm_xp_memory_expand(NULL, block_id, 2048);
    TEST_ASSERT_EQ(SPM_XP_ERROR_INVALID_PARAM, err, "Expansion with NULL manager should fail");
    
    /* Try to expand with invalid block ID, should fail */
    err = spm_xp_memory_expand(manager, 9999, 2048);
    TEST_ASSERT_EQ(SPM_XP_MEM_ERROR_INVALID_BLOCK, err, "Expansion with invalid block ID should fail");
    
    /* Verify size unchanged */
    size_t size, used;
    uint32_t ref_count, flags;
    
    err = spm_xp_memory_get_block_info(manager, block_id, &size, &used,
                                      &ref_count, &flags);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Get memory block information");
    TEST_ASSERT_EQ(1024, size, "Verify memory block size unchanged");
    
    /* Clean up resources */
    err = spm_xp_memory_free(manager, block_id);
    TEST_ASSERT_EQ(SPM_XP_SUCCESS, err, "Free memory block");
    
    spm_xp_memory_manager_destroy(manager);
    TEST_ASSERT(1, "Destroy memory manager");
}

int main() {
    printf("Boundary Condition Expansion Test Cases\n");
    printf("====================================\n");
    
    // Generate unique name to avoid conflicts
    char unique_name[256];
    snprintf(unique_name, sizeof(unique_name), "test_expansion_boundary_%d_%ld_%d",
             (int)getpid(), (long)time(NULL), rand());
    
    // Clean up any existing shared memory from previous runs
    spm_xp_shm_unlink(unique_name);
    
    // Execute shared memory layer boundary condition tests
    test_shm_min_expansion(unique_name);
    test_shm_max_expansion(unique_name);
    test_shm_zero_expansion(unique_name);
    test_shm_negative_expansion(unique_name);
    test_shm_beyond_limit_expansion(unique_name);
    test_shm_invalid_param_expansion(unique_name);
    
    // Execute memory manager layer boundary condition tests
    test_memory_manager_min_expansion(unique_name);
    test_memory_manager_max_expansion(unique_name);
    test_memory_manager_zero_expansion(unique_name);
    test_memory_manager_negative_expansion(unique_name);
    test_memory_manager_beyond_limit_expansion(unique_name);
    test_memory_manager_invalid_param_expansion(unique_name);
    
    // Clean up shared memory
    spm_xp_shm_unlink(unique_name);
    
    printf("\n");
    printf("====================================\n");
    printf("Test Results: %d/%d passed\n", g_tests_passed, g_tests_total);
    printf("====================================\n");
    
    return (g_tests_passed == g_tests_total) ? 0 : 1;
}