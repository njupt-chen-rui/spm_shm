/**
 * @file test_build.c
 * @brief Simple build test to verify compilation
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spm_xp_shm.h"

int main(int argc, char* argv[]) {
    printf("Cross-Platform Shared Memory Library Build Test\n");
    printf("================================================\n\n");
    
    /* Test error string function */
    printf("Testing error strings:\n");
    for (int i = 0; i <= SPM_XP_ERROR_LIMIT_EXCEEDED; i++) {
        printf("  Error %d: %s\n", i, spm_xp_error_string((spm_xp_error_t)i));
    }
    
    /* Test timestamp function */
    printf("\nTesting timestamp:\n");
    uint64_t ts = spm_xp_get_timestamp_us();
    printf("  Current timestamp: %llu microseconds\n", (unsigned long long)ts);
    
    /* Test CRC32 function */
    printf("\nTesting CRC32:\n");
    const char* test_data = "Hello, World!";
    uint32_t crc = spm_xp_crc32(test_data, strlen(test_data));
    printf("  CRC32 of '%s': 0x%08X\n", test_data, crc);
    
    /* Test sleep function */
    printf("\nTesting sleep (100ms)...\n");
    uint64_t before = spm_xp_get_timestamp_us();
    spm_xp_sleep_ms(100);
    uint64_t after = spm_xp_get_timestamp_us();
    printf("  Actual sleep time: %.2f ms\n", (after - before) / 1000.0);
    
    /* Print compilation info */
    printf("\nCompilation Info:\n");
#ifdef _WIN32
    printf("  Platform: Windows\n");
    #ifdef __MINGW32__
    printf("  Compiler: MinGW\n");
    #elif defined(__CYGWIN__)
    printf("  Compiler: Cygwin\n");
    #elif defined(_MSC_VER)
    printf("  Compiler: MSVC\n");
    #else
    printf("  Compiler: Unknown Windows\n");
    #endif
#else
    printf("  Platform: POSIX/Linux\n");
    #ifdef __GNUC__
    printf("  Compiler: GCC %d.%d.%d\n", __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__);
    #else
    printf("  Compiler: Unknown POSIX\n");
    #endif
#endif
    
    printf("\n  Shared Memory Version: %d.%d.%d\n", 
           SPM_XP_SHM_VERSION_MAJOR, SPM_XP_SHM_VERSION_MINOR, SPM_XP_SHM_VERSION_PATCH);
    printf("  Protocol Version: %d\n", SPM_XP_SHM_PROTOCOL_VERSION);
    printf("  Magic Number: 0x%08X\n", SPM_XP_SHM_MAGIC);
    
    printf("\nBuild test completed successfully!\n");
    return 0;
}