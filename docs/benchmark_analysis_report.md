# XPlatformSHM 基准测试深度分析报告

作者: Kilo Code
日期: 2025-09-29

执行摘要
本报告对 XPlatformSHM 项目的基准测试结果进行了全面深度分析，比较优化前（baseline）与优化后（subset）的性能表现。通过数据分析识别关键瓶颈并提出可落地的优化方案。

1. 基准测试结果概览
1.1 数据结构与文件
- baseline 目录：bench_results/baseline/（约 49 次运行结果）
- subset 目录：bench_results/subset/（约 48 次运行结果）
每次运行生成文件类型：
- .json：预期包含性能指标（但多数为 "Finished -"）
- .stdout：标准输出（约 400–444 字节）
- .stderr：错误/诊断输出（baseline ~1.07MB，subset ~4.6–5.0MB）
- .meta：运行元数据（键值对，约 178–184 字节）

1.2 关键指标比较摘要
下表源于 benches 分析脚本产生的 `bench_results/analysis_results.csv`：

| 指标 | baseline 均值 | subset 均值 | 相对变化 | p 值 |
|------|---------------:|------------:|---------:|------:|
| total_time_s | 1.14528 | 1.61767 | +41.25% | 0.05965 |
| cpu_user_s | 0.921224 | 1.23242 | +33.78% | 0.16628 |
| cpu_sys_s | 0.148763 | 0.260417 | +75.05% | 0.00033 |
| vmrss_before_kb | 3942.33 | 3831.83 | -2.80% | 0.00033 |
| vmrss_after_kb | 13633.9 | 13514.9 | -0.87% | 0.96834 |
| throughput_ops_per_s | 28535.5 | 10368 | -63.67% | 0.00033 |
| avg_latency_ns | 364199 | 494889 | +35.88% | 0.25458 |
| median_latency_ns | 106072 | 145334 | +37.02% | 0.11663 |
| p95_latency_ns | 201734 | 262540 | +30.14% | 0.15462 |
| p99_latency_ns | 345274 | 358744 | +3.90% | 0.79973 |
| max_latency_ns | 233849000 | 418240000 | +78.85% | 0.08664 |

错误率（解析失败）
- baseline: 1 / 49 ≈ 2.04%
- subset: 0 / 48 = 0%

2. 与预设目标的差距分析
由于仓库内未发现显式的性能目标或 SLA，本报告基于行业经验设定合理目标以评估差距：
- 吞吐量: ≥ 25000 ops/s
- 系统态 CPU 时间: ≤ 0.2 s
- 平均延迟: ≤ 400 μs
- 错误率: ≤ 1%

目标达成情况（简述）
- 吞吐量：baseline 达标（28535），subset 未达标（10368）
- 系统态 CPU：baseline 达标（0.149），subset 未达标（0.260）
- 平均延迟：baseline 达标（364199 ns = 364.199 μs），subset 未达标
- 错误率：subset 达标，baseline 略超

未达标指标优先级（建议）
1) 吞吐量（最高优先级）  
2) 系统态 CPU 时间（同为高优先级）  
3) 平均与尾延迟（中优先级）

3. 根本原因分析（摘要）
主要结论：性能退化主要由以下互相关联的因素导致：
- 全局锁在关键分配/注册路径上持有时间过长（串行化）
- 频繁的 metadata flush（msync/FlushViewOfFile）导致系统态开销增加
- free-list miss 回退到线性扫描，且在持锁期间执行，放大串行化影响
关键代码参见：
- 全局锁 / acquire_global_lock: [`src/spm_ip_shm.c`](src/spm_ip_shm.c:344)
- 分配路径 spm_ip_shm_allocate: [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1309)
- find_free_block（回退扫描）: [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1071)
- platform_flush 实现: [`src/spm_ip_shm_posix.c`](src/spm_ip_shm_posix.c:91), [`src/spm_ip_shm_win.c`](src/spm_ip_shm_win.c:85)

4. 可落地优化方案（已扩展：优化方案细化版）

本节将原先的摘要级优化方案扩展为可直接执行的工程方案文档。每项方案均包含：（1）具体技术路径与实现细节（含受影响文件/函数、伪代码与配置）；（2）验证与性能评估计划（含基准命令、采样指标与验收判定）；（3）实施工作量与时间估算；（4）预期提升的保守/最可能/乐观三档预测；（5）风险、兼容性与回退策略；（6）部署、监控与长期运维建议；（7）依赖与资源估算；（8）交付物清单。按短期→中期→长期排列，便于逐步落地。

4.1 方案 A（短期：批量化 metadata flush / 减少写放大）
1) 具体技术路径与实现细节
- 目标根因：减少频繁的 platform_flush（msync/FlushViewOfFile）导致的系统态 CPU 消耗与阻塞（参见证据：[`src/spm_ip_shm.c`](src/spm_ip_shm.c:522), [`src/spm_ip_shm_posix.c`](src/spm_ip_shm_posix.c:91)）。
- 实现步骤（代码级）：
  1. 在 metadata 管理模块添加 flush-batcher 结构（进程本地），例如新增类型：
     - 文件：[`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)
     - 伪代码：
       ```c
       typedef struct {
         atomic_int count;
         uint64_t first_ts_ms;
         struct flush_entry entries[BATCH_MAX];
         mutex_t lock;
       } flush_batcher_t;
       ```
  2. 在 register_sync_object()/update_metadata() 中替换直接调用 platform_flush(...) 的位置，改为：
     - 将待 flush 的 region 推入 flush_batcher，若 count >= batch_count 或 now - first_ts_ms >= batch_ms 则触发一次合并 flush（合并 contiguous region 并一次 msync/FlushViewOfFile）。
     - 受影响函数位置：[`src/spm_ip_shm.c`](src/spm_ip_shm.c:515-527), [`src/spm_ip_shm.c`](src/spm_ip_shm.c:682-691)（插入入队逻辑）。
  3. 增加后台触发器（可选）：
     - 简单实现：在每个进程启动时创建轻量线程/定时器负责按 batch_ms 定期触发 flush。
     - 或者在基准环境下用 event-loop 驱动（避免额外线程）。
- 需要新增/修改的接口与参数：
  - 新增运行时配置（环境变量或配置文件）：
    - SPM_BATCH_FLUSH_COUNT（默认 16，试验区间 8–128）
    - SPM_BATCH_FLUSH_MS（默认 5 ms，试验区间 1–50 ms）
    - SPM_BATCH_FLUSH_RANGE（entry|header|auto，默认 auto）
  - 修改点（示例）：
    - 替换：platform_flush(region, size) -> spm_batch_flush_enqueue(region, size)
    - 新增 API：spm_batch_flush_drain(force_bool)
- 理由与参数选取依据：
  - batch_count=16 与 batch_ms=5ms 在低延迟场景下能显著减少系统调用频率同时保持可见性窗口小于 10ms。
  - 试验区间覆盖从保守（8/1ms）到激进（128/50ms），便于 A/B 寻优。

2) 验证与性能评估计划
- 必跑基准场景（使用现有 harness）：
  - 命令样例：
    - python3 [`benchmarks/run_bench.py`](benchmarks/run_bench.py:110) --mode subset --outdir bench_results/subset_after_A --repeat 3
    - python3 [`benchmarks/generate_summary_quick.py`](benchmarks/generate_summary_quick.py:119) bench_results/subset_after_A
  - 场景：alloc_only / alloc_free / repeat_diff，线程数：1、4、8、16，object size：16、64、1024、16384。
- 采集指标（必需）：
  - throughput_ops_per_s, total_time_s, cpu_user_s, cpu_sys_s
  - p50/p95/p99 latency（avg_latency_ns 等）
  - flush 调用计数与延时（新增指标：batch_flush_count, avg_flush_latency_ms）
  - lock wait/hold time histogram（global_lock_hold_ms）
  - free-list miss 率（若可测）
- 验收判据（示例）：
  - 吞吐量提升 ≥ 20%（多数场景）
  - cpu_sys_s 降低 ≥ 10%
  - p95 延迟降低 ≥ 10% 或不恶化
- 对照实验：
  - A/B：在同一机器上交替运行 baseline、A1（batch_count=8）、A2（batch_count=16）、A3（batch_count=64）三组，repeat 3 次后计算均值与置换检验 p 值（参考统计脚本：[`scripts/analyze_bench_results.py`](scripts/analyze_bench_results.py:1)）。
- 结果分析脚本示例（简化）：
  - 使用现有 analyze 脚本读取 summary.csv 并计算 rel_change_pct 与 permutation test（3000 次）。

3) 实施工作量与时间估算
- 代码变更规模：修改文件约 1–3 个（主要在 [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)），新增 ~150–300 行代码（batcher、timer、配置解析）。
- 所需技能：C 并发、atomic/mutex、跨平台 flush 语义理解。
- 人日估算：
  - 设计与实现：1–2 人/天
  - 单元/集成测试：1–2 人/天
  - 基准验证与参数寻优：1–2 人/天
  - 总计（乐观）：3 人/天；（保守）：6 人/天

4) 预期提升与定量预测（基于 bench_results/analysis_results.csv）
- 基线关键信息：subset cpu_sys_s = 0.260417，throughput = 10368。
- 预估（保守 / 典型 / 乐观）：
  - CPU sys 时间减少：10% / 20% / 30% -> 0.234 / 0.208 / 0.182
  - 吞吐量提升：+10% / +30% / +50% -> 11405 / 13478 / 15552 ops/s
  - p95 延迟：-5% / -15% / -25%
- 估算依据：基于观察到的高比例系统态调用与 stderr 中的 flush 频次；若 flush 为系统调用主因，则批量化可近线性减少 syscalls。

5) 风险、兼容性与回退策略
- 风险：延迟 publish 导致其他进程短时间看不到新对象（可导致短暂失败/重试）。
  - 缓解：对关键路径保留强制 flush（例如在某些 API 调用上加入 flag flush_now）；默认保守配置以最小可见性窗口（batch_ms=5）。
- 风险：若 batch 实现有 bug，可能造成元数据不同步或持久性问题。
  - 缓解：增加自检（checksum 验证）和在测试阶段启用强一致性回退路径。
- 回退：通过配置（ENV）开关关闭 batch（SPM_BATCH_FLUSH=0），并强制 drain buffer。

6) 部署、监控与长期运维建议
- 分阶段部署：本地开发→测试环境（单机）→预发布（canary，10% 节点）→全量。
- 监控新增指标：
  - batch_flush_count, avg_batch_size, batch_drain_latency_ms
  - global_lock_hold_ms 分布
  - 基准核心指标（throughput, cpu_sys_s）
- 告警示例：
  - 如果 avg_batch_size < 2 且 cpu_sys_s 未下降，则回滚或升级 batch 参数。
- 持续验证周期：每次部署后 24/72 小时内运行 subset 基准并比对关键指标。

7) 依赖、先决条件与资源估算
- 依赖：无外部库依赖，只需修改库内部逻辑。
- 资源：额外内存极小（每进程几 KB），可忽略成本。

8) 成果产物与交付物清单
- PR/补丁：修改的代码文件与测试用例
- bench 结果：`bench_results/subset_after_A/summary.csv`，`bench_results/analysis_results_after_A.csv`
- 配置模版：示例 envvars 与 run 命令
- 验证脚本：基准运行与分析脚本（可放入 `benchmarks/ci/`）

9) 优先级与路线图
- 优先级：高（短期）
- 推荐时间线：实现并验证在 1 周内完成（含参数寻优）。

4.2 方案 B（中期：共享化的分离 free-lists 与类别位图）
1) 具体技术路径与实现细节
- 目标根因：避免 free-list miss 导致持锁期间线性扫描（见 [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1071)）。
- 核心改动：
  1. 在 metadata header 中新增 category_heads[] 与 category_bitmap（小表），用于记录每个 size-class 的共享 free-list 头部偏移。
     - 文件：[`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)（metadata 结构）、[`include/spm_ip_shm.h`](include/spm_ip_shm.h:1)（结构定义）
  2. 引入 per-category lightweight lock（例如 uint32_t bucket_lock），以 CAS/atomic 更新链表头（避免全局锁）。
  3. 修改 find_free_block 算法流程：
     - 先查进程本地 wrapper free-list（现有）
     - 若 miss，查 category_bitmap 定位可能有可用块的类别
     - 尝试使用 CAS pop 操作从共享 free-list 取出块（fast path）
     - 若 CAS 失败或链表为空，再退回更慢路径（全局锁 + linear scan）
  4. 在 deallocate 时快速 push 回共享 free-list，并更新 category_bitmap 原子位。
- 伪代码（核心 pop 操作）：
  ```c
  offset = atomic_load(&category_heads[class]);
  while (offset) {
    next = read_block_next(offset);
    if (atomic_compare_exchange(&category_heads[class], offset, next)) {
      return offset; // fast path success
    }
    offset = atomic_load(&category_heads[class]); // retry
  }
  // fallback: acquire global_lock and linear_scan
  ```
- 参数与配置：
  - size-class 数量：8/12/16（试验）
  - per-category lock striping：segment_lock_count 8–64
  - fallback threshold：若 CAS 重试次数 > N（例如 16）则切换到 global_lock

2) 验证与性能评估计划
- 基准场景与命令：
  - 运行矩阵：threads 4/8/16/32，object size 16/64/1024，场景：alloc_only, alloc_free, repeat_diff
  - 每个配置 repeat=5，收集 summary 并运行统计检验
- 采集指标：
  - free-list hit/miss 率（新增指标）
  - CAS 成功率、CAS 重试次数
  - throughput, p50/p95/p99 latency, cpu_user_s, cpu_sys_s
  - global_lock_wait_ms（应显著下降）
- 验收判据：
  - free-list 命中率提高至少 30%
  - 吞吐量提升 ≥ 100%（关键并发场景）
  - global_lock_hold_time 平均下降 ≥ 50%
- 对照实验：
  - Canary：在 subset 环境中对比 baseline、B1（8 classes）、B2（12 classes），每组 repeat 5 次，使用 permutation test 判断显著性。
- 分析工具：扩展 `scripts/analyze_bench_results.py` 输出 CAS 成功率与 free-list miss 率（示例 SQL/CSV 聚合脚本见 `benchmarks/ci/analysis_sqls/`）。

3) 实施工作量与时间估算
- 代码变更规模：
  - 修改文件：[`src/spm_ip_shm.c`](src/spm_ip_shm.c:1), [`include/spm_ip_shm.h`](include/spm_ip_shm.h:1), 可能修改 platform-specific 文件以确保 atomic 操作跨平台支持（POSIX/Windows）
  - 估计新增/修改行数：400–1200 行
- 所需技能：并发数据结构设计（lock-free/CAS）、共享内存一致性、跨平台 atomics
- 人日估算：
  - 设计与实现：5–10 人/天
  - 单元/集成测试：3–5 人/天
  - 压力测试与调优：3–5 人/天
  - 总计：11–20 人/天（保守）

4) 预期提升与定量预测
- 基线（subset）：throughput=10368, cpu_sys_s=0.260
- 预测（保守 / 典型 / 乐观）：
  - 吞吐量：+50% / +150% / +300% -> 15552 / 25920 / 41472 ops/s
  - global_lock_hold_time 平均：-30% / -60% / -90%
  - p95 延迟：-20% / -50% / -70%
- 估算依据：若 free-list miss 当前导致线性扫描占用全局锁时间的 30–60%，将其转为 lock-free/CAS fast path 可显著释放全局锁。

5) 风险、兼容性与回退策略
- 风险：metadata 布局变更导致旧进程不兼容。
  - 缓解：在 header 中添加 version/capabilities 字段，若发现旧进程则 fallback 到原逻辑（保持兼容）。
- 风险：CAS-based 实现出现 ABA/race 问题。
  - 缓解：使用版本化指针或 tagged pointer（低位作为 tag）避免 ABA。
- 回退：feature flag（运行时或编译期），若观察到异常行为快速回退到 global_lock 路径。

6) 部署、监控与长期运维建议
- 部署策略：分支实现→ 沙箱压力测试→ canary（10% 节点）→ 全量切换
- 监控新增项：
  - category_heads 长度分布、CAS 成功率、free-list hit ratio、global_lock_hold_ms
- 告警阈值：
  - 若 CAS 成功率 < 70% 或 free-list hit ratio 未提升则触发告警并回滚。

7) 依赖、先决条件与资源估算
- 需要支持原子 64-bit CAS 的环境（大多数 x86 已支持）；Windows/POSIX 均需测试。
- 若需更多内存以保存 category_heads，估计额外内存 < 1MB。
- 资源成本低至中（开发成本为主）。

8) 成果产物与交付清单
- PR/补丁（包含 metadata 版本兼容实现）
- bench 结果目录：`bench_results/subset_after_B/`
- 验证脚本、回退脚本与监控仪表盘模板（Grafana/Prometheus）
- 更新文档：接口变更说明与兼容策略

9) 优先级与路线图
- 优先级：中（在 A 验证后立即推进）
- 时间线：2–6 周（含完整验证）

4.3 方案 C（长期：细粒度并发、序列化发布与后台合并）
1) 具体技术路径与实现细节
- 目标根因：把全局锁限制为只在少数全局变更时使用；对读多写少的 registry 使用序列化发布（seqlock）；把小变更写入本地日志并后台合并以减少写放大与持锁时间。
- 核心改动点：
  1. 引入 seqlock/seqcounter（用于 name registry 与轻量 metadata 读取路径）：
     - 读流程：读 seq -> 读数据 -> 再读 seq，若 seq 变化则重试。
     - 写流程：seq++ (odd) -> 修改数据 -> seq++ (even)
  2. 本地 staging buffer 与后台合并线程：
     - 各进程将频繁小变更写入 per-process staging buffer（非持久），后台线程 batch 合并回共享 metadata（使用短持锁或 atomic batch update）。
  3. 大范围锁条带 / lock striping：
     - 将 global_lock 拆分为多个 stripe（例如 64/128），并保证锁序以避免死锁。
  4. 设计 journaling（可选）以确保崩溃恢复：
     - 写入小日志后异步合并到共享区，保证原子性与可恢复性。
- 受影响文件与函数：
  - [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)（核心改造）、[`include/spm_ip_shm.h`](include/spm_ip_shm.h:1)、POSIX/Windows 平台文件以保证同步原语的实现差异处理。
- 参数与配置：
  - stripe_count：64/128/256（依据 CPU cores）
  - staging_buffer_size_per_proc：64KB–1MB（默认 128KB）
  - seqlock_retry_limit：8–32（超出则退回 lock path）

2) 验证与性能评估计划
- 基准场景：
  - 大规模并发测试：threads 8/16/32/64，object sizes 16/64/1024，场景：repeat_diff/high-contention
  - 重复运行 repeat=5，并在各阶段收集采样
- 指标：
  - throughput, p50/p95/p99 latency, cpu_user_s/cpu_sys_s
  - seq contention（重试次数）、staging buffer drain latency、lock stripe contention
- 验收判据：
  - 吞吐量提升 ≥ 3x（并发场景）
  - p99 延迟显著下降 ≥ 50%
  - global_lock_hold_ms 平均接近 0（多数操作）
- 对照试验：
  - 分阶段打开 C 功能（seqlock、staging、striping）并分别验证增益与风险

3) 实施工作量与时间估算
- 代码变更规模：广泛改动，修改/新增文件 ~ 8–20 个，新增代码量 2000–8000 行
- 所需技能：高级并发算法、跨平台同步、故障恢复设计
- 人日估算：
  - 设计阶段：5–10 人/天
  - 实现阶段：10–30 人/天
  - 集成测试与压力测试：10–20 人/天
  - 总计：25–60 人/天（3–12 周）

4) 预期提升与定量预测
- 基线（subset）吞吐=10368
- 预测（保守 / 典型 / 乐观）：
  - 吞吐量：×1.5 / ×3 / ×5 -> 15552 / 31104 / 51840
  - p99 延迟：-20% / -50% / -80%
  - cpu_sys_s：显著下降（>50%）
- 估算依据：将阻塞路径（global_lock+flush+linear-scan）拆分、异步化与批量化后的理论上限。

5) 风险、兼容性与回退策略
- 风险：高并发并行算法复杂性易引入 subtle bugs（race、ABA、持久性问题）
  - 缓解：分阶段实现、严格单元与模糊测试、使用 feature-flag 与混合模式回退
- 风险：若 staging buffer 策略设计不当，可能在高负载下产生内存压力
  - 缓解：限制 staging_buffer_size 并监控 drain latency，触发回压机制
- 回退策略：按能力位（capability bits）控制，若异常可回退到方案 B 或原始实现

6) 部署、监控与长期运维建议
- 分阶段部署：开发分支→性能沙箱→canary→灰度→全量
- 监控与告警：
  - seq_retry_count, staging_buffer_fill_pct, stripe_contention_pct
  - 若 seq_retry_count / op > threshold 则触发告警
- 运维：
  - 提供运维 runbook：如何修改 stripe_count、如何强制 drain staging buffers、如何回退

7) 依赖、先决条件与资源估算
- 可能需升级编译器/平台支持原子操作或使用内核特性（低概率）
- 硬件：为最大化收益建议部署在多核/高内存机器
- 成本：主要为开发与测试成本，硬件升级成本视规模而定

8) 成果产物与交付物清单
- 分阶段 PR/补丁（含回退开关）
- 大规模压力测试结果与分析报告
- 监控仪表盘与告警配置（Grafana/Prometheus）
- 更新的接口文档与运维手册

9) 优先级排序与路线图（整体）
- 优先级（建议）：A -> B -> C
- 推荐里程碑（示例）：
  - M1（周 1）：实现并验证方案 A（短期），生成 `bench_results/subset_after_A/`
  - M2（周 2–4）：实现方案 B 的初版并在沙箱验证，生成 `bench_results/subset_after_B/`
  - M3（周 5–12）：分阶段推进方案 C，分阶段发布到 canary，并完成全面压力测试
- 若资源受限：优先完成 A（低成本快回报），B 为次要投入点；C 仅在需最大并发时实施

4.4 集成回报告与复现命令
- 已扩展章节已插入本报告“可落地优化方案”部分，工程师可直接在仓库中查阅并执行。
- 关键复现/验证命令（示例）：
  - 运行 subset 基准：python3 [`benchmarks/run_bench.py`](benchmarks/run_bench.py:110) --mode subset --outdir bench_results/subset_after_X --repeat 3
  - 生成快速汇总：python3 [`benchmarks/generate_summary_quick.py`](benchmarks/generate_summary_quick.py:119) bench_results/subset_after_X
  - 分析比较：python3 `scripts/analyze_bench_results.py` bench_results/baseline/ summary_baseline.csv bench_results/subset_after_X summary_after.csv
- 必须引用的数据与路径：
  - 基线分析结果：[`bench_results/analysis_results.csv`](bench_results/analysis_results.csv:1)
  - 原始数据目录：[`bench_results/baseline/`](bench_results/baseline/:1), [`bench_results/subset/`](bench_results/subset/:1)

4.5 交付物与下一步
- 我已将本节扩展为工程可执行文档并插入到报告。下一步我可以：
  - 生成对应的代码补丁（方案 A）并在本地/CI 上运行验证（需要你的确认以开始修改代码）。
  - 或仅把该扩展章节另存为独立文档并生成 `.docx`。请选择下一步或直接允许我开始实现。

5. 实施路线建议
- 先行实施方案 A（2–5 人/天）并在 bench 上验证
- 中期推进方案 B（5–15 人/天），在沙箱/分支上进行压力测试
- 长期实施方案 C（15–40 人/天），分阶段发布并严格回归测试

附录：关键脚本与文件位置
- 基准运行脚本: [`benchmarks/run_bench.py`](benchmarks/run_bench.py:110)
- 快速汇总: [`benchmarks/generate_summary_quick.py`](benchmarks/generate_summary_quick.py:119)
- 解析脚本: [`benchmarks/parse_bench_summary.py`](benchmarks/parse_bench_summary.py:238)
- 基准程序: [`benchmarks/spm_ip_named_alloc_bench.c`](benchmarks/spm_ip_named_alloc_bench.c:1)
- 源代码关键文件: [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1), [`src/spm_ip_shm_posix.c`](src/spm_ip_shm_posix.c:1), [`src/spm_ip_shm_win.c`](src/spm_ip_shm_win.c:1)

结语
本文档已将完整的分析结果与改进建议整理为技术报告，建议按优先级逐步实施并通过现有基准套件验证每一步收益。

附：分析结果 CSV
- [`bench_results/analysis_results.csv`](bench_results/analysis_results.csv:1)

End.