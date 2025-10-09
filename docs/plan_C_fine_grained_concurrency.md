# 方案 C：细粒度并发、序列化发布与后台合并（长期，架构性改造）

1. 概述
目标：通过引入 seqlock（序列化发布）、本地 staging buffer 与后台合并、以及锁条带（lock striping），将 global_lock 的作用域缩小到仅在全局重组或少数关键路径，从而实现高并发下的可扩展性能。

2. 具体技术路径与实现细节
目标根因：全局锁+频繁 flush+线性扫描共同导致串行化与系统态开销。

核心改动：
- Seqlock/seqcounter：用于读多写少的数据结构（例如 name registry、只读 metadata），读流程为读 seq->读数据->重读 seq，写流程为 seq++(odd)->modify->seq++(even)。
- 本地 staging buffer：每个进程维护 staging buffer（默认 128KB），将小写入先写入本地并异步合并到共享 metadata。
- 后台合并器：合并线程将 staging buffer 批量写回共享区并在短时间持锁下完成。
- Lock striping：将 global_lock 拆分为 N 个 stripe（例如 64）以降低冲突。
- Journal（可选）：用于持久化合并日志以支持崩溃恢复。

受影响模块：
- [`src/spm_ip_shm.c`](src/spm_ip_shm.c:1)
- [`include/spm_ip_shm.h`](include/spm_ip_shm.h:1)
- 平台适配：POSIX/Windows sync 实现

示例伪代码（seqlock）
```c
uint64_t seq = read_seq();
do {
  data = read_metadata();
} while (read_seq() != seq);
```
写：
```c
write_seq(++seq); // odd
modify_metadata();
write_seq(++seq); // even
```

主要配置项：
- stripe_count: 64 / 128 / 256
- staging_buffer_size_per_proc: 64KB / 128KB / 1MB
- seqlock_retry_limit: 8 / 16 / 32

3. 验证与性能评估计划
- 场景：高并发（threads 16/32/64）、不同 object size、repeat=5
- 采集：throughput, p50/p95/p99 latency, seq_retry_count, staging_drain_latency, stripe_contention
- 验收：吞吐提升≥3x（并发场景）；p99 降低 ≥50%；global_lock_hold_ms 平均接近 0

4. 实施工作量与时间估算
- 修改文件数：多（8–20 个）
- 新增行数：约 2000–8000 行
- 人日：25–60 人/天（3–12 周）

5. 风险、兼容性与回退策略
- 高风险：并发 bug、持久性问题
- 缓解：分阶段实现，feature flag，全面模糊测试
- 回退：capability bits 与混合模式回退至 B 或 A

6. 部署、监控与长期运维建议
- 分阶段发布，严密监控 seq_retry_count、staging buffer fill、stripe_contention、throughput

7. 依赖、先决条件与资源估算
- 可能需升级编译器或内核支持高级原子操作
- 建议多核/高内存环境

8. 成果产物与交付清单
- PR、压力测试报告、监控面板、运维手册

9. 优先级与路线图
- 优先级：长期
- 推荐路线：在 B 验证后分阶段推进 C 功能

End