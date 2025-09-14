
# 跨平台共享内存实现指南

## 1. 平台实现细节

### 1.1 Windows 实现 (spm_xp_windows.c)

```c
// spm_xp_windows.c - Windows 平台实现

#include "spm_xp_shm.h"
#include <windows.h>
#include <stdio.h>

// Windows 共享内存实现
struct spm_xp_shm_handle {
    HANDLE file_mapping;
    void* base_address;
    size_t size;
    char name[256];
    bool is_owner;
};

spm_xp_error_t spm_xp_shm_create(spm_xp_shm_handle_t** handle, 
                         const char* name, 
                         size_t size, 
                         bool create_new) {
    *handle = calloc(1, sizeof(struct spm_xp_shm_handle));
    if (!*handle) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    // 规范化名称
    char norm_name[256];
    snprintf(norm_name, sizeof(norm_name), "Global\\%s", name);
    strcpy((*handle)->name, norm_name);
    
    // 安全属性（允许所有用户访问）
    SECURITY_ATTRIBUTES sa;
    SECURITY_DESCRIPTOR sd;
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&sd, TRUE, NULL, FALSE);
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;
    
    // 创建或打开文件映射
    (*handle)->file_mapping = CreateFileMappingA(
        INVALID_HANDLE_VALUE,
        &sa,
        PAGE_READWRITE,
        (DWORD)(size >> 32),
        (DWORD)(size & 0xFFFFFFFF),
        norm_name
    );
    
    if (!(*handle)->file_mapping) {
        free(*handle);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    DWORD error = GetLastError();
    (*handle)->is_owner = (error != ERROR_ALREADY_EXISTS);
    
    if (create_new && error == ERROR_ALREADY_EXISTS) {
        CloseHandle((*handle)->file_mapping);
        free(*handle);
        return SPM_XP_ERROR_ALREADY_EXISTS;
    }
    
    // 映射视图
    (*handle)->base_address = MapViewOfFile(
        (*handle)->file_mapping,
        FILE_MAP_ALL_ACCESS,
        0, 0, size
    );
    
    if (!(*handle)->base_address) {
        CloseHandle((*handle)->file_mapping);
        free(*handle);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    (*handle)->size = size;
    
    // 如果是新创建的，初始化为零
    if ((*handle)->is_owner) {
        memset((*handle)->base_address, 0, size);
    }
    
    return SPM_XP_SUCCESS;
}

// Windows 互斥锁实现
struct spm_xp_mutex {
    HANDLE handle;
    char name[256];
    bool is_owner;
};

spm_xp_error_t spm_xp_mutex_create(spm_xp_mutex_t** mutex, 
                          const char* name, 
                          bool create_new) {
    *mutex = calloc(1, sizeof(struct spm_xp_mutex));
    if (!*mutex) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    char norm_name[256];
    snprintf(norm_name, sizeof(norm_name), "Global\\%s_mutex", name);
    strcpy((*mutex)->name, norm_name);
    
    (*mutex)->handle = CreateMutexA(NULL, FALSE, norm_name);
    if (!(*mutex)->handle) {
        free(*mutex);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    DWORD error = GetLastError();
    (*mutex)->is_owner = (error != ERROR_ALREADY_EXISTS);
    
    if (create_new && error == ERROR_ALREADY_EXISTS) {
        CloseHandle((*mutex)->handle);
        free(*mutex);
        return SPM_XP_ERROR_ALREADY_EXISTS;
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_mutex_lock(spm_xp_mutex_t* mutex, uint32_t timeout_ms) {
    DWORD wait_time = (timeout_ms == UINT32_MAX) ? INFINITE : timeout_ms;
    DWORD result = WaitForSingleObject(mutex->handle, wait_time);
    
    switch (result) {
        case WAIT_OBJECT_0:
            return SPM_XP_SUCCESS;
        case WAIT_TIMEOUT:
            return SPM_XP_ERROR_TIMEOUT;
        default:
            return SPM_XP_ERROR_PLATFORM;
    }
}
```

### 1.2 Linux/POSIX 实现 (spm_xp_posix.c)

```c
// spm_xp_posix.c - Linux/POSIX 平台实现

#include "spm_xp_shm.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <semaphore.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// POSIX 共享内存实现
struct spm_xp_shm_handle {
    int fd;
    void* base_address;
    size_t size;
    char name[256];
    bool is_owner;
};

spm_xp_error_t spm_xp_shm_create(spm_xp_shm_handle_t** handle, 
                         const char* name, 
                         size_t size, 
                         bool create_new) {
    *handle = calloc(1, sizeof(struct spm_xp_shm_handle));
    if (!*handle) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    // 规范化名称（POSIX 需要 / 前缀）
    char norm_name[256];
    snprintf(norm_name, sizeof(norm_name), "/%s", name);
    strcpy((*handle)->name, norm_name);
    
    // 打开标志
    int flags = O_RDWR;
    if (create_new) {
        flags |= O_CREAT | O_EXCL;
    } else {
        flags |= O_CREAT;
    }
    
    // 创建或打开共享内存
    (*handle)->fd = shm_open(norm_name, flags, 0666);
    if ((*handle)->fd == -1) {
        if (errno == EEXIST && create_new) {
            free(*handle);
            return SPM_XP_ERROR_ALREADY_EXISTS;
        }
        free(*handle);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    // 获取或设置大小
    struct stat st;
    if (fstat((*handle)->fd, &st) == 0 && st.st_size > 0) {
        (*handle)->size = st.st_size;
        (*handle)->is_owner = false;
    } else {
        // 新创建的，设置大小
        if (ftruncate((*handle)->fd, size) == -1) {
            close((*handle)->fd);
            shm_unlink(norm_name);
            free(*handle);
            return SPM_XP_ERROR_PLATFORM;
        }
        (*handle)->size = size;
        (*handle)->is_owner = true;
    }
    
    // 映射内存
    (*handle)->base_address = mmap(NULL, (*handle)->size,
                                   PROT_READ | PROT_WRITE,
                                   MAP_SHARED, (*handle)->fd, 0);
    
    if ((*handle)->base_address == MAP_FAILED) {
        close((*handle)->fd);
        if ((*handle)->is_owner) {
            shm_unlink(norm_name);
        }
        free(*handle);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    // 如果是新创建的，初始化为零
    if ((*handle)->is_owner) {
        memset((*handle)->base_address, 0, (*handle)->size);
    }
    
    return SPM_XP_SUCCESS;
}

// POSIX 互斥锁实现（使用共享内存中的 pthread_mutex）
struct spm_xp_mutex {
    pthread_mutex_t* mutex;
    int shm_fd;
    char name[256];
    bool is_owner;
};

spm_xp_error_t spm_xp_mutex_create(spm_xp_mutex_t** mutex, 
                          const char* name, 
                          bool create_new) {
    *mutex = calloc(1, sizeof(struct spm_xp_mutex));
    if (!*mutex) {
        return SPM_XP_ERROR_OUT_OF_MEMORY;
    }
    
    char norm_name[256];
    snprintf(norm_name, sizeof(norm_name), "/%s_mutex", name);
    strcpy((*mutex)->name, norm_name);
    
    // 创建共享内存段用于互斥锁
    int flags = O_RDWR | O_CREAT;
    if (create_new) flags |= O_EXCL;
    
    (*mutex)->shm_fd = shm_open(norm_name, flags, 0666);
    if ((*mutex)->shm_fd == -1) {
        if (errno == EEXIST && create_new) {
            free(*mutex);
            return SPM_XP_ERROR_ALREADY_EXISTS;
        }
        free(*mutex);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    // 设置大小
    if (ftruncate((*mutex)->shm_fd, sizeof(pthread_mutex_t)) == -1) {
        close((*mutex)->shm_fd);
        shm_unlink(norm_name);
        free(*mutex);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    // 映射互斥锁
    (*mutex)->mutex = mmap(NULL, sizeof(pthread_mutex_t),
                          PROT_READ | PROT_WRITE,
                          MAP_SHARED, (*mutex)->shm_fd, 0);
    
    if ((*mutex)->mutex == MAP_FAILED) {
        close((*mutex)->shm_fd);
        shm_unlink(norm_name);
        free(*mutex);
        return SPM_XP_ERROR_PLATFORM;
    }
    
    // 初始化互斥锁属性（进程间共享）
    struct stat st;
    if (fstat((*mutex)->shm_fd, &st) == 0 && st.st_nlink == 1) {
        // 我们是第一个
        pthread_mutexattr_t attr;
        pthread_mutexattr_init(&attr);
        pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
        pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
        pthread_mutex_init((*mutex)->mutex, &attr);
        pthread_mutexattr_destroy(&attr);
        (*mutex)->is_owner = true;
    }
    
    return SPM_XP_SUCCESS;
}

spm_xp_error_t spm_xp_mutex_lock(spm_xp_mutex_t* mutex, uint32_t timeout_ms) {
    if (timeout_ms == 0) {
        // 非阻塞
        int ret = pthread_mutex_trylock(mutex->mutex);
        if (ret == 0) return SPM_XP_SUCCESS;
        if (ret == EBUSY) return SPM_XP_ERROR_TIMEOUT;
        return SPM_XP_ERROR_PLATFORM;
    } else if (timeout_ms == UINT32_MAX) {
        // 无限等待
        int ret = pthread_mutex_lock(mutex->mutex);
        if (ret == 0) return SPM_XP_SUCCESS;
        if (ret == EOWNERDEAD) {
            // 前一个持有者崩溃了
            pthread_mutex_consistent(mutex->mutex);
            return SPM_XP_SUCCESS;
        }
        return SPM_XP_ERROR_PLATFORM;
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
        
        int ret = pthread_mutex_timedlock(mutex->mutex, &ts);
        if (ret == 0) return SPM_XP_SUCCESS;
        if (ret == ETIMEDOUT) return SPM_XP_ERROR_TIMEOUT;
        if (ret == EOWNERDEAD) {
            pthread_mutex_consistent(mutex->mutex);
            return SPM_XP_SUCCESS;
        }
        return SPM_XP_ERROR_PLATFORM;
    }
}
```

## 2. 统一的使用示例

### 2.1 跨平台生产者 (producer.c)

```c
// producer.c - 跨平台生产者

#include "spm_xp_shm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#ifdef _WIN32
    #include <windows.h>
    #define sleep_ms(ms) Sleep(ms)
#else
    #include <unistd.h>
    #define sleep_ms(ms) usleep((ms) * 1000)
#endif

static volatile int running = 1;

void signal_handler(int sig) {
    printf("\nReceived signal %d, shutting down...\n", sig);
    running = 0;
}

int main(int argc, char* argv[]) {
    // 设置信号处理
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    // 平台信息
    const char* platform = 
        #ifdef SPM_XP_WINDOWS
            #ifdef SPM_XP_MINGW
                "MinGW"
            #elif defined(SPM_XP_CYGWIN)
                "Cygwin"
            #else
                "Windows"
            #endif
        #elif defined(SPM_XP_LINUX)
            "Linux"
        #elif defined(SPM_XP_MACOS)
            "macOS"
        #else
            "Unknown"
        #endif;
    
    printf("Producer starting on %s...\n", platform);
    
    // 创建共享内存管理器
    spm_xp_shm_manager_t* manager;
    spm_xp_error_t err = spm_xp_shm_manager_create(&manager, "test_channel",
                                           1024 * 1024, 0);
    if (err != SPM_XP_SUCCESS) {
        fprintf(stderr, "Failed to create shared memory: %s\n",
                spm_xp_error_string(err));
        return 1;
    }
    
    printf("Shared memory created. Sending messages...\n");
    
    // 发送消息
    char message[256];
    uint64_t sequence = 0;
    
    while (running