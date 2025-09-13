
# 概念验证原型 (POC)

这是一个简单但完整的跨平台共享内存概念验证原型，用于验证核心设计的可行性。

## 1. 核心头文件 (simple_shm.h)

```c
// simple_shm.h - 简单的跨平台共享内存 POC
#ifndef SIMPLE_SHM_H
#define SIMPLE_SHM_H

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

// 平台检测
#ifdef _WIN32
    #include <windows.h>
    #define IS_WINDOWS 1
    #define IS_POSIX 0
#else
    #include <sys/mman.h>
    #include <sys/stat.h>
    #include <fcntl.h>
    #include <unistd.h>
    #include <semaphore.h>
    #include <pthread.h>
    #include <errno.h>
    #define IS_WINDOWS 0
    #define IS_POSIX 1
#endif

// 简单的共享内存结构
typedef struct {
    uint32_t magic;           // 0x12345678 - 验证有效性
    uint32_t version;         // 版本号
    uint32_t buffer_size;     // 缓冲区大小
    volatile uint32_t counter;  // 消息计数器
    volatile uint32_t lock;     // 简单的自旋锁
    char data[1024];          // 数据缓冲区
} shm_buffer_t;

// 跨平台句柄
typedef struct {
    void* mem_ptr;            // 内存指针
    size_t size;              // 大小
    char name[256];           // 名称
    
    #ifdef _WIN32
    HANDLE file_mapping;      // Windows 文件映射
    HANDLE mutex;             // Windows 互斥锁
    #else
    int shm_fd;              // POSIX 共享内存文件描述符
    sem_t* semaphore;        // POSIX 信号量
    #endif
} shm_handle_t;

// API 函数
shm_handle_t* shm_create(const char* name, size_t size);
shm_handle_t* shm_open(const char* name);
void shm_close(shm_handle_t* handle);
void shm_destroy(shm_handle_t* handle);
bool shm_lock(shm_handle_t* handle, uint32_t timeout_ms);
void shm_unlock(shm_handle_t* handle);

#endif // SIMPLE_SHM_H
```

## 2. 实现文件 (simple_shm.c)

```c
// simple_shm.c - 跨平台共享内存实现
#include "simple_shm.h"

// Windows 实现
#ifdef _WIN32

shm_handle_t* shm_create(const char* name, size_t size) {
    shm_handle_t* handle = calloc(1, sizeof(shm_handle_t));
    if (!handle) return NULL;
    
    // 保存名称
    snprintf(handle->name, sizeof(handle->name), "Global\\%s", name);
    handle->size = size;
    
    // 创建文件映射
    handle->file_mapping = CreateFileMappingA(
        INVALID_HANDLE_VALUE,
        NULL,
        PAGE_READWRITE,
        0,
        (DWORD)size,
        handle->name
    );
    
    if (!handle->file_mapping) {
        free(handle);
        return NULL;
    }
    
    // 映射内存
    handle->mem_ptr = MapViewOfFile(
        handle->file_mapping,
        FILE_MAP_ALL_ACCESS,
        0, 0, size
    );
    
    if (!handle->mem_ptr) {
        CloseHandle(handle->file_mapping);
        free(handle);
        return NULL;
    }
    
    // 创建互斥锁
    char mutex_name[256];
    snprintf(mutex_name, sizeof(mutex_name), "Global\\%s_mutex", name);
    handle->mutex = CreateMutexA(NULL, FALSE, mutex_name);
    
    // 初始化共享内存
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        memset(handle->mem_ptr, 0, size);
        shm_buffer_t* buffer = (shm_buffer_t*)handle->mem_ptr;
        buffer->magic = 0x12345678;
        buffer->version = 1;
        buffer->buffer_size = size;
    }
    
    return handle;
}

shm_handle_t* shm_open(const char* name) {
    return shm_create(name, sizeof(shm_buffer_t));
}

void shm_close(shm_handle_t* handle) {
    if (!handle) return;
    
    if (handle->mem_ptr) {
        UnmapViewOfFile(handle->mem_ptr);
    }
    
    if (handle->file_mapping) {
        CloseHandle(handle->file_mapping);
    }
    
    if (handle->mutex) {
        CloseHandle(handle->mutex);
    }
    
    free(handle);
}

void shm_destroy(shm_handle_t* handle) {
    // Windows 会自动清理
    shm_close(handle);
}

bool shm_lock(shm_handle_t* handle, uint32_t timeout_ms) {
    if (!handle || !handle->mutex) return false;
    
    DWORD result = WaitForSingleObject(handle->mutex, 
                                      timeout_ms == 0 ? INFINITE : timeout_ms);
    return (result == WAIT_OBJECT_0);
}

void shm_unlock(shm_handle_t* handle) {
    if (handle && handle->mutex) {
        ReleaseMutex(handle->mutex);
    }
}

// POSIX (Linux) 实现
#else

shm_handle_t* shm_create(const char* name, size_t size) {
    shm_handle_t* handle = calloc(1, sizeof(shm_handle_t));
    if (!handle) return NULL;
    
    // 保存名称 (POSIX 需要 / 前缀)
    snprintf(handle->name, sizeof(handle->name), "/%s", name);
    handle->size = size;
    
    // 创建或打开共享内存
    handle->shm_fd = shm_open(handle->name, O_CREAT | O_RDWR, 0666);
    if (handle->shm_fd == -1) {
        free(handle);
        return NULL;
    }
    
    // 设置大小
    if (ftruncate(handle->shm_fd, size) == -1) {
        close(handle->shm_fd);
        shm_unlink(handle->name);
        free(handle);
        return NULL;
    }
    
    // 映射内存
    handle->mem_ptr = mmap(NULL, size, PROT_READ | PROT_WRITE,
                          MAP_SHARED, handle->shm_fd, 0);
    
    if (handle->mem_ptr == MAP_FAILED) {
        close(handle->shm_fd);
        shm_unlink(handle->name);
        free(handle);
        return NULL;
    }
    
    // 创建信号量
    char sem_name[256];
    snprintf(sem_name, sizeof(sem_name), "/%s_sem", name);
    handle->semaphore = sem_open(sem_name, O_CREAT, 0666, 1);
    
    if (handle->semaphore == SEM_FAILED) {
        munmap(handle->mem_ptr, size);
        close(handle->shm_fd);
        shm_unlink(handle->name);
        free(handle);
        return NULL;
    }
    
    // 初始化共享内存
    shm_buffer_t* buffer = (shm_buffer_t*)handle->mem_ptr;
    if (buffer->magic != 0x12345678) {
        memset(handle->mem_ptr, 0, size);
        buffer->magic = 0x12345678;
        buffer->version = 1;
        buffer->buffer_size = size;
    }
    
    return handle;
}

shm_handle_t* shm_open(const char* name) {
    return shm_create(name, sizeof(shm_buffer_t));
}

void shm_close(shm_handle_t* handle) {
    if (!handle) return;
    
    if (handle->mem_ptr && handle->mem_ptr != MAP_FAILED) {
        munmap(handle->mem_ptr, handle->size);
    }
    
    if (handle->shm_fd != -1) {
        close(handle->shm_fd);
    }
    
    if (handle->semaphore && handle->semaphore != SEM_FAILED) {
        sem_close(handle->semaphore);
    }
    
    free(handle);
}

void shm_destroy(shm_handle_t* handle) {
    if (!handle) return;
    
    // 删除共享内存
    shm_unlink(handle->name);
    
    // 删除信号量
    char sem_name[256];
    snprintf(sem_name, sizeof(sem_name), "%s_sem", handle->name);
    sem_unlink(sem_name);
    
    shm_close(handle);
}

bool shm_lock(shm_handle_t* handle, uint32_t timeout_ms) {
    if (!handle || !handle->semaphore) return false;
    
    if (timeout_ms == 0) {
        // 无限等待
        return (sem_wait(handle->semaphore) == 0);
    } else {
        // 带超时的等待
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += timeout_ms / 1000;
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        if (ts.tv_nsec >= 1000000000) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000;
        }
        return (sem_timedwait(handle->semaphore, &ts) == 0);
    }
}

void shm_unlock(shm_handle_t* handle) {
    if (handle && handle->semaphore) {
        sem_post(handle->semaphore);
    }
}

#endif // _WIN32
```

## 3. 生产者程序 (poc_producer.c)

```c
// poc_producer.c - POC 生产者
#include "simple_shm.h"
#include <time.h>

#ifdef _WIN32
    #include <windows.h>
    #define sleep_ms(x) Sleep(x)
#else
    #include <unistd.h>
    #define sleep_ms(x) usleep((x) * 1000)
#endif

int main() {
    printf("POC Producer Starting...\n");
    printf("Platform: %s\n", IS_WINDOWS ? "Windows" : "POSIX/Linux");
    
    // 创建共享内存
    shm_handle_t* shm = shm_create("poc_test", sizeof(shm_buffer_t));
    if (!shm) {
        fprintf(stderr, "Failed to create shared memory\n");
        return 1;
    }
    
    shm_buffer_t* buffer = (shm_buffer_t*)shm->mem_ptr;
    printf("Shared memory created at %p\n", buffer);
    printf("Magic: 0x%08X, Version: %d\n", buffer->magic, buffer->version);
    
    // 发送消息
    for (int i = 0; i < 10; i++) {
        // 获取锁
        if (!shm_lock(shm, 1000)) {
            fprintf(stderr, "Failed to acquire lock\n");
            continue;
        }
        
        // 写入数据
        snprintf(buffer->data, sizeof(buffer->data), 
                 "Message %d from producer at %ld", 
                 i, (long)time(NULL));
        buffer->counter++;
        
        printf("Sent: %s (counter=%d)\n", buffer->data, buffer->counter);
        
        // 释放锁
        shm_unlock(shm);
        
        // 延迟
        sleep_ms(1000);
    }
    
    printf("Producer finished. Keeping shared memory alive for 5 seconds...\n");
    sleep_ms(5000);
    
    // 清理
    shm_close(shm);
    printf("Producer exited.\n");
    
    return 0;
}
```

## 4. 消费者程序 (poc_consumer.c)

```c
// poc_consumer.c - POC 消费者
#include "simple_shm.h"

#ifdef _WIN32
    #include <windows.h>
    #define sleep_ms(x) Sleep(x)
#else
    #include <unistd.h>
    #define sleep_ms(x) usleep((x) * 1000)
#endif

int main() {
    printf("POC Consumer Starting...\n");
    printf("Platform: %s\n", IS_WINDOWS ? "Windows" : "POSIX/Linux");
    
    // 打开共享内存
    shm_handle_t* shm = shm_open("poc_test");
    if (!shm) {
        fprintf(stderr, "Failed to open shared memory\n");
        return 1;
    }
    
    shm_buffer_t* buffer = (shm_buffer_t*)shm->mem_ptr;
    printf("Connected to shared memory at %p\n", buffer);
    
    // 验证魔数
    if (buffer->magic != 0x12345678) {
        fprintf(stderr, "Invalid magic number: 0x%08X\n", buffer->magic);
        shm_close(shm);
        return 1;
    }
    
    printf("Magic: 0x%08X, Version: %d\n", buffer->magic, buffer->version);
    
    // 读取消息
    uint32_t last_counter = 0;
    for (int i = 0; i < 20; i++) {
        // 获取锁
        if (!shm_lock(shm, 100)) {
            // 短暂等待后重试
            continue;
        }
        
        // 检查新消息
        if (buffer->counter > last_counter) {
            printf("Received: %s (counter=%d)\n", 
                   buffer->data, buffer->counter);
            last_counter = buffer->counter;
        }
        
        // 释放锁
        shm_unlock(shm);
        
        // 延迟
        sleep_ms(500);
    }
    
    // 清理
    shm_close(shm);
    printf("Consumer exited.\n");
    
    return 0;
}
```

## 5. 构建脚本 (Makefile