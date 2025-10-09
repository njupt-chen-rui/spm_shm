# 方案 B：共享化分离 free-lists 与类别位图（对标 Boost 设计，中期结构性优化）

1. 概述
目标：将方案 B 扩展为对标 Boost.Interprocess 的分层内存管理与节点池设计，通过在共享元数据中引入类别位图、per-category 共享 free-list、以及节点池（node pools）与多级缓存，减少 free-list miss 与线性扫描，从而显著缩短 global_lock 持有时间，提高并发吞吐并降低碎片率，使性能在中高并发场景接近 Boost。

1.1 设计理念对标 Boost
- 分层架构：借鉴 Boost 的分层设计（节点池 layer、策略 layer、缓存 layer），将复杂性按层隔离，便于优化与回退。
- 节点池（node pools）：为若干常用固定大小引入节点池（pool of fixed-size nodes），减少内部碎片并提高小对象分配效率。
- 自适应分配策略：支持 runtime/采样驱动的策略调整（例如 slab 边界、class 划分调整）。
- 多级缓存：在进程内提供 L1（thread-local）/L2（process-local）cache，缺失时 fallback 到 shared free-list CAS 操作，再 fallback 到 global_lock 的 slow path。
- 引用计数与资源所有权：在需要时为共享对象/元数据引入轻量引用计数（atomic refcnt），以便安全的延迟回收与跨进程共享。

1.2 核心改进点
- 将原先以 global_lock 为主的架构向分层、细粒度锁/无锁 CAS 方向演进；
- 在 metadata 中新增 node_pools[]、category_heads[]、category_bitmap、category_locks[] 与 capability/version 字段；
- 为小对象引入 slab/节点池策略，并增加 per-thread/per-process cache 减少共享访问；
- 在共享链表操作中使用 tagged pointer（或 double-width CAS）避免 ABA，并以 release/acquire 顺序保证跨进程可见性；
- 在必要路径引入回退到 global_lock 的稳定路径，保证前向兼容与可恢复性。

2. 具体技术路径与实现细节
目标根因：free-list miss 与缺乏分层节点池导致在持锁期间执行昂贵的线性扫描（参见 [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1071)），同时缺少 Boost 式的节点池、缓存层与引用计数机制。

核心改动概述：
- 在 metadata header 中新增：
  - offset_t category_heads[NUM_CLASSES];           // per-class shared free-list head (tagged pointer)
  - uint32_t category_bitmap_words[N];              // class availability bitmap
  - uint32_t category_locks[NUM_CLASSES];           // optional fallback locks / stripe locks
  - node_pool_t node_pools[NUM_POOL_TYPES];         // 每个 pool 管理固定大小节点（描述结构存放在 metadata）
  - uint32_t capability_bits;                       // 平台能力与版本控制
- 增加 per-thread L1 cache 与 per-process L2 cache（进程内 wrapper 保持现有实现并增强为可配置大小），优先命中 L1/L2。
- 分配路径分三段（对标 Boost 的 fast/shared/slow）：
  1. Fast path：L1 (thread-local) cache → L2 (process-local) cache；无锁取用
  2. Shared fast-path：对 meta->category_heads[class] 执行 tagged-CAS pop/push（无全局锁）
  3. Slow path：CAS 重试耗尽或 shared free-list 为空，获取 global_lock 并执行更复杂的回收/线性扫描（保留旧实现以保证进度）
- 节点池策略：
  - 为常见小尺寸（可配置）预建多个 node pool（slab-like），node pool 内部使用 free bitmap 或局部 free-list 加速分配。
  - node_pool 元数据放在 shared metadata 中，池内元素以固定大小管理以减少内部碎片。
- 元数据与引用计数：
  - 对需要跨进程延迟回收的对象使用 atomic refcount 或使用单独的 recycle-queue，由后台整理线程/过程处理实际内存合并。
  - metadata 的可变区域使用 seqlock/seqcounter 或细粒度 lock 以优化只读访问（参考方案 C）。
- ABA 与可见性：
  - 使用 tagged pointers（低位 tag 自增）或 double-width CAS（若平台支持）防止 ABA。
  - 跨进程 publish 顺序：write data -> platform_flush(data_range) -> atomic_store(metadata.publish_flag with release) -> platform_flush(metadata header)。批量 flush 使用方案 A 的 batcher 合并减少 syscalls（参见 [`docs/plan_A_batch_flush.md`](docs/plan_A_batch_flush.md:1)）。

受影响文件（主要）：
- [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)：metadata 结构、find_free_block、allocate、deallocate、node_pool 管理
- [`include/spm_ip_shm.h`](include/spm_ip_shm.h:1)：metadata header 与 node_pool_t、tagged pointer 定义
- 测试/基准：[`benchmarks/spm_ip_named_alloc_bench.c`](benchmarks/spm_ip_named_alloc_bench.c:1)
- 工具/脚本：benchmarks/generate_summary_quick.py, scripts/analyze_bench_results.py（用于对比 Boost 对标指标）


受影响文件（主要）：
- [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)：metadata 结构、find_free_block、allocate、deallocate、node_pool 管理
- [`include/spm_ip_shm.h`](include/spm_ip_shm.h:1)：metadata header、node_pool_t 与 tagged pointer 定义
- 测试/基准：[`benchmarks/spm_ip_named_alloc_bench.c`](benchmarks/spm_ip_named_alloc_bench.c:1)
- 工具/脚本：[`benchmarks/generate_summary_quick.py`](benchmarks/generate_summary_quick.py:119)、[`scripts/analyze_bench_results.py`](scripts/analyze_bench_results.py:1)

详细实现步骤（分阶段）
阶段 B1：metadata 扩展与兼容层（2–4 人天）
1) 扩展 metadata header（兼顾向后兼容）：
   - 增加 `category_heads[NUM_CLASSES]`（tagged pointer）与 `category_bitmap_words[]`
   - 增加 `node_pools[NUM_POOL_TYPES]` 的元数据描述（每个 pool 的 block_size、free_count、bitmap/lock offset）
   - 增加 `capability_bits` 与 `schema_version` 字段，用于运行时能力检测与回退决策
   - 保留旧版 header layout 区域或增加 compatibility flag，保证老进程可识别并降级为 global_lock 路径
2) 定义轻量索引与描述类型（放在头文件中）：
   - 增加 `node_pool_t` 描述（offset + block_size + capacity + free_list_head/bitmap_offset）
   - 增加 `tagged_ptr_t`（或 typedef）说明（用于低位 tag 自增以防 ABA）
   - 在 [`include/spm_ip_shm.h`](include/spm_ip_shm.h:1) 中引入这些定义并注释平台回退策略

阶段 B2：节点池与多级缓存（3–6 人天）
1) 节点池（node pools / slab）实现要点：
   - 为常用小尺寸预建 node pool（例如 16, 32, 64, 128, 256 bytes），每个 pool 使用 fixed-size nodes
   - pool 内部可采用 free bitmap（位图）或局部 free-list，支持快速定位空闲 slot
   - node_pool 元数据位于 shared metadata，pool 内容为固定大小块便于高速分配与回收
2) 多级缓存设计：
   - L1：thread-local cache（小容量，快速无锁）
   - L2：process-local cache / wrapper（保持当前实现并扩展为可配置容量）
   - L3：shared category_heads（shared free-list）供跨进程访问
   - 命中顺序：L1 -> L2 -> L3(tagged-CAS) -> Slow path(global_lock)
3) 在 [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1) 中新增 pool 初始化、分配、回收接口，并暴露必要的统计计数器（hits/misses）

阶段 B3：共享 fast-path 与 ABA 防护（4–8 人天）
1) 实现 shared free-list 的 tagged-CAS 操作：
   - 使用 `tagged_ptr_t` 将 offset + tag 打包为 64/128-bit 值，CAS 操作包含 tag 增量，避免 ABA
   - 若平台支持 double-width CAS 优先使用，否则退化为 per-class spin-lock（由 capability_bits 控制）
2) CAS 策略与退避：
   - 最多尝试 CAS_RETRY_LIMIT（例如 16 次），失败后回退到 per-class lock 或 global_lock 路径以保证进度
   - 对高争用 class 使用 backoff + try-lock，再 fallback 到 global_lock
3) 发布可见性与 flush 顺序：
   - 遵循：write payload -> platform_flush(payload_range) -> atomic_store(publish_tag with release) -> platform_flush(metadata_header)
   - 批量 flush 使用 [`docs/plan_A_batch_flush.md`](docs/plan_A_batch_flush.md:1) 的 batcher 机制减少 syscall

阶段 B4：调优、监控与回退（2–4 人天）
1) 指标与监控埋点：
   - free_list_local_hit_ratio, free_list_shared_hit_ratio, CAS_success_rate, avg_CAS_retries
   - global_lock_hold_ms, throughput_ops_per_s, p95/p99 latency
2) A/B 测试与回归门槛：
   - baseline vs B1 vs B2 vs B3，统计 free-list hit 提升、global_lock 持有时间下降与吞吐提升
   - 当 CAS_success_rate < threshold 或 shared_hit_ratio 未提升时自动回退（由 `capability_bits` 与 feature flag 控制）
3) 兼容性与回退：
   - 通过 `schema_version` 与 `capability_bits` 在运行时决定是否启用 shared lists 或节点池
   - 出现严重竞态或数据不一致时，自动切换到 global_lock 路径并产生详尽诊断日志

开发与测试注意事项
- 在 [`tests/test_spm_ip_mpmc.c`](tests/test_spm_ip_mpmc.c:1) 与相关 crash/restart 测试中加入大量并发分配/释放与进程重启场景
- 在集成测试中模拟不同 page_size、NUMA 拓扑以及 Windows/POSIX 的 flush/visibility 差异
- 小步提交并在 canary 节点（10%）做真实负载回归测试

交付物（扩展）
- 设计文档更新：[`docs/plan_B_shared_free_lists.md`](docs/plan_B_shared_free_lists.md:1)（已更新）
- 代码变更：[`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)、[`include/spm_ip_shm.h`](include/spm_ip_shm.h:1)
- 基准结果：bench_results/subset_after_B/ 的完整对比数据
- 监控与运维文档（runbook）与自动回退脚本

伪代码（核心 pop）
```c
offset_t try_pop_category(int cls) {
  offset_t off = atomic_load(&meta->category_heads[cls]);
  while (off) {
    offset_t next = read_block_next(off);
    if (atomic_compare_exchange_strong(&meta->category_heads[cls], &off, next)) {
      // success
      return off;
    }
    // off updated by CAS failure; retry
  }
  return 0; // empty
}
```

参数与推荐试验区间
- NUM_CLASSES（size-class 数目）：8 / 12 / 16，典型选 12
- CAS 重试阈值：8 / 16 / 32
- segment_lock_count：8 / 16 / 32（用于锁条带，若采用锁而非纯 CAS）

3. 内存管理与验证计划（对标 Boost）

3.1 内存管理策略（节点池 / 自适应分配）
- 节点池（node pools）分层：
  - 为常见小对象建立若干固定大小的 node_pool（示例：8, 16, 32, 64, 128, 256 bytes），池内按 fixed-size node 管理，降低内部碎片并简化并发分配。
  - pool 内部实现可选：位图（bitmap）+ 查找起始位缓存，或局部 free-list（对低争用更快）。
- 自适应策略：
  - 运行时采样（sampling profiler）收集 size-frequency 直方图，定期（或触发式）调整 class 边界与 pool 配置以适应负载。
  - 支持混合策略：slab 对小对象（高频）；变长分配回退到 shared free-list/slow-path。
- 分裂与合并：
  - 分配时限制最小剩余（min_split_remain），避免过度分裂造成碎片。
  - 释放采用延迟合并策略：快速将块放回 class free-list，真正的合并由后台整理（reclaimer）在低负载时批量执行以降低持锁开销。

3.2 分配/释放算法（三段路径）
- Fast (L1/L2)：
  - L1: thread-local cache（小容量、无锁）优先取用，适用于短期高频分配。
  - L2: process-local wrapper cache（维护较大批次），命中则直接返回。
- Shared fast-path (L3)：
  - 使用 meta->category_heads[class] 的 tagged-CAS pop/push（打包 offset+tag），无 global_lock。
  - CAS 重试上限（CAS_RETRY_LIMIT），超过则进入 slow path。
- Slow path：
  - 获取 global_lock 或 per-segment global 扫描并从 larger free blocks 中切分/回收，保证前向兼容与正确性。

3.3 缓存与局部性优化（对标 Boost 多级缓存）
- L1 TLS cache 设计：
  - 每线程维护一个小向量（例如 8-16 个 slot）按 class 分组，低延迟操作并提供 refill/evict 策略（LRU-like 或 simple round-robin）。
- L2 process-local cache：
  - 由各进程维护，可配置容量（例如每 class 128 slots），在进程内频繁分配时显著提升命中率。
- 冷/热对象处理：
  - 对热对象走 slab/node_pool，冷对象通过 shared free-list 或 slow-path 处理。

3.4 元数据与引用计数（跨进程安全）
- metadata 扩展（在 [`include/spm_ip_shm.h`](include/spm_ip_shm.h:1) 中定义）：
  - `node_pool_t` 描述：offset、block_size、capacity、free_count、bitmap_offset/free_list_head
  - `tagged_ptr_t`：offset + tag 打包（例如 48-bit offset + 16-bit tag 或 double-width）
  - `schema_version` 与 `capability_bits`：用于能力检测（double-width CAS 支持、flush semantics 等）
- 延迟回收机制：
  - 对跨进程共享对象或大型合并操作使用 atomic refcount（lightweight）或 recycle-queue，由后台 reclaimer 线程/进程在安全时机执行实际合并。
- 只读/读多写少结构：
  - 使用 seqlock/seqcounter（参考 [`docs/plan_C_fine_grained_concurrency.md`](docs/plan_C_fine_grained_concurrency.md:1)）优化名称查找表或统计表的读取性能，避免频繁获取 global_lock。

3.5 同步与 ABA 防护（对标 Boost 细粒度锁）
- Tagged pointer / double-width CAS：
  - 使用 `tagged_ptr_t` 对 shared head 进行 CAS，tag 自增避免 ABA；若平台支持 128-bit CAS 则优先使用 double-width CAS。
- Lock striping 与 per-pool locks：
  - 对高争用 class 使用轻量 spin-lock 或 bucket locks（stripe_count 可配置 64/128），低争用 class 继续使用无锁 CAS。
- CAS 退避与回退路径：
  - CAS 重试策略（指数退避 + 随机抖动），尝试次数超过阈值后回退到 per-pool lock 或 global_lock 确保进度。
- 跨进程可见性：
  - 严格发布顺序：写 payload -> platform_flush(payload_range) -> atomic_store(publish_flag with release) -> platform_flush(metadata header)
  - 在批量场景使用 [`docs/plan_A_batch_flush.md`](docs/plan_A_batch_flush.md:1) 的 batcher 以合并 flush，减少 syscall 开销。

3.6 验证与性能评估（对标 Boost 指标）
- 基准场景（扩展）：
  - threads: 1, 4, 8, 16, 32, 64
  - object sizes: 8, 16, 32, 64, 128, 1024, 4096
  - patterns: alloc_only, alloc_free, mixed_random（Zipf-like）、repeat_diff
  - process counts: 1, 2, 4（跨进程并发验证）
- 采集指标（对标 Boost 报告）：
  - throughput_ops_per_s, cpu_user_s, cpu_sys_s
  - p50/p90/p95/p99 latency (ns)
  - 内部碎片率（per-class waste %）、外部碎片率（total free fragmentation %）
  - free-list hit/miss 率（L1/L2/L3）、CAS 成功率与 avg_CAS_retries
  - global_lock hold time & contention statistics
  - memory_utilization (% used of total shm)
- 验收门槛（建议，与 [`docs/shared_memory_allocator_analysis_report.md`](docs/shared_memory_allocator_analysis_report.md:377) 对齐）：
  - free-list_shared_hit_ratio 提升 ≥ 30%
  - global_lock_hold_time 平均下降 ≥ 50%
  - 吞吐量提升 ≥ 100%（threads=16/32/64）
  - 内部碎片 ≤ 15%，外部碎片 ≤ 8%
  - p95 延迟下降 ≥ 50%
- A/B 测试计划：
  - baseline vs B1 vs B2 vs B3，repeat ≥ 5，使用 `scripts/analyze_bench_results.py` 做显著性检验并输出 p 值
- 监控暴露：
  - 将关键计数器暴露到运行时（或导出到 metrics endpoint）：free_list_local_hit_ratio, free_list_shared_hit_ratio, CAS_success_rate, avg_CAS_retries, global_lock_hold_ms, throughput_ops_per_s

3.7 实施里程碑（细化估算）
- B1 metadata & compatibility（2–4 人天）
- B2 node_pools + L1/L2 cache（3–6 人天）
- B3 shared fast-path (tagged CAS) + ABA 防护（4–8 人天）
- B4 reclaimer/backoff + 批量 flush 集成（2–4 人天）
- B5 测试/benchmarks/回退策略（3–5 人天）
- 总计（保守）：14–27 人天（分阶段交付）

4. 实施工作量与时间估算
代码修改量估计：
- 修改文件：2–5 个（主文件 + header）
- 新增/修改行数：约 400–1200 行

所需技能：
- 并发结构设计（CAS、ABA 问题、tagged pointers）
- 共享内存一致性与跨进程原子性
- C 低级编程与平台差异处理（POSIX/Windows）

人日估算（阶段化）
- 设计：2–4 人/天
- 实现：4–8 人/天
- 单元/集成测试：3–5 人/天
- 压力测试与调优：2–3 人/天
- 总计（保守）：11–20 人/天

5. 预期提升与定量预测
基线（subset）：throughput = 10368 ops/s, cpu_sys_s = 0.260417
预测（保守 / 典型 / 乐观）：
- 吞吐量：+50% / +150% / +300% -> 15552 / 25920 / 41472 ops/s
- global_lock_hold_time 平均：-30% / -60% / -90%
- p95 延迟：-20% / -50% / -70%
估算依据：基于锁持有时间与 free-list miss 导致的线性扫描占用比例估算释放后的并行度提升

6. 风险、兼容性与回退策略
主要风险：
- metadata 布局变更导致老进程不兼容
- CAS 实现的 ABA 问题或 race 条件

缓解措施：
- 在 metadata header 中添加 version/capabilities 字段以支持回退
- 使用 tagged pointer 或 double-width CAS 防止 ABA
- 在集成测试中加入 crash/restart 场景验证

回退策略：
- feature flag（runtime/compile-time）控制启用
- 若异常则在监控报警后自动或手动回退到 global_lock 路径

7. 部署、监控与长期运维建议
部署步骤：
- 开发分支实现→ 沙箱压力测试→ canary（10% 节点）→ 全量切换

监控项：
- free_list_local_hit_ratio, free_list_shared_hit_ratio, CAS_success_rate
- global_lock_hold_ms, throughput_ops_per_s, cpu_sys_s

告警阈值示例：
- CAS_success_rate < 70% 或 free_list_shared_hit_ratio 未提升 → 触发警报

8. 依赖、先决条件与资源估算
- 需要平台支持 atomic CAS（64-bit）
- 额外内存 < 1MB（metadata 扩展）
- 主要成本为开发与测试工时

9. 成果产物与交付清单
- PR/补丁与代码审查记录
- bench_results/subset_after_B/ 的完整结果
- 验证脚本與分析脚本更新
- 監控配置與運維 runbook

10. 优先级与路线图
- 优先级：中（在方案 A 验证后推进）
- 推荐时间：2–6 周

附：关键复现命令
- python3 [`benchmarks/run_bench.py`](benchmarks/run_bench.py:110) --mode subset --outdir bench_results/subset_after_B --repeat 5
- python3 [`benchmarks/generate_summary_quick.py`](benchmarks/generate_summary_quick.py:119) bench_results/subset_after_B
- python3 `scripts/analyze_bench_results.py` bench_results/baseline/ bench_results/subset_after_B bench_results/analysis_results_after_B.csv
- 参考基线数据：[`bench_results/analysis_results.csv`](bench_results/analysis_results.csv:1)

End