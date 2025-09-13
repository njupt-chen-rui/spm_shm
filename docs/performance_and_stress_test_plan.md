# 性能和压力测试计划

## 📋 概述

本文档详细描述了用于评估MinGW、原生Windows和Cygwin环境下共享内存性能和稳定性的测试计划。这些测试旨在确保系统在高负载和长时间运行下的可靠性和性能表现。

## 🎯 测试目标

1. **性能基准测试**: 建立不同平台组合的性能基准
2. **压力测试**: 验证系统在高负载下的稳定性
3. **瓶颈分析**: 识别性能瓶颈和限制因素
4. **资源使用评估**: 评估CPU、内存等资源的使用情况
5. **长期稳定性**: 验证系统在长时间运行下的稳定性

## 🧪 性能测试

### 1. 吞吐量测试

#### 测试目的
测量不同平台组合下的消息吞吐量。

#### 测试配置
- **消息大小**: 64B, 256B, 1KB, 4KB, 16KB, 64KB, 256KB, 1MB
- **测试时长**: 30秒
- **测量指标**: 消息/秒 (msg/s)

#### 测试步骤
1. 启动生产者进程，以最快速度发送消息
2. 启动消费者进程，接收并处理消息
3. 运行30秒，记录发送和接收的消息数量
4. 计算吞吐量 (msg/s)
5. 重复测试所有平台组合和消息大小

#### 预期结果
- 小消息 (64B-1KB): >100,000 msg/s
- 中等消息 (4KB-64KB): >10,000 msg/s
- 大消息 (256KB-1MB): >100 msg/s

#### 测试脚本示例
```python
#!/usr/bin/env python3
# throughput_test.py - 吞吐量测试脚本

import subprocess
import time
import statistics
import argparse
import json
import os
from datetime import datetime

class ThroughputTest:
    def __init__(self, producer_cmd, consumer_cmd, test_name):
        self.producer_cmd = producer_cmd
        self.consumer_cmd = consumer_cmd
        self.test_name = test_name
        self.results = {
            'test_name': test_name,
            'timestamp': datetime.now().isoformat(),
            'message_sizes': [],
            'throughput': []
        }
    
    def run_test(self, message_sizes, duration=30):
        print(f"Running throughput test: {self.test_name}")
        
        for msg_size in message_sizes:
            print(f"  Testing message size: {msg_size}B")
            
            # 启动生产者
            producer = subprocess.Popen(
                self.producer_cmd.split() + [
                    '--size', str(msg_size),
                    '--duration', str(duration),
                    '--interval', '0'
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE
            )
            
            # 等待生产者初始化
            time.sleep(1)
            
            # 启动消费者
            consumer = subprocess.Popen(
                self.consumer_cmd.split() + [
                    '--duration', str(duration),
                    '--verbose'
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE
            )
            
            # 等待测试完成
            time.sleep(duration)
            
            # 终止进程
            if producer.poll() is None:
                producer.terminate()
            if consumer.poll() is None:
                consumer.terminate()
            
            # 收集输出
            producer_out, producer_err = producer.communicate()
            consumer_out, consumer_err = consumer.communicate()
            
            # 分析结果
            throughput = self._analyze_throughput(producer_out.decode(), consumer_out.decode())
            
            self.results['message_sizes'].append(msg_size)
            self.results['throughput'].append(throughput)
            
            print(f"    Throughput: {throughput:.2f} msg/s")
        
        return self.results
    
    def _analyze_throughput(self, producer_output, consumer_output):
        # 解析输出，计算吞吐量
        for line in producer_output.split('\n'):
            if 'Total messages sent:' in line:
                messages_sent = int(line.split(':')[1].strip())
                return messages_sent / 30  # 30秒测试
        
        for line in consumer_output.split('\n'):
            if 'Total messages received:' in line:
                messages_received = int(line.split(':')[1].strip())
                return messages_received / 30  # 30秒测试
        
        return 0.0
    
    def save_results(self, filename):
        with open(filename, 'w') as f:
            json.dump(self.results, f, indent=2)

def main():
    parser = argparse.ArgumentParser(description='Throughput test for cross-platform shared memory')
    parser.add_argument('--producer', required=True, help='Producer command')
    parser.add_argument('--consumer', required=True, help='Consumer command')
    parser.add_argument('--name', required=True, help='Test name')
    parser.add_argument('--duration', type=int, default=30, help='Test duration in seconds')
    parser.add_argument('--output', help='Output file for results')
    
    args = parser.parse_args()
    
    # 定义测试的消息大小
    message_sizes = [64, 256, 1024, 4096, 16384, 65536, 262144, 1048576]
    
    test = ThroughputTest(args.producer, args.consumer, args.name)
    results = test.run_test(message_sizes, args.duration)
    
    if args.output:
        test.save_results(args.output)
        print(f"Results saved to {args.output}")
    
    # 打印摘要
    print("\nThroughput Summary:")
    print("Message Size (B) | Throughput (msg/s)")
    print("-----------------|-------------------")
    for i, size in enumerate(message_sizes):
        print(f"{size:15d} | {results['throughput'][i]:17.2f}")

if __name__ == "__main__":
    main()
```

---

### 2. 延迟测试

#### 测试目的
测量不同平台组合下的消息传输延迟。

#### 测试配置
- **消息大小**: 64B, 256B, 1KB, 4KB, 16KB, 64KB
- **测试方法**: 往返延迟测试
- **样本数量**: 1000次往返
- **测量指标**: 平均延迟 (μs), P99延迟 (μs)

#### 测试步骤
1. 启动生产者和消费者进程
2. 生产者发送带有时间戳的消息
3. 消费者接收消息后立即发送响应
4. 生产者计算往返时间
5. 重复1000次，收集统计数据
6. 重复测试所有平台组合和消息大小

#### 预期结果
- 小消息 (64B-1KB): 平均延迟 <100μs, P99延迟 <500μs
- 中等消息 (4KB-16KB): 平均延迟 <500μs, P99延迟 <2000μs
- 大消息 (64KB): 平均延迟 <2000μs, P99延迟 <5000μs

#### 测试脚本示例
```python
#!/usr/bin/env python3
# latency_test.py - 延迟测试脚本

import subprocess
import time
import statistics
import argparse
import json
import os
from datetime import datetime

class LatencyTest:
    def __init__(self, producer_cmd, consumer_cmd, test_name):
        self.producer_cmd = producer_cmd
        self.consumer_cmd = consumer_cmd
        self.test_name = test_name
        self.results = {
            'test_name': test_name,
            'timestamp': datetime.now().isoformat(),
            'message_sizes': [],
            'avg_latency': [],
            'p99_latency': []
        }
    
    def run_test(self, message_sizes, samples=1000):
        print(f"Running latency test: {self.test_name}")
        
        for msg_size in message_sizes:
            print(f"  Testing message size: {msg_size}B")
            
            # 启动消费者
            consumer = subprocess.Popen(
                self.consumer_cmd.split() + [
                    '--mode', 'latency',
                    '--samples', str(samples)
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE
            )
            
            # 等待消费者初始化
            time.sleep(1)
            
            # 启动生产者
            producer = subprocess.Popen(
                self.producer_cmd.split() + [
                    '--mode', 'latency',
                    '--size', str(msg_size),
                    '--samples', str(samples)
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE
            )
            
            # 等待测试完成
            producer.wait()
            consumer.wait()
            
            # 收集输出
            producer_out, producer_err = producer.communicate()
            consumer_out, consumer_err = consumer.communicate()
            
            # 分析结果
            avg_latency, p99_latency = self._analyze_latency(producer_out.decode())
            
            self.results['message_sizes'].append(msg_size)
            self.results['avg_latency'].append(avg_latency)
            self.results['p99_latency'].append(p99_latency)
            
            print(f"    Average latency: {avg_latency:.2f} μs")
            print(f"    P99 latency: {p99_latency:.2f} μs")
        
        return self.results
    
    def _analyze_latency(self, producer_output):
        # 解析输出，计算延迟统计
        latencies = []
        
        for line in producer_output.split('\n'):
            if 'Round-trip time:' in line:
                rtt = float(line.split(':')[1].strip().split()[0])
                # 单向延迟 = 往返时间 / 2
                latency = rtt / 2
                latencies.append(latency)
        
        if latencies:
            avg_latency = statistics.mean(latencies)
            p99_latency = statistics.quantiles(latencies, n=100)[98]  # P99
            return avg_latency, p99_latency
        else:
            return 0.0, 0.0
    
    def save_results(self, filename):
        with open(filename, 'w') as f:
            json.dump(self.results, f, indent=2)

def main():
    parser = argparse.ArgumentParser(description='Latency test for cross-platform shared memory')
    parser.add_argument('--producer', required=True, help='Producer command')
    parser.add_argument('--consumer', required=True, help='Consumer command')
    parser.add_argument('--name', required=True, help='Test name')
    parser.add_argument('--samples', type=int, default=1000, help='Number of samples')
    parser.add_argument('--output', help='Output file for results')
    
    args = parser.parse_args()
    
    # 定义测试的消息大小
    message_sizes = [64, 256, 1024, 4096, 16384, 65536]
    
    test = LatencyTest(args.producer, args.consumer, args.name)
    results = test.run_test(message_sizes, args.samples)
    
    if args.output:
        test.save_results(args.output)
        print(f"Results saved to {args.output}")
    
    # 打印摘要
    print("\nLatency Summary:")
    print("Message Size (B) | Avg Latency (μs) | P99 Latency (μs)")
    print("-----------------|------------------|-----------------")
    for i, size in enumerate(message_sizes):
        print(f"{size:15d} | {results['avg_latency'][i]:16.2f} | {results['p99_latency'][i]:15.2f}")

if __name__ == "__main__":
    main()
```

---

### 3. 带宽测试

#### 测试目的
测量不同平台组合下的数据传输带宽。

#### 测试配置
- **数据块大小**: 1MB, 4MB, 16MB, 64MB
- **测试时长**: 30秒
- **测量指标**: MB/s

#### 测试步骤
1. 启动生产者进程，以最快速度发送大数据块
2. 启动消费者进程，接收并处理数据
3. 运行30秒，记录发送和接收的数据量
4. 计算带宽 (MB/s)
5. 重复测试所有平台组合和数据块大小

#### 预期结果
- 小数据块 (1MB): >100 MB/s
- 中等数据块 (4MB-16MB): >500 MB/s
- 大数据块 (64MB): >1000 MB/s

#### 测试脚本示例
```python
#!/usr/bin/env python3
# bandwidth_test.py - 带宽测试脚本

import subprocess
import time
import statistics
import argparse
import json
import os
from datetime import datetime

class BandwidthTest:
    def __init__(self, producer_cmd, consumer_cmd, test_name):
        self.producer_cmd = producer_cmd
        self.consumer_cmd = consumer_cmd
        self.test_name = test_name
        self.results = {
            'test_name': test_name,
            'timestamp': datetime.now().isoformat(),
            'block_sizes': [],
            'bandwidth': []
        }
    
    def run_test(self, block_sizes, duration=30):
        print(f"Running bandwidth test: {self.test_name}")
        
        for block_size in block_sizes:
            print(f"  Testing block size: {block_size}MB")
            
            # 启动生产者
            producer = subprocess.Popen(
                self.producer_cmd.split() + [
                    '--mode', 'bandwidth',
                    '--size', str(block_size * 1024 * 1024),  # 转换为字节
                    '--duration', str(duration),
                    '--interval', '0'
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE
            )
            
            # 等待生产者初始化
            time.sleep(1)
            
            # 启动消费者
            consumer = subprocess.Popen(
                self.consumer_cmd.split() + [
                    '--mode', 'bandwidth',
                    '--duration', str(duration),
                    '--verbose'
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE
            )
            
            # 等待测试完成
            time.sleep(duration)
            
            # 终止进程
            if producer.poll() is None:
                producer.terminate()
            if consumer.poll() is None:
                consumer.terminate()
            
            # 收集输出
            producer_out, producer_err = producer.communicate()
            consumer_out, consumer_err = consumer.communicate()
            
            # 分析结果
            bandwidth = self._analyze_bandwidth(producer_out.decode(), consumer_out.decode(), duration)
            
            self.results['block_sizes'].append(block_size)
            self.results['bandwidth'].append(bandwidth)
            
            print(f"    Bandwidth: {bandwidth:.2f} MB/s")
        
        return self.results
    
    def _analyze_bandwidth(self, producer_output, consumer_output, duration):
        # 解析输出，计算带宽
        for line in producer_output.split('\n'):
            if 'Total data sent:' in line:
                data_sent = float(line.split(':')[1].strip().split()[0])  # MB
                return data_sent / duration  # MB/s
        
        for line in consumer_output.split('\n'):
            if 'Total data received:' in line:
                data_received = float(line.split(':')[1].strip().split()[0])  # MB
                return data_received / duration  # MB/s
        
        return 0.0
    
    def save_results(self, filename):
        with open(filename, 'w') as f:
            json.dump(self.results, f, indent=2)

def main():
    parser = argparse.ArgumentParser(description='Bandwidth test for cross-platform shared memory')
    parser.add_argument('--producer', required=True, help='Producer command')
    parser.add_argument('--consumer', required=True, help='Consumer command')
    parser.add_argument('--name', required=True, help='Test name')
    parser.add_argument('--duration', type=int, default=30, help='Test duration in seconds')
    parser.add_argument('--output', help='Output file for results')
    
    args = parser.parse_args()
    
    # 定义测试的数据块大小 (MB)
    block_sizes = [1, 4, 16, 64]
    
    test = BandwidthTest(args.producer, args.consumer, args.name)
    results = test.run_test(block_sizes, args.duration)
    
    if args.output:
        test.save_results(args.output)
        print(f"Results saved to {args.output}")
    
    # 打印摘要
    print("\nBandwidth Summary:")
    print("Block Size (MB) | Bandwidth (MB/s)")
    print("-----------------|-------------------")
    for i, size in enumerate(block_sizes):
        print(f"{size:15d} | {results['bandwidth'][i]:17.2f}")

if __name__ == "__main__":
    main()
```

---

## 🧪 压力测试

### 1. 高并发测试

#### 测试目的
验证系统在高并发访问下的稳定性和性能。

#### 测试配置
- **生产者数量**: 1, 5, 10
- **消费者数量**: 1, 5, 10
- **消息大小**: 1KB
- **测试时长**: 5分钟
- **测量指标**: 吞吐量、错误率、资源使用

#### 测试步骤
1. 启动指定数量的生产者进程
2. 启动指定数量的消费者进程
3. 运行5分钟，记录系统行为
4. 监控错误和异常情况
5. 测量CPU和内存使用情况
6. 重复测试所有平台组合和并发级别

#### 预期结果
- 低并发 (1:1): 稳定运行，无错误
- 中并发 (5:5): 稳定运行，错误率 <0.1%
- 高并发 (10:10): 可能出现性能下降，但应保持稳定，错误率 <1%

#### 测试脚本示例
```python
#!/usr/bin/env python3
# concurrency_test.py - 高并发测试脚本

import subprocess
import time
import threading
import argparse
import json
import os
import psutil
from datetime import datetime

class ConcurrencyTest:
    def __init__(self, producer_cmd, consumer_cmd, test_name):
        self.producer_cmd = producer_cmd
        self.consumer_cmd = consumer_cmd
        self.test_name = test_name
        self.results = {
            'test_name': test_name,
            'timestamp': datetime.now().isoformat(),
            'concurrency_levels': [],
            'throughput': [],
            'error_rate': [],
            'cpu_usage': [],
            'memory_usage': []
        }
    
    def run_test(self, concurrency_levels, duration=300):
        print(f"Running concurrency test: {self.test_name}")
        
        for producers, consumers in concurrency_levels:
            print(f"  Testing with {producers} producers and {consumers} consumers")
            
            # 启动监控线程
            monitor_thread = threading.Thread(target=self._monitor_resources, args=(duration,))
            monitor_thread.start()
            
            # 启动生产者
            producer_processes = []
            for i in range(producers):
                producer = subprocess.Popen(
                    self.producer_cmd.split() + [
                        '--channel', f'test_concurrent_{i}',
                        '--size', '1024',
                        '--duration', str(duration),
                        '--interval', '10'
                    ],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE
                )
                producer_processes.append(producer)
            
            # 等待生产者初始化
            time.sleep(1)
            
            # 启动消费者
            consumer_processes = []
            for i in range(consumers):
                consumer = subprocess.Popen(
                    self.consumer_cmd.split() + [
                        '--channel', f'test_concurrent_{i % producers}',  # 循环分配通道
                        '--duration', str(duration),
                        '--verbose'
                    ],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE
                )
                consumer_processes.append(consumer)
            
            # 等待测试完成
            time.sleep(duration)
            
            # 终止进程
            for producer in producer_processes:
                if producer.poll() is None:
                    producer.terminate()
            
            for consumer in consumer_processes:
                if consumer.poll() is None:
                    consumer.terminate()
            
            # 等待监控线程结束
            monitor_thread.join()
            
            # 收集输出
            total_messages = 0
            total_errors = 0
            
            for producer in producer_processes:
                producer_out, producer_err = producer.communicate()
                for line in producer_out.decode().split('\n'):
                    if 'Total messages sent:' in line:
                        total_messages += int(line.split(':')[1].strip())
            
            for consumer in consumer_processes:
                consumer_out, consumer_err = consumer.communicate()
                for line in consumer_out.decode().split('\n'):
                    if 'Total messages received:' in line:
                        received = int(line.split(':')[1].strip())
                        total_messages += received
                    if 'Error:' in line:
                        total_errors += 1
            
            # 计算结果
            throughput = total_messages / duration  # msg/s
            error_rate = (total_errors / total_messages * 100) if total_messages > 0 else 0
            
            self.results['concurrency_levels'].append(f"{producers}:{consumers}")
            self.results['throughput'].append(throughput)
            self.results['error_rate'].append(error_rate)
            
            print(f"    Throughput: {throughput:.2f} msg/s")
            print(f"    Error rate: {error_rate:.4f}%")
        
        return self.results
    
    def _monitor_resources(self, duration):
        """监控资源使用情况"""
        cpu_usage = []
        memory_usage = []
        
        start_time = time.time()
        while time.time() - start_time < duration:
            # 获取CPU使用率
            cpu_percent = psutil.cpu_percent(interval=1)
            cpu_usage.append(cpu_percent)
            
            # 获取内存使用情况
            memory = psutil.virtual_memory()
            memory_usage.append(memory.used / (1024 * 1024))  # MB
        
        # 计算平均值
        avg_cpu = statistics.mean(cpu_usage) if cpu_usage else 0
        avg_memory = statistics.mean(memory_usage) if memory_usage else 0
        
        self.results['cpu_usage'].append(avg_cpu)
        self.results['memory_usage'].append(avg_memory)
    
    def save_results(self, filename):
        with open(filename, 'w') as f:
            json.dump(self.results, f, indent=2)

def main():
    parser = argparse.ArgumentParser(description='Concurrency test for cross-platform shared memory')
    parser.add_argument('--producer', required=True, help='Producer command')
    parser.add_argument('--consumer', required=True, help='Consumer command')
    parser.add_argument('--name', required=True, help='Test name')
    parser.add_argument('--duration', type=int, default=300, help='Test duration in seconds')
    parser.add_argument('--output', help='Output file for results')
    
    args = parser.parse_args()
    
    # 定义测试的并发级别 (生产者:消费者)
    concurrency_levels = [(1, 1), (5, 5), (10, 10)]
    
    test = ConcurrencyTest(args.producer, args.consumer, args.name)
    results = test.run_test(concurrency_levels, args.duration)
    
    if args.output:
        test.save_results(args.output)
        print(f"Results saved to {args.output}")
    
    # 打印摘要
    print("\nConcurrency Summary:")
    print("Producers:Consumers | Throughput (msg/s) | Error Rate (%) | CPU Usage (%) | Memory Usage (MB)")
    print("---------------------|-------------------|---------------|---------------|------------------")
    for i, level in enumerate(results['concurrency_levels']):
        print(f"{level:19} | {results['throughput'][i]:17.2f} | {results['error_rate'][i]:13.4f} | {results['cpu_usage'][i]:13.2f} | {results['memory_usage'][i]:16.2f}")

if __name__ == "__main__":
    main()
```

---

### 2. 长时间稳定性测试

#### 测试目的
验证系统在长时间运行下的稳定性和可靠性。

#### 测试配置
- **测试时长**: 1小时, 8小时, 24小时
- **消息大小**: 1KB
- **消息频率**: 100 msg/s
- **测量指标**: 内存泄漏、崩溃次数、性能变化

#### 测试步骤
1. 启动生产者和消费者进程
2. 运行指定时长
3. 定期记录性能指标
4. 监控内存使用情况，检测内存泄漏
5. 记录任何崩溃或异常情况
6. 分析性能随时间的变化
7. 重复测试所有平台组合和测试时长

#### 预期结果
- 无内存泄漏
- 无崩溃或异常终止
- 性能保持稳定，无明显下降

#### 测试脚本示例
```python
#!/usr/bin/env python3
# stability_test.py - 长时间稳定性测试脚本

import subprocess
import time
import threading
import argparse
import json
import os
import psutil
from datetime import datetime

class StabilityTest:
    def __init__(self, producer_cmd, consumer_cmd, test_name):
        self.producer_cmd = producer_cmd
        self.consumer_cmd = consumer_cmd
        self.test_name = test_name
        self.results = {
            'test_name': test_name,
            'timestamp': datetime.now().isoformat(),
            'test_durations': [],
            'memory_leak': [],
            'crashes': [],
            'performance_degradation': []
        }
    
    def run_test(self, test_durations):
        print(f"Running stability test: {self.test_name}")
        
        for duration in test_durations:
            print(f"  Testing for {duration} hours")
            duration_seconds = duration * 3600
            
            # 启动监控线程
            monitor_thread = threading.Thread(target=self._monitor_stability, args=(duration_seconds,))
            monitor_thread.start()
            
            # 启动生产者
            producer = subprocess.Popen(
                self.producer_cmd.split() + [
                    '--channel', 'test_stability',
                    '--size', '1024',
                    '--duration', str(duration_seconds),
                    '--interval', '10'  # 100 msg/s
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE
            )
            
            # 等待生产者初始化
            time.sleep(1)
            
            # 启动消费者
            consumer = subprocess.Popen(
                self.consumer_cmd.split() + [
                    '--channel', 'test_stability',
                    '--duration', str(duration_seconds),
                    '--verbose'
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE
            )
            
            # 等待测试完成
            time.sleep(duration_seconds)
            
            # 检查进程状态
            producer_crashed = producer.poll() is not None and producer.returncode != 0
            consumer_crashed = consumer.poll() is not None and consumer.returncode != 0
            
            # 终止进程
            if producer.poll() is None:
                producer.terminate()
            if consumer.poll() is None:
                consumer.terminate()
            
            # 等待监控线程结束
            monitor_thread.join()
            
            # 收集输出
            producer_out, producer_err = producer.communicate()
            consumer_out, consumer_err = consumer.communicate()
            
            # 分析结果
            memory_leak = self._analyze_memory_leak()
            crashes = 1 if producer_crashed or consumer_crashed else 0
            performance_degradation = self._analyze_performance_degradation()
            
            self.results['test_durations'].append(duration)
            self.results['memory_leak'].append(memory_leak)
            self.results['crashes'].append(crashes)
            self.results['performance_degradation'].append(performance_degradation)
            
            print(f"    Memory leak: {memory_leak:.2f} MB/hour")
            print(f"    Crashes: {crashes}")
            print(f"    Performance degradation: {performance_degradation:.2f}%")
        
        return self.results
    
    def _monitor_stability(self, duration):
        """监控稳定性指标"""
        self.memory_samples = []
        self.throughput_samples = []
        
        start_time = time.time()
        sample_interval = 60  # 每分钟采样一次
        
        while time.time() - start_time < duration:
            # 获取内存使用情况
            memory = psutil.virtual_memory()
            self.memory_samples.append(memory.used / (1024 * 1024))  # MB
            
            # 计算吞吐量 (简化版)
            # 在实际实现中，需要从生产者/消费者输出中获取
            self.throughput_samples.append(100)  # 假设100 msg/s
            
            time.sleep(sample_interval)
    
    def _analyze_memory_leak(self):
        """分析内存泄漏"""
        if len(self.memory_samples) < 2:
            return 0.0
        
        # 计算内存增长速率 (MB/hour)
        start_memory = self.memory_samples[0]
        end_memory = self.memory_samples[-1]
        duration_hours = len(self.memory_samples) / 60  # 假设每分钟采样一次
        
        memory_growth = end_memory - start_memory
        leak_rate = memory_growth / duration_hours if duration_hours > 0 else 0
        
        return leak_rate
    
    def _analyze_performance_degradation(self):
        """分析性能下降"""
        if len(self.throughput_samples) < 10:
            return 0.0
        
        # 比较开始和结束的吞吐量
        start_throughput = statistics.mean(self.throughput_samples[:10])
        end_throughput = statistics.mean(self.throughput_samples[-10:])
        
        if start_throughput > 0:
            degradation = (1 - end_throughput / start_throughput) * 100
        else:
            degradation = 0.0
        
        return degradation
    
    def save_results(self, filename):
        with open(filename, 'w') as f:
            json.dump(self.results, f, indent=2)

def main():
    parser = argparse.ArgumentParser(description='Stability test for cross-platform shared memory')
    parser.add_argument('--producer', required=True, help='Producer command')
    parser.add_argument('--consumer', required=True, help='Consumer command')
    parser.add_argument('--name', required=True, help='Test name')
    parser.add_argument('--output', help='Output file for results')
    
    args = parser.parse_args()
    
    # 定义测试的时长 (小时)
    test_durations = [1, 8, 24]
    
    test = StabilityTest(args.producer, args.consumer, args.name)
    results = test.run_test(test_durations)
    
    if args.output:
        test.save_results(args.output)
        print(f"Results saved to {args.output}")
    
    # 打印摘要
    print("\nStability Summary:")
    print("Duration (hours) | Memory Leak (MB/hour) | Crashes | Performance Degradation (%)")
    print("-----------------|----------------------|---------|---------------------------")
    for i, duration in enumerate(results['test_durations']):
        print(f"{duration:15d} | {results['memory_leak'][i]:20.2f} | {results['crashes'][i]:7d} | {results['performance_degradation'][i]:25.2f}")

if __name__ == "__main__":
    main()
```

---

### 3. 极限测试

#### 测试目的
验证系统在极端条件下的行为和恢复能力。

#### 测试配置
- **测试场景**: 
  - 极高消息频率 (10,000+ msg/s)
  - 极大消息 (100MB+)
  - 极限并发 (50+ 进程)
  - 资源耗尽 (内存、CPU)
- **测试时长**: 5分钟
- **测量指标**: 系统行为、恢复能力、错误处理

#### 测试步骤
1. 设置极端测试条件
2. 启动生产者和消费者进程
3. 运行5分钟，记录系统行为
4. 监控系统资源使用情况
5. 记录任何错误、崩溃或异常行为
6. 测试系统恢复能力
7. 重复测试所有平台组合和测试场景

#### 预期结果
- 系统应优雅处理极端条件
- 不应导致系统崩溃或不稳定
- 应有适当的错误处理和恢复机制

#### 测试脚本示例
```python
#!/usr/bin/env python3
# extreme_test.py - 极限测试脚本

import subprocess
import time
import threading
import argparse
import json
import os
import psutil
import signal
from datetime import datetime

class ExtremeTest:
    def __init__(self, producer_cmd, consumer_cmd, test_name):
        self.producer_cmd = producer_cmd
        self.consumer_cmd = consumer_cmd
        self.test_name = test_name
        self.results = {
            'test_name': test_name,
            'timestamp': datetime.now().isoformat(),
            'test_scenarios': [],
            'system_behavior': [],
            'recovery_ability': [],
            'error_handling': []
        }
    
    def run_test(self, test_scenarios, duration=300):
        print(f"Running extreme test: {self.test_name}")
        
        for scenario in test_scenarios:
            print(f"  Testing scenario: {scenario['name']}")
            
            # 启动监控线程
            monitor_thread = threading.Thread(target=self._monitor_extreme, args=(duration,))
            monitor_thread.start()
            
            # 根据场景设置参数
            producer_args = self.producer_cmd.split() + [
                '--channel', 'test_extreme',
                '--duration', str(duration)
            ]
            
            consumer_args = self.consumer_cmd.split() + [
                '--channel', 'test_extreme',
                '--duration', str(duration)
            ]
            
            # 应用场景特定参数
            if 'message_rate' in scenario:
                interval = 1000 / scenario['message_rate']  # 转换为毫秒
                producer_args.extend(['--interval', str(int(interval))])
            
            if 'message_size' in scenario:
                producer_args.extend(['--size', str(scenario['message_size'])])
            
            if 'concurrent_producers' in scenario:
                # 启动多个生产者
                producer_processes = []
                for i in range(scenario['concurrent_producers']):
                    args = producer_args + ['--channel', f'test_extreme_{i}']
                    producer = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                    producer_processes.append(producer)
            else:
                # 启动单个生产者
                producer = subprocess.Popen(producer_args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                producer_processes = [producer]
            
            # 等待生产者初始化
            time.sleep(1)
            
            # 启动消费者
            if 'concurrent_consumers' in scenario:
                # 启动多个消费者
                consumer_processes = []
                for i in range(scenario['concurrent_consumers']):
                    args = consumer_args + ['--channel', f'test_extreme_{i % scenario["concurrent_producers"]}']
                    consumer = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                    consumer_processes.append(consumer)
            else:
                # 启动单个消费者
                consumer = subprocess.Popen(consumer_args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                consumer_processes = [consumer]
            
            # 等待测试完成
            time.sleep(duration)
            
            # 检查进程状态
            producer_crashed = any(p.poll() is not None and p.returncode != 0 for p in producer_processes)
            consumer_crashed = any(c.poll() is not None and c.returncode != 0 for c in consumer_processes)
            
            # 终止进程
            for producer in producer_processes:
                if producer.poll() is None:
                    producer.terminate()
            
            for consumer in consumer_processes:
                if consumer.poll() is None:
                    consumer.terminate()
            
            # 等待监控线程结束
            monitor_thread.join()
            
            # 收集输出
            all_output = ""
            for producer in producer_processes:
                producer_out, producer_err = producer.communicate()
                all_output += producer_out.decode() + producer_err.decode()
            
            for consumer in consumer_processes:
                consumer_out, consumer_err = consumer.communicate()
                all_output += consumer_out.decode() + consumer_err.decode()
            
            # 分析结果
            system_behavior = self._analyze_system_behavior(all_output)
            recovery_ability = self._analyze_recovery_ability(producer_crashed, consumer_crashed)
            error_handling = self._analyze_error_handling(all_output)
            
            self.results['test_scenarios'].append(scenario['name'])
            self.results['system_behavior'].append(system_behavior)
            self.results['recovery_ability'].append(recovery_ability)
            self.results['error_handling'].append(error_handling)
            
            print(f"    System behavior: {system_behavior}")
            print(f"    Recovery ability: {recovery_ability}")
            print(f"    Error handling: {error_handling}")
            
            # 等待系统恢复
            time.sleep(10)
        
        return self.results
    
    def _monitor_extreme(self, duration):
        """监控极端条件下的系统状态"""
        self.cpu_samples = []
        self.memory_samples = []
        self.system_stable = True
        
        start_time = time.time()
        sample_interval = 5  # 每5秒采样一次
        
        while time.time() - start_time < duration and self.system_stable:
            # 获取CPU使用率
            cpu_percent = psutil.cpu_percent(interval=1)
            self.cpu_samples.append(cpu_percent)
            
            # 获取内存使用情况
            memory = psutil.virtual_memory()
            self.memory_samples.append(memory.used / (1024 * 1024))  # MB
            
            # 检查系统是否过载
            if cpu_percent > 95 or memory.percent > 95:
                print(f"Warning: System under extreme load (CPU: {cpu_percent}%, Memory: {memory.percent}%)")
                # 在实际实现中，可能需要采取一些措施来防止系统崩溃
            
            time.sleep(sample_interval)
    
    def _analyze_system_behavior(self, output):
        """分析系统行为"""
        if "crash" in output.lower() or "segmentation fault" in output.lower():
            return "Crash"
        elif "error" in output.lower() and "timeout" in output.lower():
            return "Timeout errors"
        elif "error" in output.lower():
            return "Error-prone"
        else:
            return "Stable"
    
    def _analyze_recovery_ability(self, producer_crashed, consumer_crashed):
        """分析恢复能力"""
        if producer_crashed or consumer_crashed:
            return "Poor"
        else:
            return "Good"
    
    def _analyze_error_handling(self, output):
        """分析错误处理"""
        error_count = output.lower().count("error")
        
        if error_count == 0:
            return "Excellent"
        elif error_count < 10:
            return "Good"
        elif error_count < 50:
            return "Fair"
        else:
            return "Poor"
    
    def save_results(self, filename):
        with open(filename, 'w') as f:
            json.dump(self.results, f, indent=2)

def main():
    parser = argparse.ArgumentParser(description='Extreme test for cross-platform shared memory')
    parser.add_argument('--producer', required=True, help='Producer command')
    parser.add_argument('--consumer', required=True, help='Consumer command')
    parser.add_argument('--name', required=True, help='Test name')
    parser.add_argument('--duration', type=int, default=300, help='Test duration in seconds')
    parser.add_argument('--output', help='Output file for results')
    
    args = parser.parse_args()
    
    # 定义测试场景
    test_scenarios = [
        {
            'name': 'High message rate',
            'message_rate': 10000  # 10,000 msg/s
        },
        {
            'name': 'Large message size',
            'message_size': 100 * 1024 * 1024  # 100MB
        },
        {
            'name': 'High concurrency',
            'concurrent_producers': 25,
            'concurrent_consumers': 25
        },
        {
            'name': 'Combined extreme',
            'message_rate': 5000,
            'message_size': 10 * 1024 * 1024,  # 10MB
            'concurrent_producers': 10,
            'concurrent_consumers': 10
        }
    ]
    
    test = ExtremeTest(args.producer, args.consumer, args.name)
    results = test.run_test(test_scenarios, args.duration)
    
    if args.output:
        test.save_results(args.output)
        print(f"Results saved to {args.output}")
    
    # 打印摘要
    print("\nExtreme Test Summary:")
    print("Scenario | System Behavior | Recovery Ability | Error Handling")
    print("----------|------------------|------------------|---------------")
    for i, scenario in enumerate(results['test_scenarios']):
        print(f"{scenario:9} | {results['system_behavior'][i]:16} | {results['recovery_ability'][i]:16} | {results['error_handling'][i]:13}")

if __name__ == "__main__":
    main()
```

---

## 📊 测试执行计划

### 阶段1: 性能基准测试 (2-3天)

1. **吞吐量测试**
   - 执行所有平台组合的吞吐量测试
   - 测试不同消息大小的吞吐量
   - 记录和分析结果

2. **延迟测试**
   - 执行所有平台组合的延迟测试
   - 测试不同消息大小的延迟
   - 记录和分析结果

3. **带宽测试**
   - 执行所有平台组合的带宽测试
   - 测试不同数据块大小的带宽
   - 记录和分析结果

### 阶段2: 压力测试 (3-4天)

1. **高并发测试**
   - 执行所有平台组合的高并发测试
   - 测试不同并发级别的系统行为
   - 记录和分析结果

2. **长时间稳定性测试**
   - 执行所有平台组合的稳定性测试
   - 测试不同时长的系统稳定性
   - 记录和分析结果

3. **极限测试**
   - 执行所有平台组合的极限测试
   - 测试不同极端条件下的系统行为
   - 记录和分析结果

### 阶段3: 结果分析和报告 (1-2天)

1. **数据分析**
   - 分析性能测试结果
   - 识别性能瓶颈和限制因素
   - 比较不同平台组合的性能差异

2. **报告编写**
   - 编写详细的测试报告
   - 包括测试方法、结果、分析和建议
   - 提供性能优化建议

## 📈 预期测试结果

### 性能基准

| 平台组合 | 小消息吞吐量 (msg/s) | 大消息带宽 (MB/s) | 平均延迟 (μs) |
|----------|---------------------|-------------------|---------------|
| MinGW → MinGW | >120,000 | >1000 | <100 |
| MinGW → Cygwin | >100,000 | >800 | <150 |
| MinGW → 原生Windows | >110,000 | >900 | <120 |
| Cygwin → MinGW | >95,000 | >750 | <180 |
| Cygwin → Cygwin | >90,000 | >700 | <200 |
| Cygwin → 原生Windows | >92,000 | >720 | <190 |
| 原生Windows → MinGW | >115,000 | >950 | <110 |
| 原生Windows → Cygwin | >105,000 | >850 | <140 |
| 原生Windows → 原生Windows | >125,000 | >1100 | <90 |

### 压力测试预期

| 测试类型 | 预期结果 |
|----------|----------|
| 高并发测试 | 低并发下稳定，高并发下可能出现性能下降但应保持稳定 |
| 长时间稳定性测试 | 无内存泄漏，无崩溃，性能保持稳定 |
| 极限测试 | 系统应优雅处理极端条件，有适当的错误处理和恢复机制 |

## 📝 结论和建议

### 结论
通过性能和压力测试，我们可以全面评估MinGW、原生Windows和Cygwin环境下共享内存的性能和稳定性。这些测试将帮助我们：

1. 建立不同平台组合的性能基准
2. 识别性能瓶颈和限制因素
3. 验证系统在高负载和长时间运行下的稳定性
4. 评估系统在极端条件下的行为和恢复能力

### 建议
基于测试结果，我们可能需要：

1. **性能优化**: 针对性能瓶颈进行优化
2. **稳定性增强**: 加强系统的稳定性和错误处理能力
3. **资源管理**: 优化资源使用，减少内存泄漏
4. **并发处理**: 改进高并发情况下的系统行为

### 后续工作
1. **持续测试**: 定期进行性能和压力测试，监控系统变化
2. **自动化测试**: 开发更完善的自动化测试框架，提高测试效率
3. **性能监控**: 实现性能监控系统，实时监控系统性能
4. **优化迭代**: 基于测试结果进行持续的优化和改进

---

通过这些性能和压力测试，我们可以全面评估MinGW、原生Windows和Cygwin环境下共享内存的性能和稳定性，确保系统在各种条件下的可靠性和性能表现。