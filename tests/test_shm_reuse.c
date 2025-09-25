/*
 * tests/test_shm_reuse.c
 *
 * 测试：创建小的共享内存空间，将其填满，随机释放一半块，然后继续申请，检查是否能够重用空间。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdbool.h>
#include "spm_ip_shm.h"

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    const char* name = "spm_ip_reuse_test_shm";
    size_t shm_size = 1 * 1024 * 1024; // 1MB
    size_t block_size = 1024; // 1KB per allocation

    printf("创建共享内存 '%s' 大小=%llu bytes\n", name, (unsigned long long)shm_size);
    if (spm_ip_create_shm(&mgr, name, shm_size) != SPM_IP_SUCCESS) {
        fprintf(stderr, "spm_ip_create_shm failed\n");
        return 1;
    }

    printf("metadata_size=%llu\n", (unsigned long long)spm_ip_get_metadata_size());

    size_t capacity = (shm_size / block_size) + 16;
    void** blocks = (void**)malloc(sizeof(void*) * capacity);
    if (blocks == NULL) {
        fprintf(stderr, "malloc blocks failed\n");
        spm_ip_destroy_shm(&mgr, name);
        return 2;
    }
    size_t allocated = 0;

    // 先尽量把共享内存填满.
    while (allocated < capacity) {
        void* p = NULL;
        if (spm_ip_shm_allocate(mgr, block_size, &p) != SPM_IP_SUCCESS || p == NULL) {
            break;
        }
        memset(p, 0xAA, block_size);
        blocks[allocated++] = p;
    }

    printf("初次分配完成: blocks_allocated=%llu, free_size=%llu\n", (unsigned long long)allocated, (unsigned long long)spm_ip_get_shm_free_size(mgr));

    if (allocated == 0) {
        fprintf(stderr, "无法分配任何块，测试中止\n");
        free(blocks);
        spm_ip_destroy_shm(&mgr, name);
        return 3;
    }

    // 随机释放一半.
    srand((unsigned)time(NULL));
    int* idx = (int*)malloc(sizeof(int) * allocated);
    if (idx == NULL) {
        fprintf(stderr, "malloc idx failed\n");
        free(blocks);
        spm_ip_destroy_shm(&mgr, name);
        return 4;
    }
    for (size_t i = 0; i < allocated; ++i) idx[i] = (int)i;
    // shuffle
    for (size_t i = allocated - 1; i > 0; --i) {
        size_t j = (size_t)(rand() % (i + 1));
        int tmp = idx[i]; idx[i] = idx[j]; idx[j] = tmp;
    }

    size_t to_free = allocated / 2;
    for (size_t i = 0; i < to_free; ++i) {
        int id = idx[i];
        if (blocks[id]) {
            if (spm_ip_shm_deallocate(mgr, blocks[id]) != SPM_IP_SUCCESS) {
                fprintf(stderr, "deallocate failed at index %d\n", id);
            } else {
                blocks[id] = NULL;
            }
        }
    }

    printf("随机释放 %llu 个块后, free_size=%llu\n", (unsigned long long)to_free, (unsigned long long)spm_ip_get_shm_free_size(mgr));

    // 继续申请，目标是再分配与已释放相同数量的块，观察是否成功.
    size_t new_alloc = 0;
    for (size_t i = 0; i < to_free; ++i) {
        void* p = NULL;
        if (spm_ip_shm_allocate(mgr, block_size, &p) == SPM_IP_SUCCESS && p != NULL) {
            memset(p, 0x55, block_size);
            // 将新分配放入第一个空位.
            for (size_t k = 0; k < allocated; ++k) {
                if (blocks[k] == NULL) {
                    blocks[k] = p;
                    break;
                }
            }
            new_alloc++;
        } else {
            // allocation failed，可能碎片导致无法再次分配.
            break;
        }
    }

    printf("尝试重新分配 %llu 个块，实际成功 %llu 个，free_size=%llu\n", (unsigned long long)to_free, (unsigned long long)new_alloc, (unsigned long long)spm_ip_get_shm_free_size(mgr));

    // 清理：释放所有仍持有的块.
    size_t freed_final = 0;
    for (size_t i = 0; i < allocated; ++i) {
        if (blocks[i]) {
            if (spm_ip_shm_deallocate(mgr, blocks[i]) == SPM_IP_SUCCESS) {
                freed_final++;
            }
            blocks[i] = NULL;
        }
    }
    printf("最终释放块数=%llu, free_size=%llu\n", (unsigned long long)freed_final, (unsigned long long)spm_ip_get_shm_free_size(mgr));

    free(idx);
    free(blocks);

    if (spm_ip_destroy_shm(&mgr, name) != SPM_IP_SUCCESS) {
        fprintf(stderr, "destroy_shm failed\n");
        return 5;
    }

    printf("测试完成\n");
    return 0;
}