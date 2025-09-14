
# 跨平台共享内存架构设计

## 1. 概述

本方案设计一个跨平台的共享内存系统，支持：
- **Windows**: MinGW, Cygwin, MSVC
- **Linux**: GCC, Clang
- **macOS**: Clang (可选支持)

## 2. 架构层次

```mermaid
graph TB
    subgraph "应用层"
        APP[应用程序]
    end
    
    subgraph "抽象层"
        API[统一 API 接口]
        SYNC[同步原语抽象]
        MEM[内存映射抽象]
    end
    
    subgraph "平台适配层"
        WIN[Windows 适配器]
        POSIX[POSIX 适配器]
    end
    
    subgraph "系统层"
        WINAPI[Windows API<br/>CreateFileMapping]
        POSIXAPI[POSIX API<br/>shm_open/mmap]
    end
    
    APP --> API
    API --> SYNC
    API --> MEM
    SYNC --> WIN
    SYNC --> POSIX
    MEM --> WIN
    MEM --> POSIX
    WIN --> WINAPI
    POSIX --> POSIXAPI
```

## 3. 跨平台 API 设计

### 3.1 核心接口

```c
// spm_xp_shm.h - 跨平台共享内存接口

#ifndef XPLATFORM_SHM_H
#define XPLATFORM_SHM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// 平台检测
#ifdef _WIN32
    #define SPM_XP_WINDOWS 1
    #ifdef __CYGWIN__
        #define SPM_XP_CYGWIN 1
    #endif
    #ifdef __MINGW32__
        #define SPM_XP_MINGW 1
    #endif
#elif defined(__linux__)
    #define SPM_XP_LINUX 1
#elif defined(__APPLE__)
    #define SPM_XP_MACOS 1
#else
    #error "Unsupported platform"
#endif

// 错误码
typedef enum {
    SPM_XP_SUCCESS = 0,
    SPM_XP_ERROR_INVALID_PARAM = -1,
    SPM_XP_ERROR_NOT_FOUND = -2,
    SPM_XP_ERROR_ACCESS_DENIED = -3,
    SPM_XP_ERROR_OUT_OF_MEMORY = -4,
    SPM_XP_ERROR_TIMEOUT = -5,
    SPM_XP_ERROR_ALREADY_EXISTS = -6,
    SPM_XP_ERROR_PLATFORM = -7
} spm_xp_error_t;

// 共享内存句柄（不透明指针）
typedef struct spm_xp_shm_handle spm_xp_shm_handle_t;

// 同步对象句柄
typedef struct spm_xp_mutex spm_xp_mutex_t;
typedef struct spm_xp_semaphore spm_xp_semaphore_t;
typedef struct spm_xp_condition spm_xp_condition_t;

// 共享内存操作
spm_xp_error_t spm_xp_shm_create(
    spm_xp_shm_handle_t** handle,
    const char* name,
    size_t size,
    bool create_new
);

spm_xp_error_t spm_xp_shm_open(
    spm_xp_shm_handle_t** handle,
    const char* name
);

void* spm_xp_shm_get_address(spm_xp_shm_handle_t* handle);
size_t spm_xp_shm_get_size(spm_xp_shm_handle_t* handle);

void spm_xp_shm_close(spm_xp_shm_handle_t* handle);
void spm_xp_shm_unlink(const char* name);

// 互斥锁操作
spm_xp_error_t spm_xp_mutex_create(
    spm_xp_mutex_t** mutex,
    const char* name,
    bool create_new
);

spm_xp_error_t spm_xp_mutex_lock(spm_xp_mutex_t* mutex, uint32_t timeout_ms);
spm_xp_error_t spm_xp_mutex_unlock(spm_xp_mutex_t* mutex);
void spm_xp_mutex_destroy(spm_xp_mutex_t* mutex);

// 信号量操作
spm_xp_error_t spm_xp_semaphore_create(
    spm_xp_semaphore_t** sem,
    const char* name,
    uint32_t initial_count,
    bool create_new
);

spm_xp_error_t spm_xp_semaphore_wait(spm_xp_semaphore_t* sem, uint32_t timeout_ms);
spm_xp_error_t spm_xp_semaphore_post(spm_xp_semaphore_t* sem);
void spm_xp_semaphore_destroy(spm_xp_semaphore_t* sem);

// 条件变量操作
spm_xp_error_t spm_xp_condition_create(
    spm_xp_condition_t** cond,
    const char* name,
    bool create_new
);

spm_xp_error_t spm_xp_condition_wait(
    spm_xp_condition_t* cond,
    spm_xp_mutex_t* mutex,
    uint32_t timeout_ms
);

spm_xp_error_t spm_xp_condition_signal(spm_xp_condition_t* cond);
spm_xp_error_t spm_xp_condition_broadcast(spm_xp_condition_t* cond);
void spm_xp_condition_destroy(spm_xp_condition_t* cond);

// 工具函数
const char* spm_xp_error_string(spm_xp_error_t error);
uint64_t spm_xp_get_timestamp_us(void);

#endif // XPLATFORM_SHM_H
```

### 3.2 平台实现策略

```c
// 平台特定实现结构

#ifdef SPM_XP_WINDOWS
// Windows 实现
struct spm_xp_shm_handle {
    HANDLE file_mapping;
    void* base_address;
    size_t size;
    char name[256];
};

struct spm_xp_mutex {
    HANDLE handle;
    char name[256];
};

struct spm_xp_semaphore {
    HANDLE handle;
    char name[256];
};

struct spm_xp_condition {
    HANDLE event;
    CRITICAL_SECTION cs;
    uint32_t waiters;
    char name[256];
};

#elif defined(SPM_XP_LINUX)
// Linux/POSIX 实现
struct spm_xp_shm_handle {
    int fd;
    void* base_address;
    size_t size;
    char name[256];
};

struct spm_xp_mutex {
    pthread_mutex_t* mutex;
    bool is_owner;
    char name[256];
};

struct spm_xp_semaphore {
    sem_t* sem;
    bool is_owner;
    char name[256];
};

struct spm_xp_condition {
    pthread_cond_t* cond;
    pthread_mutex_t* mutex;
    char name[256];
};
#endif
```

## 4. 高级共享内存管理器

```c
// spm_xp_shm_manager.h - 高级共享内存管理

typedef struct {
    // 基本信息
    uint32_t magic;           // 0x58504D43 ('XPMC')
    uint32_t version;
    uint32_t flags;
    uint32_t header_size;
    
    // 内存池信息
    uint64_t total_size;
    uint64_t used_size;
    uint32_t block_size;
    uint32_t block_count;
    
    // 环形缓冲区
    volatile uint64_t write_pos;
    volatile uint64_t read_pos;
    volatile uint64_t item_count;
    
    // 进程信息
    uint32_t max_clients;
    volatile uint32_t active_clients;
    volatile uint64_t client_positions[32];
    
    // 统计
    volatile uint64_t total_writes;
    volatile uint64_t total_reads;
    volatile uint32_t overflow_count;
    
    // 时间戳
    uint64_t created_time;
    uint64_t last_write_time;
    uint64_t last_read_time;
} spm_xp_shm_header_t;

// 消息格式
typedef struct {
    uint32_t type;
    uint32_t size;
    uint64_t timestamp;
    uint64_t sequence;
    uint8_t data[];
} spm_xp_message_t;

// 高级管理器
typedef struct spm_xp_shm_manager spm_xp_shm_manager_t;

// 创建管理器
spm_xp_error_t spm_xp_shm_manager_create(
    spm_xp_shm_manager_t** manager,
    const char* name,
    size_t size,
    uint32_t flags
);

// 发送消息
spm_xp_error_t spm_xp_shm_manager_send(
    spm_xp_shm_manager_t* manager,
    uint32_t type,
    const void* data,
    size_t size,
    uint32_t timeout_ms
);

// 接收消息
spm_xp_error_t spm_xp_shm_manager_receive(
    spm_xp_shm_manager_t* manager,
    spm_xp_message_t** message,
    uint32_t timeout_ms
);

// 释放消息
void spm_xp_shm_manager_release_message(
    spm_xp_shm_manager_t* manager,
    spm_xp_message_t* message
);
```

## 5. 平台特定优化

### 5.1 Windows 优化

```c
// Windows 特定优化
#ifdef SPM_XP_WINDOWS

// 使用原生 Windows 原子操作
#define SPM_XP_ATOMIC_INCREMENT(ptr) InterlockedIncrement((LONG volatile*)(ptr))
#define SPM_XP_ATOMIC_DECREMENT(ptr) InterlockedDecrement((LONG volatile*)(ptr))
#define SPM_XP_ATOMIC_COMPARE_EXCHANGE(ptr, expected, desired) \
    InterlockedCompareExchange((LONG volatile*)(ptr), (desired), (expected))

// 大页面支持
#define SPM_XP_USE_LARGE_PAGES 1
#define SPM_XP_LARGE_PAGE_SIZE (2 * 1024 * 1024)  // 2MB

// NUMA 支持
#ifdef SPM_XP_ENABLE_NUMA
typedef struct {
    DWORD node_count;
    DWORD preferred_node;
    GROUP_AFFINITY affinity;
} spm_xp_numa_config_t;
#endif

#endif // SPM_XP_WINDOWS
```

### 5.2 Linux 优化

```c
// Linux 特定优化
#ifdef SPM_XP_LINUX

// 使用 GCC 内建原子操作
#define SPM_XP_ATOMIC_INCREMENT(ptr) __sync_add_and_fetch((ptr), 1)
#define SPM_XP_ATOMIC_DECREMENT(ptr) __sync_sub_and_fetch((ptr), 1)
#define SPM_XP_ATOMIC_COMPARE_EXCHANGE(ptr, expected, desired) \
    __sync_val_compare_and_swap((ptr), (expected), (desired))

// 巨页支持
#define SPM_XP_USE_HUGE_PAGES 1
#define SPM_XP_HUGE_PAGE_SIZE (2 * 1024 * 1024)  // 2MB

// 使用 eventfd 进行高效通知
#include <sys/eventfd.h>
#define SPM_XP_USE_EVENTFD 1

// CPU 亲和性
#include <sched.h>
typedef struct {
    cpu_set_t cpu_mask;
    int numa_node;
} spm_xp_affinity_config_t;

#endif // SPM_XP_LINUX
```

## 6. 名称空间管理

### 6.1 跨平台命名规范

```c
// 名称转换函数
static const char* spm_xp_normalize_name(const char* name, char* buffer, size_t size) {
    #ifdef SPM_XP_WINDOWS
        // Windows: 使用 Global\ 前缀
        if (strncmp(name, "Global\\", 7) != 0) {
            snprintf(buffer, size, "Global\\%s", name);
        } else {
            strncpy(buffer, name, size);
        }
    #elif defined(SPM_XP_LINUX)
        // Linux: 使用 / 前缀
        if (name[0] != '/') {
            snprintf(buffer, size, "/%s", name);
        } else {
            strncpy(buffer, name, size);
        }
    #endif
    return buffer;
}
```

### 6.2 路径处理

```c
// Cygwin 路径转换
#ifdef SPM_XP_CYGWIN
#include <sys/cygwin.h>

static char* cygwin_to_win_path(const char* path) {
    static char win_path[MAX_PATH];
    cygwin_conv_path(CCP_POSIX_TO_WIN_A, path, win_path, MAX_PATH);
    return win_path;
}

static char* win_to_cygwin_path(const char* path) {
    static char cyg_path[PATH_MAX];
    cygwin_conv_path(CCP_WIN_A_TO_POSIX, path, cyg_path, PATH_MAX);
    return cyg_path;
}
#endif
```

## 7. 构建系统 (CMake)

```cmake
# CMakeLists.txt
cmake_minimum_required(VERSION 3.10)
project(XPlatformSHM VERSION 1.0.0 LANGUAGES C CXX)

# 设置 C 标准
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# 检测平台
if(WIN32)
    add_definitions(-DSPM_XP_WINDOWS)
    if(CYGWIN)
        add_definitions(-DSPM_XP_CYGWIN)
    elseif(MINGW)
        add_definitions(-DSPM_XP_MINGW)
    endif()
elseif(UNIX AND NOT APPLE)
    add_definitions(-DSPM_XP_LINUX)
elseif(APPLE)
    add_definitions(-DSPM_XP_MACOS)
endif()

# 源文件
set(SOURCES
    src/spm_xp_shm.c
    src/spm_xp_mutex.c
    src/spm_xp_semaphore.c
    src/spm_xp_condition.c
    src/spm_xp_shm_manager.c
)

# 平台特定源文件
if(WIN32)
    list(APPEND SOURCES 
        src/platform/windows/spm_xp_windows.c
    )
else()
    list(APPEND SOURCES
        src/platform/posix/spm_xp_posix.c
    )
endif()

# 创建库
add_library(spm_xp_shm STATIC ${SOURCES})
add_library(spm_xp_shm_shared SHARED ${SOURCES})

# 包含目录
target_include_directories(spm_xp_shm PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 链接库
if(WIN32)
    target_link_libraries(spm_xp_shm PUBLIC kernel32)
else()
    target_link_libraries(spm_xp_shm PUBLIC pthread rt)
endif()

# 示例程序
add_executable(producer examples/producer.c