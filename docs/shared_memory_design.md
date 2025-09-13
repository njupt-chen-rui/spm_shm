# MinGW 和 Cygwin 共享内存互操作方案

## 1. 概述

本方案使用 Windows 原生 API 实现 MinGW 和 Cygwin 进程之间的共享内存通信，采用单生产者多消费者（SPMC）模式。

## 2. 核心技术选择

### 2.1 为什么选择 Windows 原生 API？

- **兼容性最佳**：MinGW 和 Cygwin 都可以直接调用 Windows API
- **性能优异**：避免了 Cygwin POSIX 模拟层的开销
- **稳定可靠**：Windows 原生机制，经过充分验证

### 2.2 关键 API

- `CreateFileMapping()` / `OpenFileMapping()`：创建/打开共享内存
- `MapViewOfFile()`：映射共享内存到进程地址空间
- `CreateMutex()` / `OpenMutex()`：进程间互斥锁
- `CreateEvent()` / `OpenEvent()`：进程间事件通知
- `WaitForSingleObject()` / `WaitForMultipleObjects()`：同步等待

## 3. 系统架构

```mermaid
graph TB
    subgraph "共享内存区域"
        SHM[共享内存映射文件]
        CB[控制块]
        RB[环形缓冲区]
    end
    
    subgraph "同步对象"
        MTX[Mutex: 访问控制]
        EVT1[Event: 数据可用]
        EVT2[Event: 空间可用]
    end
    
    subgraph "进程"
        P[生产者进程<br/>MinGW/Cygwin]
        C1[消费者进程1<br/>MinGW]
        C2[消费者进程2<br/>Cygwin]
        C3[消费者进程N<br/>...]
    end
    
    P -->|写入数据| RB
    P -->|更新| CB
    P -->|触发| EVT1
    
    C1 -->|读取数据| RB
    C2 -->|读取数据| RB
    C3 -->|读取数据| RB
    
    MTX -->|保护| CB
    EVT2 -->|通知| P
```

## 4. 数据结构设计

### 4.1 共享内存布局

```c
typedef struct {
    // 控制信息
    uint32_t magic;           // 魔数：0x53484D43 ('SHMC')
    uint32_t version;         // 版本号
    uint32_t buffer_size;     // 缓冲区大小
    uint32_t item_size;       // 单个数据项大小
    
    // 环形缓冲区索引
    volatile uint32_t write_index;    // 写入位置
    volatile uint32_t read_index;     // 读取位置（最慢的消费者）
    volatile uint32_t item_count;     // 当前数据项数量
    
    // 消费者追踪（支持多个消费者）
    uint32_t max_consumers;           // 最大消费者数量
    volatile uint32_t active_consumers; // 活跃消费者数量
    volatile uint32_t consumer_indexes[MAX_CONSUMERS]; // 每个消费者的读取位置
    
    // 统计信息
    uint64_t total_written;   // 总写入数量
    uint64_t total_read;      // 总读取数量
    uint32_t overflow_count;  // 溢出次数
    
    // 数据缓冲区（紧随控制块之后）
    // uint8_t buffer[];
} SharedMemoryHeader;
```

### 4.2 消息格式

```c
typedef struct {
    uint64_t timestamp;       // 时间戳
    uint32_t sequence;        // 序列号
    uint32_t data_length;     // 数据长度
    uint8_t  data[];         // 实际数据
} Message;
```

## 5. 实现要点

### 5.1 命名规范

为确保 MinGW 和 Cygwin 都能访问相同的对象，使用统一的命名规范：

- 共享内存：`Global\\MyApp_SharedMem_v1`
- 互斥锁：`Global\\MyApp_Mutex_v1`
- 数据事件：`Global\\MyApp_DataEvent_v1`
- 空间事件：`Global\\MyApp_SpaceEvent_v1`

使用 `Global\\` 前缀确保对象在全局命名空间中。

### 5.2 兼容性处理

#### MinGW 编译配置
```c
#ifdef __MINGW32__
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
    // MinGW 特定代码
#endif
```

#### Cygwin 编译配置
```c
#ifdef __CYGWIN__
    #include <windows.h>
    // Cygwin 特定代码
    // 注意：可能需要 -mwin32 编译选项
#endif
```

### 5.3 错误处理

- 使用 `GetLastError()` 获取详细错误信息
- 实现重试机制处理临时失败
- 提供详细的日志记录

## 6. 同步策略

### 6.1 写入流程（生产者）

1. 等待空间可用事件（如果缓冲区满）
2. 获取互斥锁
3. 检查空间并写入数据
4. 更新写入索引和计数器
5. 释放互斥锁
6. 触发数据可用事件

### 6.2 读取流程（消费者）

1. 等待数据可用事件
2. 获取互斥锁
3. 读取数据（不移除）
4. 更新自己的读取索引
5. 检查是否所有消费者都已读取，更新全局读取索引
6. 释放互斥锁
7. 如果释放了空间，触发空间可用事件

## 7. 性能优化

### 7.1 内存对齐
- 确保数据结构按照缓存行（64字节）对齐
- 使用 `#pragma pack` 或 `__attribute__((aligned(64)))`

### 7.2 减少锁竞争
- 使用细粒度锁
- 考虑使用无锁数据结构（原子操作）
- 批量读写减少同步开销

### 7.3 缓冲区大小
- 根据实际负载调整缓冲区大小
- 使用 2 的幂次方便于位运算优化

## 8. 安全考虑

### 8.1 访问控制
- 设置适当的安全描述符（SECURITY_ATTRIBUTES）
- 限制共享内存的访问权限

### 8.2 数据验证
- 使用魔数和版本号验证共享内存有效性
- 添加 CRC 或校验和验证数据完整性
- 边界检查防止缓冲区溢出

## 9. 调试和监控

### 9.1 调试工具
- Process Explorer：查看句柄和映射
- WinDbg：调试共享内存问题
- 自定义监控工具：实时显示缓冲区状态

### 9.2 日志记录
- 记录所有同步操作
- 跟踪性能指标
- 错误和异常记录

## 10. 注意事项

### 10.1 Cygwin 特殊处理
- Cygwin 可能需要特殊的路径转换
- 使用 `cygpath` 工具处理路径差异
- 编译时可能需要 `-mwin32` 选项

### 10.2 句柄继承
- 确保子进程能够继承必要的句柄
- 使用 `SetHandleInformation()` 设置继承属性

### 10.3 清理机制
- 实现优雅的关闭流程
- 使用引用计数管理共享资源
- 最后一个进程负责清理

## 11. 测试策略

### 11.1 功能测试
- MinGW 生产者 -> Cygwin 消费者
- Cygwin 生产者 -> MinGW 消费者
- 混合多个消费者

### 11.2 压力测试
- 高频率数据传输
- 大数据量传输
- 长时间运行稳定性

### 11.3 异常测试
- 进程异常退出
- 缓冲区溢出处理
- 同步超时处理