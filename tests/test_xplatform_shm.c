/**
 * @file test_spm_xp_shm.c
 * @brief Test program for cross-platform shared memory library
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "spm_xp_shm.h"

#define TEST_SHM_NAME "/test_shm"
#define TEST_DATA_SIZE 1024
#define TEST_ITERATIONS 10

int main(int argc, char* argv[]) {
    printf("Cross-Platform Shared Memory Library Test\n");
    printf("========================================\n\n");
    
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    uint8_t* test_data;
    uint8_t* read_data;
    uint8_t* write_data;
    size_t data_size;
    int passed = 0;
    int total = 0;
    
    /* Test 1: Create shared memory */
    printf("Test 1: Creating shared memory... ");
    total++;
    err = spm_xp_shm_create(&shm, TEST_SHM_NAME, TEST_DATA_SIZE, SPM_XP_FLAG_CREATE_NEW);
    if (err == SPM_XP_SUCCESS) {
        printf("PASSED\n");
        passed++;
    } else {
        printf("FAILED: %s\n", spm_xp_error_string(err));
        goto cleanup;
    }
    
    /* Test 2: Get pointer to shared memory */
    printf("Test 2: Getting shared memory pointer... ");
    total++;
    test_data = (uint8_t*)spm_xp_shm_get_ptr(shm, &data_size);
    if (test_data && data_size == TEST_DATA_SIZE) {
        printf("PASSED\n");
        passed++;
    } else {
        printf("FAILED\n");
        goto cleanup;
    }
    
    /* Test 3: Write test data */
    printf("Test 3: Writing test data... ");
    total++;
    /* Create test data to write */
    write_data = malloc(256);
    for (int i = 0; i < 256; i++) {
        write_data[i] = (uint8_t)i;
    }
    
    /* Print first 16 bytes of write data for debugging */
    printf("First 16 bytes of write data: ");
    for (int i = 0; i < 16; i++) {
        printf("%02x ", write_data[i]);
    }
    printf("\n");
    
    err = spm_xp_shm_write(shm, 1, write_data, 256, SPM_XP_DEFAULT_TIMEOUT);
    if (err == SPM_XP_SUCCESS) {
        printf("PASSED\n");
        passed++;
    } else {
        printf("FAILED: %s\n", spm_xp_error_string(err));
    }
    free(write_data);
    
    /* Test 4: Read test data */
    printf("Test 4: Reading test data... ");
    total++;
    read_data = malloc(256);
    size_t read_size = 256;
    uint32_t msg_type;
    err = spm_xp_shm_read(shm, &msg_type, read_data, &read_size, SPM_XP_DEFAULT_TIMEOUT);
    if (err == SPM_XP_SUCCESS && read_size == 256) {
        /* Verify data */
        int match = 1;
        int mismatch_pos = -1;
        for (int i = 0; i < 256; i++) {
            if (read_data[i] != (uint8_t)i) {
                match = 0;
                mismatch_pos = i;
                break;
            }
        }
        if (match) {
            printf("PASSED\n");
            passed++;
        } else {
            printf("FAILED: Data mismatch at position %d (expected=%d, actual=%d)\n", 
                   mismatch_pos, mismatch_pos, read_data[mismatch_pos]);
            /* Print first few bytes for debugging */
            printf("First 16 bytes: ");
            for (int i = 0; i < 16; i++) {
                printf("%02x ", read_data[i]);
            }
            printf("\n");
        }
    } else {
        printf("FAILED: %s\n", spm_xp_error_string(err));
    }
    free(read_data);
    
    /* Test 5: Statistics */
    printf("Test 5: Getting statistics... ");
    total++;
    uint64_t writes, reads;
    uint32_t usage, consumers;
    err = spm_xp_shm_get_stats(shm, &writes, &reads, &usage, &consumers);
    if (err == SPM_XP_SUCCESS) {
        printf("PASSED (Writes: %llu, Reads: %llu, Usage: %u%%, Consumers: %u)\n",
               (unsigned long long)writes, (unsigned long long)reads, usage, consumers);
        passed++;
    } else {
        printf("FAILED: %s\n", spm_xp_error_string(err));
    }
    
    /* Test 6: Error strings */
    printf("Test 6: Error strings... ");
    total++;
    const char* err_str = spm_xp_error_string(SPM_XP_SUCCESS);
    if (err_str && strcmp(err_str, "Success") == 0) {
        printf("PASSED\n");
        passed++;
    } else {
        printf("FAILED\n");
    }
    
    /* Test 7: Timestamp */
    printf("Test 7: Timestamp... ");
    total++;
    uint64_t ts1 = spm_xp_get_timestamp_us();
    spm_xp_sleep_ms(10);
    uint64_t ts2 = spm_xp_get_timestamp_us();
    /* Windows Sleep precision is limited, so we allow a much wider range */
    if (ts2 > ts1 && (ts2 - ts1) >= 8000 && (ts2 - ts1) <= 30000) {
        printf("PASSED\n");
        passed++;
    } else {
        printf("FAILED (ts1=%llu, ts2=%llu, diff=%llu)\n",
               (unsigned long long)ts1, (unsigned long long)ts2,
               (unsigned long long)(ts2 - ts1));
    }
    
    /* Test 8: CRC32 */
    printf("Test 8: CRC32... ");
    total++;
    const char* test_str = "Hello, World!";
    uint32_t crc1 = spm_xp_crc32(test_str, strlen(test_str));
    uint32_t crc2 = spm_xp_crc32(test_str, strlen(test_str));
    if (crc1 == crc2 && crc1 != 0) {
        printf("PASSED (0x%08X)\n", crc1);
        passed++;
    } else {
        printf("FAILED (crc1=0x%08X, crc2=0x%08X)\n", crc1, crc2);
    }
    
cleanup:
    if (shm) {
        spm_xp_shm_close(shm);
    }
    
    printf("\nTest Summary\n");
    printf("============\n");
    printf("Passed: %d/%d\n", passed, total);
    printf("Result: %s\n", (passed == total) ? "SUCCESS" : "FAILURE");
    
    return (passed == total) ? 0 : 1;
}