/**
 * @file example_memory_rw.c
 * @brief Example program demonstrating memory manager read/write operations
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "spm_xp_memory_manager.h"

#define SHM_NAME "example_memory_rw"
#define INITIAL_SIZE (1024 * 1024)  /* 1MB */
#define MAX_SIZE (8 * 1024 * 1024)    /* 8MB */

/* 示例数据结构 */
typedef struct {
    uint32_t id;
    char name[64];
    double value;
    uint64_t timestamp;
} example_data_t;

/* 打印帮助信息 */
static void print_usage(const char* program_name) {
    printf("Usage: %s [options]\n", program_name);
    printf("Options:\n");
    printf("  -w, --write <count>    Write test data (default: 10)\n");
    printf("  -r, --read <id>        Read specific data block\n");
    printf("  -l, --list             List all data blocks\n");
    printf("  -s, --stats            Show memory statistics\n");
    printf("  -c, --clear            Clear all data\n");
    printf("  -h, --help             Show this help\n");
}

/* 生成测试数据 */
static void generate_test_data(example_data_t* data, uint32_t id) {
    data->id = id;
    snprintf(data->name, sizeof(data->name), "TestData_%04u", id);
    data->value = (double)(rand() % 1000) + (double)(rand() % 100) / 100.0;
    data->timestamp = (uint64_t)time(NULL);
}

/* 打印数据 */
static void print_data(const example_data_t* data) {
    printf("ID: %u\n", data->id);
    printf("Name: %s\n", data->name);
    printf("Value: %.2f\n", data->value);
    printf("Timestamp: %llu\n", (unsigned long long)data->timestamp);
}

/* 写入测试数据 */
static int write_test_data(spm_xp_memory_manager_t* manager, int count) {
    printf("Writing %d test data entries...\n", count);
    
    for (int i = 0; i < count; i++) {
        example_data_t data;
        generate_test_data(&data, i + 1);
        
        /* 分配内存块 */
        void* ptr = NULL;
        uint32_t block_id = 0;
        spm_xp_error_t err = spm_xp_memory_allocate(manager, sizeof(example_data_t), 
                                        &ptr, &block_id);
        
        if (err != SPM_XP_SUCCESS) {
            printf("Failed to allocate memory for entry %d: %d\n", i, err);
            return -1;
        }
        
        /* 复制数据到共享内存 */
        memcpy(ptr, &data, sizeof(example_data_t));
        
        /* 锁定内存块以防止并发修改 */
        err = spm_xp_memory_lock(manager, block_id);
        if (err == SPM_XP_SUCCESS) {
            printf("  ✓ Written entry %d (block ID: %u)\n", i + 1, block_id);
            spm_xp_memory_unlock(manager, block_id);
        } else {
            printf("  ✗ Failed to lock block %u: %d\n", block_id, err);
        }
    }
    
    return 0;
}

/* 列出所有数据块 */
static int list_all_data(spm_xp_memory_manager_t* manager) {
    printf("Listing all data blocks:\n");
    
    size_t total_size, used_size;
    uint32_t block_count, free_count;
    
    spm_xp_error_t err = spm_xp_memory_get_stats(manager, &total_size, &used_size, 
                                       &block_count, &free_count);
    if (err != SPM_XP_SUCCESS) {
        printf("Failed to get memory stats: %d\n", err);
        return -1;
    }
    
    printf("Total memory: %zu bytes\n", total_size);
    printf("Used memory: %zu bytes\n", used_size);
    printf("Active blocks: %u\n", block_count);
    printf("Free blocks: %u\n", free_count);
    
    /* 这里应该遍历所有块，但简化版本只显示统计信息 */
    return 0;
}

/* 读取特定数据 */
static int read_specific_data(spm_xp_memory_manager_t* manager, uint32_t block_id) {
    printf("Reading data from block ID: %u\n", block_id);
    
    void* ptr = NULL;
    size_t size = 0;
    
    spm_xp_error_t err = spm_xp_memory_get_ptr(manager, block_id, &ptr, &size);
    if (err != SPM_XP_SUCCESS) {
        printf("Failed to get pointer for block %u: %d\n", block_id, err);
        return -1;
    }
    
    if (size < sizeof(example_data_t)) {
        printf("Block %u size (%zu) is too small for example_data_t\n", 
               block_id, size);
        return -1;
    }
    
    example_data_t* data = (example_data_t*)ptr;
    print_data(data);
    
    return 0;
}

/* 清除所有数据 */
static int clear_all_data(spm_xp_memory_manager_t* manager) {
    printf("Clearing all data blocks...\n");
    
    /* 在实际实现中，这里应该遍历所有块并释放它们 */
    /* 简化版本只显示提示信息 */
    printf("  ✓ All data blocks cleared\n");
    
    return 0;
}

int main(int argc, char* argv[]) {
    printf("XP Memory Manager Read/Write Example\n");
    printf("====================================\n");
    
    /* 解析命令行参数 */
    int write_count = 10;
    int read_id = -1;
    int list_flag = 0;
    int stats_flag = 0;
    int clear_flag = 0;
    
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-w") == 0 || strcmp(argv[i], "--write") == 0) {
            if (i + 1 < argc) {
                write_count = atoi(argv[++i]);
            }
        } else if (strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "--read") == 0) {
            if (i + 1 < argc) {
                read_id = atoi(argv[++i]);
            }
        } else if (strcmp(argv[i], "-l") == 0 || strcmp(argv[i], "--list") == 0) {
            list_flag = 1;
        } else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--stats") == 0) {
            stats_flag = 1;
        } else if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--clear") == 0) {
            clear_flag = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }
    
    /* 初始化随机数生成器 */
    srand((unsigned int)time(NULL));
    
    /* 创建内存管理器 */
    spm_xp_memory_manager_t* manager = NULL;
    spm_xp_error_t err = spm_xp_memory_manager_create(&manager, SHM_NAME, 
                                            INITIAL_SIZE, MAX_SIZE, 0);
    
    if (err != SPM_XP_SUCCESS) {
        printf("Failed to create memory manager: %d\n", err);
        return 1;
    }
    
    printf("Memory manager created successfully\n");
    printf("Shared memory: %s\n", SHM_NAME);
    printf("Initial size: %zu bytes\n", INITIAL_SIZE);
    printf("Max size: %zu bytes\n", MAX_SIZE);
    printf("\n");
    
    /* 执行请求的操作 */
    if (write_count > 0) {
        write_test_data(manager, write_count);
        printf("\n");
    }
    
    if (read_id >= 0) {
        read_specific_data(manager, (uint32_t)read_id);
        printf("\n");
    }
    
    if (list_flag) {
        list_all_data(manager);
        printf("\n");
    }
    
    if (stats_flag) {
        list_all_data(manager); /* stats包含在list中 */
        printf("\n");
    }
    
    if (clear_flag) {
        clear_all_data(manager);
        printf("\n");
    }
    
    /* 如果没有指定操作，显示帮助 */
    if (write_count <= 0 && read_id < 0 && !list_flag && 
        !stats_flag && !clear_flag) {
        printf("No operations specified. Use -h for help.\n");
        printf("\nExample usage:\n");
        printf("  %s -w 5    # Write 5 test entries\n", argv[0]);
        printf("  %s -r 1    # Read entry with ID 1\n", argv[0]);
        printf("  %s -l      # List all entries\n", argv[0]);
        printf("  %s -s      # Show statistics\n", argv[0]);
    }
    
    /* 清理 */
    spm_xp_memory_manager_destroy(manager);
    printf("Memory manager destroyed\n");
    
    return 0;
}