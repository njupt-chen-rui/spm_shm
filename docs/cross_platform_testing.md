
# 跨平台共享内存测试方案

## 1. 测试矩阵

### 1.1 平台组合测试

| 生产者平台 | 消费者平台 | 测试场景 | 预期结果 |
|------------|------------|----------|----------|
| MinGW | MinGW | 同平台通信 | ✅ 正常 |
| MinGW | Cygwin | Windows 跨编译器 | ✅ 正常 |
| MinGW | Linux (WSL) | Windows-Linux 互操作 | ✅ 正常 |
| Cygwin | MinGW | Windows 跨编译器 | ✅ 正常 |
| Cygwin | Cygwin | 同平台通信 | ✅ 正常 |
| Linux | Linux | 同平台通信 | ✅ 正常 |
| Linux (Docker) | Linux (Host) | 容器-主机通信 | ✅ 正常 |

### 1.2 功能测试清单

```yaml
functional_tests:
  basic_operations:
    - create_shared_memory
    - open_existing_memory
    - write_data
    - read_data
    - close_memory
    - unlink_memory
  
  synchronization:
    - mutex_lock_unlock
    - semaphore_wait_post
    - condition_wait_signal
    - timeout_handling
    - deadlock_prevention
  
  edge_cases:
    - zero_size_allocation
    - maximum_size_allocation
    - invalid_name_handling
    - permission_errors
    - concurrent_access
```

## 2. 自动化测试脚本

### 2.1 跨平台测试运行器 (test_runner.py)

```python
#!/usr/bin/env python3
# test_runner.py - 跨平台测试运行器

import os
import sys
import subprocess
import platform
import time
import json
from concurrent.futures import ThreadPoolExecutor, TimeoutError

class CrossPlatformTester:
    def __init__(self):
        self.system = platform.system()
        self.results = []
        
    def detect_environment(self):
        """检测运行环境"""
        env_info = {
            'system': self.system,
            'platform': platform.platform(),
            'python': sys.version,
            'compilers': {}
        }
        
        # 检测编译器
        compilers = {
            'gcc': ['gcc', '--version'],
            'clang': ['clang', '--version'],
            'mingw': ['x86_64-w64-mingw32-gcc', '--version'],
            'msvc': ['cl', '/?']
        }
        
        for name, cmd in compilers.items():
            try:
                result = subprocess.run(cmd, capture_output=True, 
                                      text=True, timeout=2)
                if result.returncode == 0:
                    env_info['compilers'][name] = 'available'
            except:
                env_info['compilers'][name] = 'not found'
        
        return env_info
    
    def build_project(self, compiler='default'):
        """构建项目"""
        print(f"Building with {compiler}...")
        
        build_commands = {
            'mingw': 'make mingw',
            'cygwin': 'make cygwin',
            'linux': 'make linux',
            'cmake': 'cmake -B build && cmake --build build',
            'default': 'make'
        }
        
        cmd = build_commands.get(compiler, build_commands['default'])
        
        try:
            result = subprocess.run(cmd, shell=True, capture_output=True, 
                                  text=True, timeout=60)
            if result.returncode == 0:
                print(f"✅ Build successful")
                return True
            else:
                print(f"❌ Build failed: {result.stderr}")
                return False
        except TimeoutError:
            print(f"❌ Build timeout")
            return False
    
    def run_test(self, test_name, producer_cmd, consumer_cmd, 
                 timeout=30, num_consumers=1):
        """运行单个测试"""
        print(f"\n🧪 Running test: {test_name}")
        print(f"   Producer: {producer_cmd}")
        print(f"   Consumer: {consumer_cmd} x{num_consumers}")
        
        test_result = {
            'name': test_name,
            'status': 'pending',
            'duration': 0,
            'errors': []
        }
        
        start_time = time.time()
        
        try:
            # 启动生产者
            producer = subprocess.Popen(producer_cmd, shell=True, 
                                       stdout=subprocess.PIPE, 
                                       stderr=subprocess.PIPE)
            
            # 等待生产者初始化
            time.sleep(1)
            
            # 启动消费者
            consumers = []
            for i in range(num_consumers):
                consumer = subprocess.Popen(consumer_cmd, shell=True,
                                          stdout=subprocess.PIPE,
                                          stderr=subprocess.PIPE)
                consumers.append(consumer)
            
            # 等待测试完成
            time.sleep(5)
            
            # 检查进程状态
            if producer.poll() is None:
                # 生产者仍在运行
                producer.terminate()
                producer.wait(timeout=5)
            
            for consumer in consumers:
                if consumer.poll() is None:
                    consumer.terminate()
                    consumer.wait(timeout=5)
            
            # 收集输出
            producer_out, producer_err = producer.communicate(timeout=1)
            
            # 判断测试结果
            if producer.returncode == 0:
                test_result['status'] = 'passed'
                print(f"   ✅ Test passed")
            else:
                test_result['status'] = 'failed'
                test_result['errors'].append(producer_err.decode())
                print(f"   ❌ Test failed")
            
        except Exception as e:
            test_result['status'] = 'error'
            test_result['errors'].append(str(e))
            print(f"   ❌ Test error: {e}")
        
        test_result['duration'] = time.time() - start_time
        self.results.append(test_result)
        
        return test_result
    
    def run_interop_tests(self):
        """运行互操作性测试"""
        print("\n" + "="*60)
        print("Running Interoperability Tests")
        print("="*60)
        
        if self.system == 'Windows':
            # Windows 平台测试
            tests = [
                ('MinGW -> MinGW', './producer_mingw.exe', 
                 './consumer_mingw.exe', 1),
                ('MinGW -> Cygwin', './producer_mingw.exe', 
                 './consumer_cygwin.exe', 1),
                ('Cygwin -> MinGW', './producer_cygwin.exe', 
                 './consumer_mingw.exe', 1),
                ('Cygwin -> Cygwin', './producer_cygwin.exe', 
                 './consumer_cygwin.exe', 1),
                ('MinGW -> Multiple', './producer_mingw.exe', 
                 './consumer_mingw.exe', 3),
            ]
        else:
            # Linux 平台测试
            tests = [
                ('Linux -> Linux', './producer', './consumer', 1),
                ('Linux -> Multiple', './producer', './consumer', 3),
            ]
        
        for test in tests:
            self.run_test(*test)
    
    def run_performance_tests(self):
        """运行性能测试"""
        print("\n" + "="*60)
        print("Running Performance Tests")
        print("="*60)
        
        perf_tests = [
            {
                'name': 'Throughput Test',
                'producer': './producer --messages 100000 --size 256',
                'consumer': './consumer --benchmark',
                'metric': 'messages/sec'
            },
            {
                'name': 'Latency Test',
                'producer': './producer --latency-test',
                'consumer': './consumer --latency-test',
                'metric': 'microseconds'
            },
            {
                'name': 'Large Message Test',
                'producer': './producer --messages 1000 --size 65536',
                'consumer': './consumer --benchmark',
                'metric': 'MB/sec'
            }
        ]
        
        for test in perf_tests:
            print(f"\n📊 {test['name']} ({test['metric']})")
            # 运行性能测试
            self.run_test(test['name'], test['producer'], 
                         test['consumer'], timeout=60)
    
    def run_stress_tests(self):
        """运行压力测试"""
        print("\n" + "="*60)
        print("Running Stress Tests")
        print("="*60)
        
        stress_tests = [
            {
                'name': 'Many Consumers',
                'producer': './producer --continuous',
                'consumers': 10,
                'duration': 30
            },
            {
                'name': 'Buffer Overflow',
                'producer': './producer --flood',
                'consumers': 1,
                'duration': 10
            },
            {
                'name': 'Rapid Connect/Disconnect',
                'producer': './producer --continuous',
                'consumer': './consumer --reconnect',
                'duration': 20
            }
        ]
        
        for test in stress_tests:
            print(f"\n💪 {test['name']}")
            # 实施压力测试逻辑
    
    def generate_report(self):
        """生成测试报告"""
        print("\n" + "="*60)
        print("Test Report")
        print("="*60)
        
        # 统计结果
        passed = sum(1 for r in self.results if r['status'] == 'passed')
        failed = sum(1 for r in self.results if r['status'] == 'failed')
        errors = sum(1 for r in self.results if r['status'] == 'error')
        
        print(f"\n📈 Summary:")
        print(f"   Total tests: {len(self.results)}")
        print(f"   ✅ Passed: {passed}")
        print(f"   ❌ Failed: {failed}")
        print(f"   ⚠️  Errors: {errors}")
        
        # 详细结果
        print(f"\n📋 Detailed Results:")
        for result in self.results:
            status_icon = {
                'passed': '✅',
                'failed': '❌',
                'error': '⚠️',
                'pending': '⏳'
            }.get(result['status'], '❓')
            
            print(f"   {status_icon} {result['name']}: "
                  f"{result['status']} ({result['duration']:.2f}s)")
            
            if result['errors']:
                for error in result['errors']:
                    print(f"      Error: {error[:100]}...")
        
        # 保存 JSON 报告
        report_file = f"test_report_{time.strftime('%Y%m%d_%H%M%S')}.json"
        with open(report_file, 'w') as f:
            json.dump({
                'timestamp': time.time(),
                'environment': self.detect_environment(),
                'summary': {
                    'total': len(self.results),
                    'passed': passed,
                    'failed': failed,
                    'errors': errors
                },
                'results': self.results
            }, f, indent=2)
        
        print(f"\n📄 Report saved to: {report_file}")
        
        return passed == len(self.results)

def main():
    tester = CrossPlatformTester()
    
    # 检测环境
    env = tester.detect_environment()
    print("Environment Detection:")
    print(json.dumps(env, indent=2))
    
    # 构建项目
    if not tester.build_project():
        print("Build failed, aborting tests")
        return 1
    
    # 运行测试
    tester.run_interop_tests()
    tester.run_performance_tests()
    tester.run_stress_tests()
    
    # 生成报告
    success = tester.generate_report()
    
    return 0 if success else 1

if __name__ == "__main__":
    sys.exit(main())
```

### 2.2 单元测试 (test_unit.c)

```c
// test_unit.c - 单元测试

#include "spm_xp_shm.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define TEST(name) void test_##name()
#define RUN_TEST(name) do { \
    printf("Running %s...", #name); \
    test_##name(); \
    printf(" ✅\n"); \
} while(0)

// 测试共享内存创建
TEST(shm_create) {
    spm_xp_shm_handle_t* shm = NULL;
    spm_xp_error_t err;
    
    // 测试正常创建
    err = spm_xp_shm_create(&shm, "test_shm", 1024, true);
    assert(err == SPM_XP_SUCCESS);
    assert(shm != NULL);
    assert(spm_xp_shm_get_size(shm) == 1024);
    
    void* addr = spm_xp_shm_get_address(shm);
    assert(addr != NULL);
    
    // 写入测试数据
    strcpy((char*)addr, "Hello, World!");
    
    spm_xp_shm_close(shm);
    spm_xp_shm_unlink("test_shm");
}

// 测试共享内存打开
TEST(shm_open) {
    spm_xp_shm_handle_t* shm1 = NULL;
    spm_xp_shm_handle_t* shm2 = NULL;
    spm_xp_error_t err;
    
    // 创建共享内存
    err = spm_xp_shm_create(&shm1, "test_open", 1024, true);
    assert(err == SPM_XP_SUCCESS);
    
    // 写入数据
    void* addr1 = spm_xp_shm_get_address(shm1);
    strcpy((char*)addr1, "Shared Data");
    
    // 从另一个句柄打开
    err = spm_xp_shm_open(&shm2, "test_open");
    assert(err == SPM_XP_SUCCESS);
    
    // 验证数据
    void* addr2 = spm_xp_shm_get_address(shm2);
    assert(strcmp((char*)addr2, "Shared Data") == 0);
    
    spm_xp_shm_close(shm1);
    spm_xp_shm_close(shm2);
    spm_xp_shm_unlink("test_open");
}

// 测试互斥锁
TEST(mutex_basic) {
    spm_xp_mutex_t* mutex = NULL;
    spm_xp_error_t err;
    
    