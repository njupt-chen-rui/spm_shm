# Hash查找接口设计图表

## 1. Hash表数据结构图

```mermaid
graph TD
    subgraph "Hash表内存布局"
        A[Hash表头部<br/>spm_xp_hash_table_header_t]
        B[桶数组<br/>spm_xp_hash_bucket_t[]]
        C[条目存储区域<br/>变长条目链表]
        
        A --> B
        B --> C
    end
    
    subgraph "桶结构详情"
        D[桶1<br/>entry_count=3<br/>first_entry_offset=128]
        E[桶2<br/>entry_count=1<br/>first_entry_offset=256]
        F[桶N<br/>entry_count=0<br/>first_entry_offset=0]
        
        B --> D
        B --> E
        B --> F
    end
    
    subgraph "条目链表示例"
        G[条目1<br/>hash_value=1234<br/>block_id=5<br/>next=256]
        H[条目2<br/>hash_value=5678<br/>block_id=8<br/>next=384]
        I[条目3<br/>hash_value=9012<br/>block_id=12<br/>next=0]
        
        D --> G
        G --> H
        H --> I
    end
```

## 2. Hash表操作流程图

### 2.1 插入操作流程

```mermaid
sequenceDiagram
    participant C as 客户端
    participant H as Hash表
    participant M as 内存管理器
    participant S as 共享内存
    
    C->>H: spm_xp_hash_insert(key, block_id)
    H->>H: 获取互斥锁
    H->>H: 计算key的哈希值
    H->>H: 确定桶索引
    H->>H: 检查是否需要扩容
    alt 需要扩容
        H->>S: 分配新的内存区域
        H->>H: 重新哈希所有条目
    end
    H->>S: 在条目区域分配新条目
    H->>H: 将条目插入到桶链表
    H->>M: 增加内存块引用计数
    H->>H: 更新统计信息
    H->>H: 释放互斥锁
    H-->>C: 返回成功状态
```

### 2.2 查找操作流程

```mermaid
sequenceDiagram
    participant C as 客户端
    participant H as Hash表
    participant M as 内存管理器
    
    C->>H: spm_xp_hash_lookup(key, &block_id)
    H->>H: 获取互斥锁
    H->>H: 计算key的哈希值
    H->>H: 确定桶索引
    H->>H: 遍历桶链表
    alt 找到匹配条目
        H->>H: 提取block_id
        H->>M: 获取内存块指针
        H->>H: 释放互斥锁
        H-->>C: 返回block_id和指针
    else 未找到匹配条目
        H->>H: 释放互斥锁
        H-->>C: 返回未找到错误
    end
```

## 3. 与现有系统集成架构图

```mermaid
graph TB
    subgraph "应用程序层"
        A[应用程序]
        B[测试程序]
        C[示例程序]
    end
    
    subgraph "接口层"
        D[内存管理器接口<br/>spm_xp_memory_manager.h]
        E[Hash表接口<br/>spm_xp_hash_table.h]
        F[统一接口<br/>兼容两种访问方式]
    end
    
    subgraph "实现层"
        G[内存管理器<br/>spm_xp_memory_manager_t]
        H[Hash表管理器<br/>spm_xp_hash_table_t]
        I[同步管理器<br/>spm_xp_sync_manager_t]
    end
    
    subgraph "存储层"
        J[共享内存<br/>spm_xp_shm_handle_t]
        K[内存块数组<br/>spm_xp_memory_block_t[]]
        L[Hash表存储<br/>头部+桶+条目]
    end
    
    subgraph "系统层"
        M[Windows API<br/>文件映射/同步对象]
        N[POSIX API<br/>shm/semaphore]
    end
    
    A --> D
    A --> E
    B --> D
    B --> E
    C --> D
    C --> E
    
    D --> G
    E --> H
    F --> G
    F --> H
    
    G --> I
    H --> I
    
    G --> J
    G --> K
    H --> J
    H --> L
    
    J --> M
    J --> N
```

## 4. 线程安全机制图

```mermaid
graph LR
    subgraph "Hash表管理器"
        A[Hash表实例]
        B[互斥锁<br/>spm_xp_mutex_t]
        C[原子操作<br/>计数器更新]
        D[内存屏障<br/>可见性保证]
    end
    
    subgraph "操作类型"
        E[读操作<br/>查找/遍历]
        F[写操作<br/>插入/删除]
        G[维护操作<br/>扩容/清理]
    end
    
    subgraph "锁策略"
        H[共享锁<br/>多读并发]
        I[排他锁<br/>写操作独占]
        J[全局锁<br/>维护操作]
    end
    
    A --> B
    A --> C
    A --> D
    
    E --> H
    F --> I
    G --> J
    
    H --> B
    I --> B
    J --> B
```

## 5. 内存管理策略图

```mermaid
graph TB
    subgraph "内存分配"
        A[初始分配<br/>固定大小]
        B[动态扩容<br/>2倍增长]
        C[条目分配<br/>链表节点]
    end
    
    subgraph "内存回收"
        D[标记删除<br/>逻辑删除]
        E[空闲链表<br/>重用节点]
        F[定期清理<br/>物理回收]
    end
    
    subgraph "内存限制"
        G[最大条目数<br/>硬限制]
        H[负载因子<br/>扩容触发]
        I[内存监控<br/>使用率检查]
    end
    
    A --> B
    B --> C
    
    D --> E
    E --> F
    
    G --> H
    H --> I
    
    C --> G
    F --> I
```

## 6. 跨平台兼容性图

```mermaid
graph LR
    subgraph "平台抽象层"
        A[Hash表接口<br/>统一API]
        B[平台适配层<br/>抽象实现]
    end
    
    subgraph "Windows实现"
        C[Windows原子操作<br/>InterlockedXXX]
        D[Windows同步对象<br/>Mutex/Event]
        E[Windows内存映射<br/>CreateFileMapping]
    end
    
    subgraph "POSIX实现"
        F[POSIX原子操作<br/>__sync_XXX]
        G[POSIX同步对象<br/>pthread_mutex]
        H[POSIX共享内存<br/>shm_open]
    end
    
    subgraph "公共实现"
        I[Hash算法<br/>MurmurHash3]
        J[数据结构<br/>头部/桶/条目]
        K[冲突解决<br/>链地址法]
    end
    
    A --> B
    B --> C
    B --> F
    
    C --> I
    D --> I
    E --> I
    
    F --> I
    G --> I
    H --> I
    
    I --> J
    J --> K
```

## 7. 性能优化策略图

```mermaid
graph TB
    subgraph "哈希函数优化"
        A[MurmurHash3<br/>均匀分布]
        B[哈希种子<br/>随机化]
        C[缓存友好<br/>局部性]
    end
    
    subgraph "数据结构优化"
        D[桶数组对齐<br/>64字节]
        E[热点数据分离<br/>头部独立]
        F[预分配策略<br/>减少碎片]
    end
    
    subgraph "操作优化"
        G[批量操作<br/>减少锁开销]
        H[延迟删除<br/>标记回收]
        I[渐进式扩容<br/>避免卡顿]
    end
    
    subgraph "并发优化"
        J[细粒度锁<br/>减少竞争]
        K[无锁读操作<br/>原子访问]
        L[锁顺序<br/>避免死锁]
    end
    
    A --> D
    B --> D
    C --> D
    
    D --> G
    E --> G
    F --> G
    
    G --> J
    H --> J
    I --> J
```

## 8. 错误处理机制图

```mermaid
graph TD
    subgraph "错误类型"
        A[参数错误<br/>无效输入]
        B[资源错误<br/>内存不足]
        C[并发错误<br/>锁竞争]
        D[数据错误<br/>损坏/不一致]
    end
    
    subgraph "错误检测"
        E[参数验证<br/>前置条件]
        F[资源检查<br/>容量限制]
        G[状态验证<br/>一致性检查]
        H[超时检测<br/>死锁预防]
    end
    
    subgraph "错误处理"
        I[错误返回<br/>错误码]
        J[自动重试<br/>临时错误]
        K[降级处理<br/>备用方案]
        L[日志记录<br/>诊断信息]
    end
    
    subgraph "错误恢复"
        M[资源释放<br/>清理状态]
        N[状态回滚<br/>一致性]
        O[重建机制<br/>恢复数据]
        P[告警通知<br/>运维介入]
    end
    
    A --> E
    B --> F
    C --> G
    D --> H
    
    E --> I
    F --> J
    G --> K
    H --> L
    
    I --> M
    J --> N
    K --> O
    L --> P
```

## 9. 系统集成示例图

```mermaid
graph TB
    subgraph "现有系统"
        A[内存管理器<br/>线性分配]
        B[内存块数组<br/>通过ID访问]
        C[互斥锁<br/>线程安全]
    end
    
    subgraph "新增Hash表"
        D[Hash表管理器<br/>快速查找]
        E[哈希索引<br/>键值映射]
        F[统一接口<br/>兼容访问]
    end
    
    subgraph "集成方式"
        G[扩展内存管理器<br/>添加Hash表支持]
        H[双模式访问<br/>ID/键并存]
        I[渐进式迁移<br/>平滑过渡]
    end
    
    subgraph "使用场景"
        J[新应用<br/>直接使用Hash表]
        K[旧应用<br/>继续使用ID]
        L[迁移应用<br/>逐步转换]
    end
    
    A --> G
    D --> G
    
    G --> H
    H --> I
    
    H --> J
    H --> K
    H --> L
```

## 10. 性能对比图

```mermaid
graph LR
    subgraph "线性查找"
        A[查找复杂度<br/>O(n)]
        B[插入复杂度<br/>O(1)]
        C[删除复杂度<br/>O(n)]
        D[内存使用<br/>紧凑]
    end
    
    subgraph "Hash查找"
        E[查找复杂度<br/>O(1)平均]
        F[插入复杂度<br/>O(1)平均]
        G[删除复杂度<br/>O(1)平均]
        H[内存使用<br/>额外开销]
    end
    
    subgraph "性能对比"
        I[小数据集<br/>线性更快]
        J[大数据集<br/>Hash更快]
        K[高并发<br/>Hash优势明显]
        L[内存敏感<br/>线性更优]
    end
    
    A --> I
    E --> I
    
    A --> J
    E --> J
    
    A --> K
    E --> K
    
    A --> L
    E --> L
```

这些图表展示了Hash查找接口的完整设计，包括数据结构、操作流程、系统集成、线程安全、内存管理、跨平台兼容性、性能优化、错误处理和性能对比等方面。通过这些图表，可以直观地理解Hash表的设计思想和实现细节。