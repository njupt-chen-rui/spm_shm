
# POC 构建和测试指南

## 1. 构建脚本

### Makefile (跨平台)

```makefile
# Makefile - 跨平台构建脚本

# 检测操作系统
UNAME_S := $(shell uname -s 2>/dev/null || echo Windows)

# 编译器和标志
CC = gcc
CFLAGS = -Wall -O2 -std=c99

# 平台特定设置
ifeq ($(UNAME_S),Linux)
    PLATFORM = LINUX
    LIBS = -lrt -lpthread
    EXE_EXT =
else ifeq ($(UNAME_S),Darwin)
    PLATFORM = MACOS
    LIBS = -lpthread
    EXE_EXT =
else
    # Windows (MinGW/Cygwin)
    PLATFORM = WINDOWS
    LIBS = -lkernel32
    EXE_EXT = .exe
    
    # 检测是否是 Cygwin
    ifdef CYGWIN
        CFLAGS += -D__CYGWIN__ -mwin32
    endif
endif

# 目标文件
TARGETS = poc_producer$(EXE_EXT) poc_consumer$(EXE_EXT) poc_test$(EXE_EXT)
OBJS = simple_shm.o

# 默认目标
all: $(TARGETS)
	@echo "Build complete for $(PLATFORM)"

# 编译共享内存库
simple_shm.o: simple_shm.c simple_shm.h
	$(CC) $(CFLAGS) -c simple_shm.c -o simple_shm.o

# 编译生产者
poc_producer$(EXE_EXT): poc_producer.c simple_shm.o
	$(CC) $(CFLAGS) poc_producer.c simple_shm.o -o poc_producer$(EXE_EXT) $(LIBS)

# 编译消费者
poc_consumer$(EXE_EXT): poc_consumer.c simple_shm.o
	$(CC) $(CFLAGS) poc_consumer.c simple_shm.o -o poc_consumer$(EXE_EXT) $(LIBS)

# 编译测试程序
poc_test$(EXE_EXT): poc_test.c simple_shm.o
	$(CC) $(CFLAGS) poc_test.c simple_shm.o -o poc_test$(EXE_EXT) $(LIBS)

# 清理
clean:
	rm -f $(TARGETS) $(OBJS)

# 运行测试
test: all
	@echo "Starting POC test..."
	./poc_test$(EXE_EXT)

# 运行互操作测试
interop: all
	@echo "Starting interoperability test..."
	@echo "Starting producer in background..."
	./poc_producer$(EXE_EXT) &
	@sleep 1
	@echo "Starting consumer..."
	./poc_consumer$(EXE_EXT)

.PHONY: all clean test interop
```

### CMakeLists.txt (CMake 构建)

```cmake
# CMakeLists.txt - CMake 构建配置
cmake_minimum_required(VERSION 3.10)
project(SharedMemoryPOC VERSION 1.0.0 LANGUAGES C)

# 设置 C 标准
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# 检测平台
if(WIN32)
    add_definitions(-D_WIN32)
    set(PLATFORM_LIBS kernel32)
elseif(UNIX AND NOT APPLE)
    add_definitions(-D__linux__)
    set(PLATFORM_LIBS rt pthread)
elseif(APPLE)
    add_definitions(-D__APPLE__)
    set(PLATFORM_LIBS pthread)
endif()

# 源文件
set(LIB_SOURCES
    simple_shm.c
    simple_shm.h
)

# 创建静态库
add_library(simple_shm_static STATIC ${LIB_SOURCES})
target_link_libraries(simple_shm_static ${PLATFORM_LIBS})

# 创建可执行文件
add_executable(poc_producer poc_producer.c)
target_link_libraries(poc_producer simple_shm_static)

add_executable(poc_consumer poc_consumer.c)
target_link_libraries(poc_consumer simple_shm_static)

add_executable(poc_test poc_test.c)
target_link_libraries(poc_test simple_shm_static)

# 安装规则
install(TARGETS poc_producer poc_consumer poc_test
        RUNTIME DESTINATION bin)

install(FILES simple_shm.h
        DESTINATION include)

# 测试
enable_testing()
add_test(NAME BasicTest COMMAND poc_test)
add_test(NAME InteropTest 
         COMMAND ${CMAKE_COMMAND} -E env 
         $<TARGET_FILE:poc_producer> & 
         $<TARGET_FILE:poc_consumer>)
```

## 2. 测试程序 (poc_test.c)

```c
// poc_test.c - POC 自动化测试
#include "simple_shm.h"
#include <assert.h>
#include <string.h>

#ifdef _WIN32
    #include <windows.h>
    #define sleep_ms(x) Sleep(x)
    #define fork() -1  // Windows 不支持 fork
#else
    #include <unistd.h>
    #include <sys/wait.h>
    #define sleep_ms(x) usleep((x) * 1000)
#endif

// 测试基本功能
void test_basic() {
    printf("Testing basic functionality...\n");
    
    // 创建共享内存
    shm_handle_t* shm = shm_create("test_basic", sizeof(shm_buffer_t));
    assert(shm != NULL);
    
    shm_buffer_t* buffer = (shm_buffer_t*)shm->mem_ptr;
    assert(buffer != NULL);
    assert(buffer->magic == 0x12345678);
    assert(buffer->version == 1);
    
    // 写入数据
    strcpy(buffer->data, "Hello, World!");
    buffer->counter = 42;
    
    // 打开同一共享内存
    shm_handle_t* shm2 = shm_open("test_basic");
    assert(shm2 != NULL);
    
    shm_buffer_t* buffer2 = (shm_buffer_t*)shm2->mem_ptr;
    assert(strcmp(buffer2->data, "Hello, World!") == 0);
    assert(buffer2->counter == 42);
    
    // 清理
    shm_close(shm);
    shm_close(shm2);
    shm_destroy(shm_create("test_basic", sizeof(shm_buffer_t)));
    
    printf("  ✅ Basic test passed\n");
}

// 测试同步
void test_synchronization() {
    printf("Testing synchronization...\n");
    
    shm_handle_t* shm = shm_create("test_sync", sizeof(shm_buffer_t));
    assert(shm != NULL);
    
    // 测试锁
    assert(shm_lock(shm, 100) == true);
    shm_unlock(shm);
    
    // 测试超时
    assert(shm_lock(shm, 100) == true);
    
    #ifndef _WIN32
    // POSIX: 使用 fork 测试进程间同步
    pid_t pid = fork();
    if (pid == 0) {
        // 子进程
        shm_handle_t* child_shm = shm_open("test_sync");
        
        // 这应该会超时，因为父进程持有锁
        assert(shm_lock(child_shm, 100) == false);
        
        shm_close(child_shm);
        exit(0);
    } else if (pid > 0) {
        // 父进程
        sleep_ms(200);
        shm_unlock(shm);
        
        int status;
        waitpid(pid, &status, 0);
    }
    #else
    // Windows: 简单测试
    shm_unlock(shm);
    #endif
    
    shm_close(shm);
    shm_destroy(shm_create("test_sync", sizeof(shm_buffer_t)));
    
    printf("  ✅ Synchronization test passed\n");
}

// 测试多进程访问
void test_multiprocess() {
    printf("Testing multi-process access...\n");
    
    #ifndef _WIN32
    // POSIX 支持 fork
    shm_handle_t* parent_shm = shm_create("test_multi", sizeof(shm_buffer_t));
    assert(parent_shm != NULL);
    
    shm_buffer_t* parent_buffer = (shm_buffer_t*)parent_shm->mem_ptr;
    parent_buffer->counter = 0;
    
    const int num_children = 3;
    
    for (int i = 0; i < num_children; i++) {
        pid_t pid = fork();
        if (pid == 0) {
            // 子进程
            shm_handle_t* child_shm = shm_open("test_multi");
            shm_buffer_t* child_buffer = (shm_buffer_t*)child_shm->mem_ptr;
            
            // 增加计数器
            for (int j = 0; j < 10; j++) {
                shm_lock(child_shm, 1000);
                child_buffer->counter++;
                shm_unlock(child_shm);
                sleep_ms(10);
            }
            
            shm_close(child_shm);
            exit(0);
        }
    }
    
    // 等待所有子进程
    for (int i = 0; i < num_children; i++) {
        wait(NULL);
    }
    
    // 验证结果
    assert(parent_buffer->counter == num_children * 10);
    
    shm_close(parent_shm);
    shm_destroy(shm_create("test_multi", sizeof(shm_buffer_t)));
    
    printf("  ✅ Multi-process test passed (counter=%d)\n", 
           num_children * 10);
    #else
    // Windows: 跳过 fork 测试
    printf("  ⏭️  Multi-process test skipped on Windows\n");
    #endif
}

// 压力测试
void test_stress() {
    printf("Testing stress conditions...\n");
    
    shm_handle_t* shm = shm_create("test_stress", sizeof(shm_buffer_t));
    assert(shm != NULL);
    
    shm_buffer_t* buffer = (shm_buffer_t*)shm->mem_ptr;
    
    // 快速读写测试
    const int iterations = 10000;
    clock_t start = clock();
    
    for (int i = 0; i < iterations; i++) {
        shm_lock(shm, 1000);
        buffer->counter = i;
        snprintf(buffer->data, sizeof(buffer->data), "Msg %d", i);
        shm_unlock(shm);
    }
    
    clock_t end = clock();
    double elapsed = (double)(end - start) / CLOCKS_PER_SEC;
    double ops_per_sec = iterations / elapsed;
    
    printf("  ✅ Stress test passed: %.0f ops/sec\n", ops_per_sec);
    
    shm_close(shm);
    shm_destroy(shm_create("test_stress", sizeof(shm_buffer_t)));
}

int main() {
    printf("\n");
    printf("=================================\n");
    printf("  Shared Memory POC Test Suite  \n");
    printf("=================================\n");
    printf("Platform: %s\n\n", IS_WINDOWS ? "Windows" : "POSIX/Linux");
    
    test_basic();
    test_synchronization();
    test_multiprocess();
    test_stress();
    
    printf("\n");
    printf("=================================\n");
    printf("    All tests passed! ✅         \n");
    printf("=================================\n");
    
    return 0;
}
```

## 3. 编译和运行说明

### Windows (MinGW)

```bash
# 使用 Make
make clean
make all

# 或直接编译
gcc -c simple_shm.c -o simple_shm.o
gcc poc_producer.c simple_shm.o -o poc_producer.exe -lkernel32
gcc poc_consumer.c simple_shm.o -o poc_consumer.exe -lkernel32
gcc poc_test.c simple_shm.o -o poc_test.exe -lkernel32

# 运行测试
./poc_test.exe

# 运行互操作测试
# 终端 1
./poc_producer.exe

# 终端 2
./poc_consumer.exe
```

### Windows (Cygwin)

```bash
# 需要添加 -mwin32 标志
export CYGWIN=1
make clean
make all

# 运行测试
./poc_test.exe
```

### Linux

```bash
# 使用 Make
make clean
make all

# 或直接编译
gcc -c simple_shm.c -o simple_shm.o
gcc poc_producer.c simple_shm.o -o poc_producer -lrt -lpthread
gcc poc_consumer.c simple_shm.o -o poc_consumer -lrt -lpthread
gcc poc_test.c simple_shm.o -o poc_test -lrt -lpthread

# 运行测试
./poc_test

# 运行互操作测试
make interop
```

### 使用 CMake (跨平台)

```bash
# 创建构建目录
mkdir build
cd build

# 配置
cmake ..

# 构建
cmake --build .

# 运行测试
ctest

# 或直接运行
./poc_test
```

## 4. 验证步骤

### 步骤 1: 编译验证
确保所有文件都能成功编译，没有警告。

### 步骤 2: 单元测试
运行 `poc_test` 验证基本功能：
- ✅ 共享内存创建和打开
- ✅ 数据读写
- ✅ 同步机制
- ✅ 多进程访问（Linux）

### 步骤 3: 互操作测试

#### Windows (MinGW ↔ Cygwin)
```bash
# MinGW 生产者，Cygwin 消费者
# 终端 1 (MinGW)
./poc_producer.exe

# 终端 2 (Cygwin)
./poc_consumer.exe
```

#### Linux (不同终端)
```bash
# 终端 1
./poc_producer

# 终端 2
./poc_consumer

# 终端 3 (另一个消费者)
./poc_consumer
```

### 步骤 4: 性能测试
查看 stress test 的结果，应该达到：
- Windows: >100,000