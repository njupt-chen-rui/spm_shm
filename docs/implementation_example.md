
# 共享内存实现示例

## 1. 核心头文件 (shm_ipc.h)

```c
#ifndef SHM_IPC_H
#define SHM_IPC_H

#include <windows.h>
#include <stdint.h>
#include <stdbool.h>

// 配置常量
#define SHM_MAGIC 0x53484D43  // 'SHMC'
#define SHM_VERSION 1
#define MAX_CONSUMERS 16
#define DEFAULT_BUFFER_SIZE (1024 * 1024)  // 1MB
#define MAX_MESSAGE_SIZE 4096

// 共享内存名称
#define SHM_NAME_PREFIX "Global\\ShmIpc_"
#define MUTEX_NAME_PREFIX "Global\\ShmIpcMutex_"
#define DATA_EVENT_PREFIX "Global\\ShmIpcData_"
#define SPACE_EVENT_PREFIX "Global\\ShmIpcSpace_"

// 错误码
typedef enum {
    SHM_SUCCESS = 0,
    SHM_ERROR_INVALID_PARAM = -1,
    SHM_ERROR_ALREADY_EXISTS = -2,
    SHM_ERROR_NOT_FOUND = -3,
    SHM_ERROR_ACCESS_DENIED = -4,
    SHM_ERROR_OUT_OF_MEMORY = -5,
    SHM_ERROR_TIMEOUT = -6,
    SHM_ERROR_BUFFER_FULL = -7,
    SHM_ERROR_NO_DATA = -8,
    SHM_ERROR_VERSION_MISMATCH = -9,
    SHM_ERROR_CORRUPTED = -10
} ShmError;

// 共享内存头部结构
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t buffer_size;
    uint32_t max_message_size;
    
    // 环形缓冲区管理
    volatile uint32_t write_pos;
    volatile uint32_t read_pos;
    volatile uint32_t data_size;
    
    // 消费者管理
    uint32_t max_consumers;
    volatile uint32_t consumer_count;
    volatile uint32_t consumer_positions[MAX_CONSUMERS];
    volatile uint32_t consumer_ids[MAX_CONSUMERS];
    
    // 统计信息
    volatile uint64_t messages_written;
    volatile uint64_t messages_read;
    volatile uint32_t overflow_count;
    
    // 预留字段
    uint32_t reserved[16];
} ShmHeader;

// 消息结构
typedef struct {
    uint32_t size;
    uint32_t sequence;
    uint64_t timestamp;
    uint8_t data[];
} ShmMessage;

// 共享内存句柄
typedef struct {
    HANDLE file_mapping;
    HANDLE mutex;
    HANDLE data_event;
    HANDLE space_event;
    void* base_address;
    ShmHeader* header;
    uint8_t* buffer;
    uint32_t consumer_id;
    bool is_producer;
    char name[256];
} ShmHandle;

// API 函数声明
#ifdef __cplusplus
extern "C" {
#endif

// 创建共享内存（生产者调用）
ShmError shm_create(
    ShmHandle** handle,
    const char* name,
    uint32_t buffer_size,
    uint32_t max_message_size
);

// 打开共享内存（消费者调用）
ShmError shm_open(
    ShmHandle** handle,
    const char* name,
    bool is_producer
);

// 写入消息（生产者）
ShmError shm_write(
    ShmHandle* handle,
    const void* data,
    uint32_t size,
    uint32_t timeout_ms
);

// 读取消息（消费者）
ShmError shm_read(
    ShmHandle* handle,
    void* buffer,
    uint32_t* size,
    uint32_t timeout_ms
);

// 查看消息（不移除）
ShmError shm_peek(
    ShmHandle* handle,
    void* buffer,
    uint32_t* size
);

// 获取状态信息
ShmError shm_get_stats(
    ShmHandle* handle,
    uint64_t* messages_written,
    uint64_t* messages_read,
    uint32_t* buffer_usage
);

// 关闭共享内存
void shm_close(ShmHandle* handle);

// 销毁共享内存（最后一个进程调用）
void shm_destroy(ShmHandle* handle);

// 错误信息
const char* shm_error_string(ShmError error);

#ifdef __cplusplus
}
#endif

#endif // SHM_IPC_H
```

## 2. 生产者示例 (producer.c)

```c
#include "shm_ipc.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

// 兼容性处理
#ifdef __MINGW32__
    #define PLATFORM "MinGW"
#elif defined(__CYGWIN__)
    #define PLATFORM "Cygwin"
#else
    #define PLATFORM "Unknown"
#endif

int main(int argc, char* argv[]) {
    printf("Producer (%s) starting...\n", PLATFORM);
    
    ShmHandle* shm = NULL;
    ShmError err;
    
    // 创建或打开共享内存
    err = shm_create(&shm, "test_channel", 
                     DEFAULT_BUFFER_SIZE, MAX_MESSAGE_SIZE);
    if (err == SHM_ERROR_ALREADY_EXISTS) {
        printf("Shared memory exists, opening as producer...\n");
        err = shm_open(&shm, "test_channel", true);
    }
    
    if (err != SHM_SUCCESS) {
        fprintf(stderr, "Failed to create/open shared memory: %s\n",
                shm_error_string(err));
        return 1;
    }
    
    printf("Shared memory ready. Writing messages...\n");
    
    // 发送消息
    char message[256];
    for (int i = 0; i < 100; i++) {
        snprintf(message, sizeof(message), 
                 "[%s] Message %d at %ld", 
                 PLATFORM, i, time(NULL));
        
        err = shm_write(shm, message, strlen(message) + 1, 1000);
        if (err == SHM_SUCCESS) {
            printf("Sent: %s\n", message);
        } else if (err == SHM_ERROR_BUFFER_FULL) {
            printf("Buffer full, waiting...\n");
            Sleep(100);
            i--; // 重试
        } else {
            fprintf(stderr, "Write failed: %s\n", 
                    shm_error_string(err));
        }
        
        Sleep(100); // 100ms 间隔
    }
    
    // 获取统计信息
    uint64_t written, read;
    uint32_t usage;
    shm_get_stats(shm, &written, &read, &usage);
    printf("\nStatistics:\n");
    printf("  Messages written: %llu\n", written);
    printf("  Messages read: %llu\n", read);
    printf("  Buffer usage: %u%%\n", usage);
    
    // 清理
    shm_close(shm);
    printf("Producer finished.\n");
    
    return 0;
}
```

## 3. 消费者示例 (consumer.c)

```c
#include "shm_ipc.h"
#include <stdio.h>
#include <signal.h>
#include <stdbool.h>

#ifdef __MINGW32__
    #define PLATFORM "MinGW"
#elif defined(__CYGWIN__)
    #define PLATFORM "Cygwin"
#else
    #define PLATFORM "Unknown"
#endif

static volatile bool running = true;

void signal_handler(int sig) {
    printf("\nReceived signal %d, shutting down...\n", sig);
    running = false;
}

int main(int argc, char* argv[]) {
    printf("Consumer (%s) starting...\n", PLATFORM);
    
    // 设置信号处理
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    ShmHandle* shm = NULL;
    ShmError err;
    
    // 打开共享内存
    err = shm_open(&shm, "test_channel", false);
    if (err != SHM_SUCCESS) {
        fprintf(stderr, "Failed to open shared memory: %s\n",
                shm_error_string(err));
        return 1;
    }
    
    printf("Connected to shared memory. Consumer ID: %u\n", 
           shm->consumer_id);
    printf("Waiting for messages...\n\n");
    
    // 接收消息
    char buffer[MAX_MESSAGE_SIZE];
    uint32_t size;
    int received = 0;
    
    while (running) {
        size = sizeof(buffer);
        err = shm_read(shm, buffer, &size, 100); // 100ms 超时
        
        if (err == SHM_SUCCESS) {
            printf("[Consumer %u on %s] Received: %s\n", 
                   shm->consumer_id, PLATFORM, buffer);
            received++;
        } else if (err == SHM_ERROR_TIMEOUT) {
            // 超时正常，继续等待
            continue;
        } else if (err == SHM_ERROR_NO_DATA) {
            // 没有新数据
            Sleep(10);
        } else {
            fprintf(stderr, "Read error: %s\n", 
                    shm_error_string(err));
            break;
        }
    }
    
    printf("\nTotal messages received: %d\n", received);
    
    // 清理
    shm_close(shm);
    printf("Consumer finished.\n");
    
    return 0;
}
```

## 4. Makefile 示例

```makefile
# 通用编译选项
CFLAGS = -Wall -O2 -std=c99
LDFLAGS = -lkernel32

# 检测编译环境
ifdef MINGW
    CC = gcc
    PLATFORM = -D__MINGW32__
    EXE = .exe
else ifdef CYGWIN
    CC = gcc
    PLATFORM = -D__CYGWIN__ -mwin32
    EXE = .exe
else
    CC = gcc
    EXE = .exe
endif

# 目标文件
TARGETS = producer$(EXE) consumer$(EXE) monitor$(EXE)
OBJS = shm_ipc.o

# 默认目标
all: $(TARGETS)

# 编译共享内存库
shm_ipc.o: shm_ipc.c shm_ipc.h
	$(CC) $(CFLAGS) $(PLATFORM) -c shm_ipc.c -o shm_ipc.o

# 编译生产者
producer$(EXE): producer.c shm_ipc.o
	$(CC) $(CFLAGS) $(PLATFORM) producer.c shm_ipc.o -o producer$(EXE) $(LDFLAGS)

# 编译消费者
consumer$(EXE): consumer.c shm_ipc.o
	$(CC) $(CFLAGS) $(PLATFORM) consumer.c shm_ipc.o -o consumer$(EXE) $(LDFLAGS)

# 编译监控程序
monitor$(EXE): monitor.c shm_ipc.o
	$(CC) $(CFLAGS) $(PLATFORM) monitor.c shm_ipc.o -o monitor$(EXE) $(LDFLAGS)

# MinGW 编译
mingw: clean
	$(MAKE) MINGW=1 all

# Cygwin 编译
cygwin: clean
	$(MAKE) CYGWIN=1 all

# 清理
clean:
	rm -f $(TARGETS) $(OBJS)

# 测试
test: all
	@echo "Starting producer..."
	./producer$(EXE) &
	@sleep 1
	@echo "Starting consumers..."
	./consumer$(EXE) &
	./consumer$(EXE) &
	@sleep 5
	@echo "Monitoring..."
	./monitor$(EXE)

.PHONY: all clean mingw cygwin test
```

## 5. 编译和运行指南

### 5.1 MinGW 环境编译

```bash
# 使用 MinGW 编译
make mingw

# 或者直接编译
gcc -Wall -O2 -std=c99 -D__MINGW32__ -c shm_ipc.c
gcc -Wall -O2 -std=c99 -D__MINGW32__ producer.c shm_ipc.o -o producer.exe -lkernel32
gcc -Wall -O2 -std=c99 -D__MINGW32__ consumer.c shm_ipc.o -o consumer.exe -lkernel32
```

### 5.2 Cygwin 环境编译

```bash
# 使用 Cygwin 编译
make cygwin

# 或者直接编译（注意 -mwin32 选项）
gcc -Wall -O2 -std=c99 -D__CYGWIN__ -mwin32 -c shm_ipc.c
gcc -Wall -O2 -std=c99 -D__CYGWIN__ -mwin32 producer.c shm_ipc.o -o producer.exe -lkernel32
gcc -Wall -O2 -std=c99 -D__CYGWIN__ -mwin32 consumer.c shm_ipc.o -o consumer.exe -lkernel32
```

### 5.3 互操作性测试

```bash
# 场景 1: MinGW 生产者 + Cygwin 消费者
# 终端 1 (MinGW)
./producer_mingw.exe

# 终端 2 (Cygwin)
./consumer_cygwin.exe

# 场景 2: Cygwin 生产者 + MinGW 消费者
# 终端 1 (Cygwin)
./producer_cygwin.exe

# 终端 2 (MinGW)
./consumer_mingw.exe

# 场景 3: 混合多消费者
# 终端 1 (MinGW)
./producer_mingw.exe

# 终端 2 (MinGW)
./consumer_mingw.exe

# 终端 3 (Cygwin)
./consumer_cygwin.exe
```

## 6. 关键实现细节

### 6.1 环形缓冲区管理

```c
// 写入数据到环形缓冲区
static int write_to_ring_buffer(ShmHandle* handle, 
                                const void* data, 
                                uint32_t size) {
    ShmHeader* header = handle->header;
    uint8_t* buffer = handle->buffer;
    
    // 计算可用