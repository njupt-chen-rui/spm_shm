# POSIX (Linux) 并发/多进程压力测试运行计划

本文档描述如何在 POSIX（Linux）环境下构建并运行仓库内的并发/多进程压力测试，确保可以复现和调查共享内存实现的行为。
它专门针对仓库中的测试实现与构建系统，参考源码：
- 实现文件：[`src/spm_ip_shm.c:1`](src/spm_ip_shm.c:1)
- 并发测试：[`tests/test_spm_ip_concurrent.c:1`](tests/test_spm_ip_concurrent.c:1)
- 构建（CMake）：[`CMakeLists.txt:1`](CMakeLists.txt:1)

目录
- 前提条件
- 构建步骤
- 运行测试（ctest 与 直接运行）
- 多进程启动示例（bash 脚本 / fork 模拟）
- 清理步骤
- 常见问题与排查
- 在 CI（示例：GitHub Actions）中运行
- 参考（源码链接）

-------------------------------------------------------------------------
前提条件（环境与权限）
-------------------------------------------------------------------------
1) 操作系统
- 任意现代 Linux 发行版（例如 Ubuntu、Debian、Fedora、CentOS）。
- 内核版本建议 >= 4.4（推荐 4.9+ 或更高以获得更稳定的 futex/共享内存行为）。

2) 必需软件包（安装示例以 Debian/Ubuntu 为例）
- build-essential（gcc/clang、make）
- cmake
- libpthread（通常由系统提供）
- pkg-config（若项目使用）
安装命令示例：
apt-get update && apt-get install -y build-essential cmake pkg-config

3) 可选但推荐的调试工具
- valgrind（内存/并发检查）
- strace / ltrace（系统调用跟踪）
- perf（性能剖析）
安装示例：
apt-get install -y valgrind strace perf

4) 权限和 /dev/shm
- POSIX 共享内存通常在 /dev/shm（tmpfs）下实现，确保 /dev/shm 已挂载：
  - 检查：mount | grep /dev/shm 或 df -h /dev/shm
- 如果 /dev/shm 未挂载或空间不足，可临时以 root 重新挂载：
  - mount -t tmpfs -o rw,nosuid,nodev tmpfs /dev/shm
  - 或调整大小：mount -o remount,size=2G /dev/shm

5) ulimit（进程/文件限制）
- 推荐调整（根据测试规模）：
  - ulimit -n 65536    # 最大打开文件数
  - ulimit -u 4096     # 最大用户进程数
  - ulimit -l unlimited # 锁定内存
  - ulimit -s 8192     # 线程栈大小（若多线程测试使用大量栈）
- 临时设置示例（Bash）：
  - ulimit -n 65536 && ulimit -u 4096

6) 内核参数（可选）
- futex 与 pthread 相关通常可工作，但在极端并发下可能需要调整：
  - 增大 vm.max_map_count（大量 mmap 时）
  - sysctl -w vm.max_map_count=262144
- 如果使用 System V 共享内存（本仓库为 POSIX，但仅作提醒）：
  - kernel.shmmax、kernel.shmall

-------------------------------------------------------------------------
构建步骤（POSIX）
-------------------------------------------------------------------------
假设在仓库根目录（包含 `CMakeLists.txt`）执行。
1) 建议的构建目录：
mkdir -p build
cd build

2) 生成 Makefile（示例使用 Unix Makefiles）
cmake -G "Unix Makefiles" ..

3) 构建
make -j$(nproc)

4) 快速一行命令（在仓库根目录内）：
mkdir -p build && cd build && cmake -G "Unix Makefiles" .. && make -j$(nproc)

5) 备注
- 如果 CMakeLists 需要特殊选项（例如指定编译器或禁用 Windows 专有代码），可通过 -D 参数传入：
  - cmake -DCMAKE_C_COMPILER=gcc -DCMAKE_BUILD_TYPE=RelWithDebInfo ..

-------------------------------------------------------------------------
如何运行测试
-------------------------------------------------------------------------
本项目包含 CTest 测试条目与可单独运行的测试可执行文件。下面给出两种常用运行方式。

1) 使用 ctest（推荐，可集成输出/过滤）
- 从仓库根目录（或构建目录）运行（完整示例）：
cmake -S . -B build && cmake --build build && cd build && ctest -V -R SpmIpShmConcurrentTest --output-on-failure
- 说明：
  - -V 打印详细信息
  - -R 后跟 regex，匹配测试名称（上例假设 CTest 名称包含 SpmIpShmConcurrentTest）
  - --output-on-failure 在测试失败时显示 stdout/stderr

2) 直接运行可执行文件（如果 CMake 构建会生成测试二进制）
- 查找生成的测试可执行文件（常见路径： build/ 或 build/bin/）
- 示例（假设可执行名为 spm_ip_concurrent_test）：
  - ./build/spm_ip_concurrent_test --iterations 1000 --children 8
- 如果生成在当前目录下：
  - ./spm_ip_concurrent_test --iterations 1000 --children 8
- 注意：Windows示例（如 ./win_build/Debug/spm_ip_concurrent_test.exe）在 POSIX 下无效，应使用 POSIX 可执行路径。

3) 常用运行参数说明（依赖测试实现）
- iterations: 每个子进程/线程执行的循环次数（示例参数名，具体请参阅测试源码）
- children/clients: 并发子进程数量
- seed/log-level: 随机种子与日志等级（如测试支持）
- 在不确定参数名时，使用 --help 或查看测试源码：[`tests/test_spm_ip_concurrent.c:1`](tests/test_spm_ip_concurrent.c:1)

-------------------------------------------------------------------------
多进程启动示例（bash 脚本 / fork 模拟）
-------------------------------------------------------------------------
以下示例假设生成了可执行文件 `spm_ip_concurrent_test`，并且它接受参数：--iterations N --child-id i（或 --children）。
请根据实际测试的参数名调整脚本。

1) 简单并发子进程批量启动（背景进程）
#!/bin/bash
set -euo pipefail
TEST_BIN=./build/spm_ip_concurrent_test
ITER=10000
CHILDREN=16
PIDS=()
for ((i=0;i<CHILDREN;i++)); do
  "$TEST_BIN" --iterations "$ITER" --child-id "$i" &
  PIDS+=($!)
done
# 等待并打印退出码
for pid in "${PIDS[@]}"; do
  wait "$pid" || echo "子进程 $pid 非零退出"
done
echo "所有子进程完成"

2) 使用 xargs/parallel 启动（节省 shell 资源）
seq 0 $((CHILDREN-1)) | xargs -P "$CHILDREN" -I{} "$TEST_BIN" --iterations "$ITER" --child-id {}

3) 以 fork 循环在单脚本内启动（示例）
for i in $(seq 0 $((CHILDREN-1))); do
  if fork >/dev/null 2>&1; then :; fi
done
# 以上仅示意，推荐使用 & 背景方式或 xargs -P

4) 分布式/进阶：使用 tmux/screen 或 systemd-run 管理多个进程，方便日志收集。

5) 传参注意
- 有些测试将 child id 用于生成不同的共享内存名称或日志文件，确保每个子进程传入唯一 id（参阅测试源码）。
- 若测试通过环境变量控制行为，也可通过 env VAR=value ./test 命令传入。

-------------------------------------------------------------------------
清理步骤（共享内存与遗留进程）
-------------------------------------------------------------------------
1) 解除并删除 POSIX 共享内存对象
- 如果测试使用 shm_open("name", ...) 创建共享内存，确保在测试结束或崩溃时调用 shm_unlink("name")。
- 手动清理（示例）：
  - ls /dev/shm | grep spm_ip
  - rm -f /dev/shm/<name>    # 仅在确认后使用（小心）
- 更安全的做法：在测试源码中或 wrapper 脚本里显式调用 unlink 接口。

2) 检查并杀死遗留进程
- 查找残留的测试进程：
  - pgrep -f spm_ip_concurrent_test
  - ps aux | grep spm_ip_concurrent_test
- 终止建议（先尝试温和信号）：
  - pkill -f spm_ip_concurrent_test
  - sleep 2
  - pkill -9 -f spm_ip_concurrent_test

3) 清理文件描述符与临时目录
- 如果测试创建了临时文件或 sockets，删除相应文件（参阅测试日志）。

-------------------------------------------------------------------------
常见问题与排查（Troubleshooting）
-------------------------------------------------------------------------
1) 权限不足 / EACCES / EPERM
- 发生场景：shm_open 创建失败、mmap 权限错误、fcntl 操作失败。
- 检查并解决：
  - 确认当前用户对 /dev/shm 有写权限（通常为 1777）。
  - 以 root 运行测试以判断是否为权限问题（仅用于排查）。

2) /dev/shm 未挂载或空间不够
- 检查：df -h /dev/shm
- 若空间不足，调整 tmpfs 大小或减小测试使用的内存。

3) 找不到符号/链接错误（编译/链接阶段）
- 常见错误示例：未找到 pthread、librt 或其他库的链接错误。
- 解决办法：
  - 确认编译器和链接器命令包含 -pthread 或 -lpthread（CMake 通常处理）。
  - 在老系统上，POSIX shared memory 可能需要 -lrt：link with -lrt。

4) 竞争/死锁/挂起（并发测试特有）
- 排查手段：
  - 使用 strace -f ./test ... 跟踪阻塞在系统调用的线程/进程。
  - 使用 gdb attach 到挂起进程，查看线程/堆栈（thread apply all bt）。
  - 使用 perf top / perf record 分析热点。
- 常见原因：
  - 共享互斥体/条件变量未正确设置 pshared（pthread_mutexattr_setpshared、pthread_condattr_setpshared）。
  - 使用匿名 mmap 而不是 shm 导致子进程间不可见。

5) POSIX 与 Windows 差异（需注意）
- POSIX 使用 shm_open/shm_unlink，文件表现在 /dev/shm；Windows 使用 CreateFileMapping 等。
- POSIX 可以使用 pthread_condattr_setpshared(&attr, PTHREAD_PROCESS_SHARED) 使条件变量跨进程可用，Windows 则有不同同步原语。
- futex 是 Linux 的低层实现，行为在高并发下依赖内核版本与补丁。
- 信号与子进程结束处理（SIGCHLD）在 POSIX 环境下需要恰当处理以避免僵尸进程。

6) 日志/输出不足以排查
- 推荐在测试中增加尽可能多的可选调试输出和 --verbose 参数。
- 将每个子进程的输出重定向到单独日志文件：./test --child-id i ... > logs/child_i.log 2>&1

-------------------------------------------------------------------------
CI（在 GitHub Actions 中运行示例）
-------------------------------------------------------------------------
以下为一个最小的 GitHub Actions job 片段，运行在 Ubuntu-latest 上。
- name: CI - Build and run POSIX concurrent test
  runs-on: ubuntu-latest
  steps:
    - uses: actions/checkout@v4
    - name: Install deps
      run: sudo apt-get update && sudo apt-get install -y build-essential cmake
    - name: Build
      run: mkdir -p build && cd build && cmake -G "Unix Makefiles" .. && make -j2
    - name: Run tests (ctest)
      run: cd build && ctest -V -R SpmIpShmConcurrentTest --output-on-failure

备注：
- 如果 CI 容器对 /dev/shm 大小有限制，可在 job 前添加步骤调整（需要有权限）或在容器中使用其他路径并修改测试来使用文件映射。

-------------------------------------------------------------------------
调试工具与命令快速参考
-------------------------------------------------------------------------
- 查看共享内存对象（POSIX 通常在 /dev/shm）：
  - ls -l /dev/shm
- 查找 shm_open/ shm_unlink 调用位置：
  - grep -R "shm_open" -n .
- 跟踪系统调用（含子进程）：
  - strace -f -o strace.out ./build/spm_ip_concurrent_test --iterations 1000
- 内存/并发检测：
  - valgrind --tool=helgrind ./build/spm_ip_concurrent_test --iterations 1000
- 分析挂起：
  - gdb -p <pid>    # 结合 thread apply all bt

-------------------------------------------------------------------------
其他建议与实践
-------------------------------------------------------------------------
- 在测试中增加守护/清理钩子（atexit、signal handlers）以保证崩溃时也尝试 unlink。
- 为并发测试准备稳定的基线：先在较小的 children/iterations 下验证，然后再扩大规模。
- 如果测试依赖时间或 CPU，使用 taskset/nice 控制 CPU 亲和性与优先级，减少其它系统活动的干扰：
  - taskset -c 0-3 ./build/spm_ip_concurrent_test ...

-------------------------------------------------------------------------
参考（仓库内相关源码 / 测试）
-------------------------------------------------------------------------
- 实现：[`src/spm_ip_shm.c:1`](src/spm_ip_shm.c:1)
- 并发测试：[`tests/test_spm_ip_concurrent.c:1`](tests/test_spm_ip_concurrent.c:1)
- 构建：[`CMakeLists.txt:1`](CMakeLists.txt:1)

-------------------------------------------------------------------------
文档历史（维护记录）
-------------------------------------------------------------------------
- 2025-09-24 初始版本，包含 POSIX 构建/运行/排查指南，供在 Linux CI 与本地环境运行并发测试使用。

-------------------------------------------------------------------------
版权与许可证
-------------------------------------------------------------------------
本文档遵循仓库主 LICENSE（请参见项目根目录的 LICENSE 文件）。

-------------------------------------------------------------------------
附录：示例一键运行脚本（完整）
-------------------------------------------------------------------------
#!/bin/bash
set -euo pipefail
# 在仓库根目录运行
mkdir -p build
cd build
cmake -G "Unix Makefiles" ..
make -j$(nproc)
# 运行 16 个子进程，每个迭代 10000 次
TEST_BIN=./spm_ip_concurrent_test
ITER=10000
CHILDREN=16
mkdir -p ../logs
for i in $(seq 0 $((CHILDREN-1))); do
  "$TEST_BIN" --iterations "$ITER" --child-id "$i" > "../logs/child_${i}.log" 2>&1 &
done
wait
echo "完成：查看 ../logs/*.log"

-------------------------------------------------------------------------
结束语
-------------------------------------------------------------------------
本计划面向开发者与 CI 管道编写者，覆盖从环境准备、构建、运行、调试到 CI 集成的完整步骤。请根据本仓库的具体测试参数（参见测试源码：[`tests/test_spm_ip_concurrent.c:1`](tests/test_spm_ip_concurrent.c:1)）调整命令行参数与并发规模。

EOF