# XP Memory Manager 测试和示例指南

本文档介绍如何使用内存管理器的单元测试和读写示例程序。

## 文件结构

### 新增文件

**测试文件：**
- `tests/test_memory_manager.c` - 内存管理器单元测试
- `test_memory.bat` - Windows测试脚本
- `test_memory.sh` - Unix测试脚本
- `Makefile.test` - 专用测试Makefile

**示例文件：**
- `examples/example_memory_rw.c` - 内存读写示例程序

## 构建和运行

### 方法1：使用CMake构建

#### Windows
```cmd
test_memory.bat
```

#### Linux/macOS
```bash
chmod +x test_memory.sh
./test_memory.sh
```

### 方法2：使用Makefile

#### 构建所有测试
```bash
make -f Makefile.test
```

#### 运行单元测试
```bash
make -f Makefile.test test
```

#### 运行示例程序
```bash
make -f Makefile.test example
```

### 方法3：手动构建

#### Windows
```cmd
mkdir build
cd build
cmake .. -G "Visual Studio 16 2019" -A x64
cmake --build . --config Release
```

#### Linux/macOS
```bash
mkdir build
cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j$(nproc)
```

## 单元测试

内存管理器单元测试包含以下测试用例：

1. **创建/销毁测试** - 验证内存管理器的创建和销毁
2. **内存分配测试** - 测试基本分配和释放功能
3. **内存块操作测试** - 测试锁定、解锁、引用计数等
4. **内存统计测试** - 验证统计信息获取
5. **内存扩展测试** - 测试内存块扩展功能

运行测试：
```bash
./spm_xp_test_memory
```

## 读写示例程序

示例程序 `example_memory_rw` 提供以下功能：

### 基本用法

```bash
# 写入5个测试数据
./example_memory_rw -w 5

# 列出所有数据块
./example_memory_rw -l

# 读取特定数据块
./example_memory_rw -r 1

# 显示统计信息
./example_memory_rw -s

# 清除所有数据
./example_memory_rw -c
```

### 完整示例流程

1. **写入测试数据**
   ```bash
   ./example_memory_rw -w 10
   ```

2. **查看统计信息**
   ```bash
   ./example_memory_rw -s
   ```

3. **列出所有数据**
   ```bash
   ./example_memory_rw -l
   ```

4. **读取特定数据**
   ```bash
   ./example_memory_rw -r 5
   ```

5. **清除数据**
   ```bash
   ./example_memory_rw -c
   ```

## 数据结构

### 示例数据结构 (`example_data_t`)
```c
typedef struct {
    uint32_t id;           // 数据ID
    char name[64];         // 名称字符串
    double value;          // 数值
    uint64_t timestamp;    // 时间戳
} example_data_t;
```

### 内存块结构 (`spm_xp_memory_block_t`)
```c
typedef struct spm_xp_memory_block {
    uint32_t magic;        // 魔数验证
    uint32_t flags;        // 标志位
    uint64_t size;         // 块大小
    uint64_t used;         // 已使用大小
    uint64_t write_pos;    // 写入位置
    uint64_t read_pos;     // 读取位置
    uint32_t ref_count;    // 引用计数
} spm_xp_memory_block_t;
```

## 错误处理

测试程序会验证以下错误情况：

- 无效参数处理
- 内存不足情况
- 无效块ID访问
- 内存扩展限制
- 并发访问保护

## 调试信息

所有测试程序都包含详细的调试输出，包括：
- 测试进度指示器
- 错误代码和描述
- 性能统计信息
- 内存使用详情

## 扩展建议

1. **添加更多测试用例**
   - 并发访问测试
   - 压力测试
   - 边界条件测试

2. **增强示例程序**
   - 添加实时数据监控
   - 支持复杂数据结构
   - 添加网络接口

3. **性能优化**
   - 添加基准测试
   - 内存池优化
   - 缓存友好访问模式