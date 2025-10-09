# 方案 A：批量化 metadata flush（短期，快速可验证）

1. 概述
目标：通过批量化和合并 metadata flush（msync / FlushViewOfFile）来显著减少系统态 syscall 频率与全局阻塞时间，从而降低 cpu_sys 占用并提升吞吐量。该方案属于低风险、快速可验证的改动，优先级最高。

2. 具体技术路径与实现细节
- 目标根因：频繁的 platform_flush 导致高系统态开销（证据见：[`src/spm_ip_shm.c`](src/spm_ip_shm.c:522)，POSIX/Windows 实现分别在 [`src/spm_ip_shm_posix.c`](src/spm_ip_shm_posix.c:91) / [`src/spm_ip_shm_win.c`](src/spm_ip_shm_win.c:85)）。
- 核心思路：引入进程本地的 flush-batcher，将多个小范围的 flush 请求合并为少量的大范围 flush，从而减少 msync/FlushViewOfFile 次数并 amortize 内核开销。

受影响模块 / 文件
- 主实现：[`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)
- metadata 更新点（插入入队逻辑）：spm_ip_shm_register_sync_object / metadata update 处（原代码调用 platform_flush 的位置）
- 平台封装（无需改动，但作为参考）：[`src/spm_ip_shm_posix.c`](src/spm_ip_shm_posix.c:1), [`src/spm_ip_shm_win.c`](src/spm_ip_shm_win.c:1)

关键实现要点（伪代码）
- flush-batcher 结构（示例）：
```c
typedef struct {
  atomic_int count;
  uint64_t first_ts_ms;
  struct flush_entry entries[BATCH_MAX];
  mutex_t lock;
} flush_batcher_t;
```

- 入队逻辑（在原来直接调用 platform_flush 的位置替换为入队）：
```c
void spm_batch_flush_enqueue(void* region, size_t size) {
  lock(&batcher.lock);
  if (batcher.count == 0) batcher.first_ts_ms = now_ms();
  batcher.entries[batcher.count++] = make_entry(region, size);
  if (batcher.count >= config.batch_count) {
    flush_merge_and_call();
  }
  unlock(&batcher.lock);
}
```

- 后台触发器（可选线程或定时器）：
```c
void batch_flusher_thread(void* arg) {
  while (running) {
    sleep_ms(config.batch_ms);
    spm_batch_flush_drain(false);
  }
}
```

接口与参数（运行时/配置）
- 新增环境变量 / 配置项：
  - SPM_BATCH_FLUSH_COUNT（默认 16，试验区间 8–128）
  - SPM_BATCH_FLUSH_MS（默认 5 ms，试验区间 1–50 ms）
  - SPM_BATCH_FLUSH_RANGE（entry|header|auto，默认 auto）
- 替换示例：
  - 原：platform_flush(region, size);
  - 新：spm_batch_flush_enqueue(region, size);

运行时配置示例
- Linux 示例：
  - export SPM_BATCH_FLUSH_COUNT=16
  - export SPM_BATCH_FLUSH_MS=5

3. 验证与性能评估计划
- 基准命令（示例）：
  - python3 [`benchmarks/run_bench.py`](benchmarks/run_bench.py:110) --mode subset --outdir bench_results/subset_after_A --repeat 3
  - python3 [`benchmarks/generate_summary_quick.py`](benchmarks/generate_summary_quick.py:119) bench_results/subset_after_A
- 必跑场景：
  - 场景：alloc_only、alloc_free、repeat_diff
  - 线程数：1、4、8、16
  - object size：16、64、1024、16384
- 必采集指标：
  - throughput_ops_per_s, total_time_s, cpu_user_s, cpu_sys_s
  - p50/p95/p99 延迟（avg_latency_ns 等）
  - batch_flush_count, avg_batch_size, avg_flush_latency_ms
  - global_lock_wait_ms / hold_ms histogram
- 验收判据（示例）：
  - 吞吐量提升 ≥ 20%（典型场景）
  - cpu_sys_s 下降 ≥ 10%
  - p95 延迟不恶化或下降 ≥ 10%
- 对照实验：
  - 在同一机器上交替运行 baseline 与若干 batch 参数组（例如 8 / 16 / 64），repeat 3 次，使用 `scripts/analyze_bench_results.py` 做置换检验（permutation test, 3000 次）以判断显著性。

4. 实施工作量与时间估算
- 修改文件数：1–3（主要改动在 [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)）
- 新增代码行数估计：约 150–300 行
- 需要技能：C 并发编程、atomic/mutex、跨平台 I/O/flush 理解
- 人日估算：
  - 设计与实现：1–2 人/天
  - 单元/集成测试：1–2 人/天
  - 基准验证与参数寻优：1–2 人/天
  - 合计：乐观 3 人/天，保守 6 人/天

5. 预期提升与定量预测（基于现有基线）
- 基线数据（subset）：throughput = 10368 ops/s，cpu_sys_s = 0.260417 s
- 预期（保守 / 典型 / 乐观）：
  - CPU sys 时间减少：10% / 20% / 30% -> 0.234 / 0.208 / 0.182
  - 吞吐量提升：+10% / +30% / +50% -> 11405 / 13478 / 15552 ops/s
  - p95 延迟：-5% / -15% / -25%
- 估算依据：基于 stderr / 插桩日志中观察到的频繁 flush 调用与系统态开销占比；批量化能近似按 batch_count 降低 syscall 次数。

6. 风险、兼容性与回退策略
- 主要风险：
  - 延迟 publish 导致短时间内其他进程不可见（可能引起重试）。
  - 错误实现可能导致 metadata 不一致或未刷入持久层。
- 缓解措施：
  - 提供强制 flush API（flush_now flag）用于关键路径。
  - 默认采用保守参数（batch_count=16, batch_ms=5）。
  - 增加自检与 checksum 校验以检测不一致。
- 回退方案：
  - 运行时开关：SPM_BATCH_FLUSH=0 可禁用批量化并立即执行 drain；
  - 提供脚本 spm_batch_flush_drain(true) 做强制刷新。

7. 部署、监控与长期运维建议
- 部署流程：本地开发 → 测试环境 → Canary（10% 节点）→ 全量
- 监控与告警：
  - 新增指标：batch_flush_count、avg_batch_size、avg_flush_latency_ms、global_lock_hold_ms
  - 告警：avg_batch_size < 2 且 cpu_sys 未下降；avg_flush_latency_ms 过高
- 运维 runbook：在部署后 24/72 小时内运行 subset 基准并比对关键指标；如发现异常立即回滚。

8. 依赖、先决条件与资源估算
- 依赖：无外部库依赖，需良好支持 atomic 与 mutex 的平台
- 资源：每进程额外内存 < 64KB；无额外硬件成本

9. 成果产物与交付物清单
- PR / 补丁（修改代码与测试）
- bench 结果目录：bench_results/subset_after_A/
- 验证脚本与配置模板（envvars 示例）
- 监控模板（Grafana 面板示例）

10. 优先级与里程碑
- 优先级：高（短期快赢）
- 目标时长：1 周内完成实现与验证
- 建议先在 dev 环境验证，然后在 canary 上扩大验证范围

End