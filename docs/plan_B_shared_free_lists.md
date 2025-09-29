# 方案 B：共享化分离 free-lists 与类别位图（中期，结构性优化)

1. 概述
目标：通过在共享元数据中引入类别位图和 per-category 共享 free-list，减少 free-list miss 导致的线性扫描，从而降低 global_lock 持有时间并提高并发吞吐。

2. 具体技术路径与实现细节
目标根因：free-list miss 导致在持锁期间执行昂贵的线性扫描（参见 [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1071)）。

核心改动概述：
- 在 metadata header 中新增 category_heads[] 和 category_bitmap，用于记录每个 size-class 的共享 free-list 头部偏移和可用位。
- 使用 per-category lightweight lock 或无锁 CAS 操作保护链表头，避免 global_lock 的大范围持有。
- 修改分配/释放路径以优先使用进程本地 wrapper，再尝试共享 fast-path，最后才退回全局扫描。

受影响文件（主要）：
- [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)：metadata 结构、find_free_block、allocate、deallocate
- [`include/spm_ip_shm.h`](include/spm_ip_shm.h:1)：metadata header 定义
- 测试/基准：[`benchmarks/spm_ip_named_alloc_bench.c`](benchmarks/spm_ip_named_alloc_bench.c:1)

详细实现步骤（分阶段）
阶段 B1：metadata 扩展与兼容层
1) 在 metadata header 增加字段：
   - uint32_t category_bitmap_words[N]; // N 覆盖 size-class 数量
   - offset_t category_heads[NUM_CLASSES];
   - uint32_t category_locks[NUM_CLASSES]; // 或使用 atomic flags
2) 在 metadata header 中增加 version/capabilities 位，确保向后兼容。

阶段 B2：共享 fast-path（CAS pop/push）
1) 实现 atomic pop：
   - offset = atomic_load(&category_heads[c]);
   - while (offset) { next = read_next(offset); if (cas(&category_heads[c], offset, next)) return offset; offset = atomic_load(...); }
2) 在 allocate 路径中修改顺序：
   - try process-local wrapper
   - if miss: try shared CAS pop on category_heads[class]
   - if CAS fails or empty: fallback to acquire global_lock and linear scan
3) 在 deallocate 路径中实现 CAS push 并设置 category_bitmap bit

阶段 B3：调优与回退
- 添加 fallback threshold（CAS 重试次数），超过则直接使用 global_lock 路径以保证进度。
- 在 metadata header 写入 capability bit，支持运行时判断是否启用共享链表。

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

3. 验证与性能评估计划
核心基准命令：
- python3 [`benchmarks/run_bench.py`](benchmarks/run_bench.py:110) --mode subset --outdir bench_results/subset_after_B --repeat 5
- python3 [`benchmarks/generate_summary_quick.py`](benchmarks/generate_summary_quick.py:119) bench_results/subset_after_B

必跑场景矩阵：
- threads: 1, 4, 8, 16, 32
- object sizes: 16, 64, 1024
- scenarios: alloc_only, alloc_free, repeat_diff
- repeat: 5

采集指标（需新增/扩展）：
- throughput_ops_per_s, total_time_s, cpu_user_s, cpu_sys_s
- p50/p95/p99 延迟
- free-list hit/miss 率（local vs shared）
- CAS 成功率、CAS 重试次数
- global_lock wait/hold 时间

验收判据（示例）
- free-list 命中率提高 ≥ 30%（相对于 subset baseline）
- global_lock_hold_time 平均下降 ≥ 50%
- 吞吐量提升 ≥ 100%（并发场景）

对照实验设计
- A/B：baseline vs B1 (8 classes) vs B2 (12 classes) vs B3 (16 classes)
- 每组 repeat 5 次，使用 `scripts/analyze_bench_results.py` 做置换检验并输出 p 值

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