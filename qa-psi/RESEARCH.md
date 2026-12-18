# PSI 公开接口与版本核对（2026-12-18）

本轮核对 Android 的公开 SDK 接口和 Perfetto 源码，没有把读私有 proc 的权限问题转移到其他来源。
公开 `Debug` 的内存/堆值、`ActivityManager.MemoryInfo` 的 available/lowMemory，
`SystemHealthManager.takeMyUidSnapshot` 的 UID health stats 都不是 PSI 累计 stall 计数。
未发现适合此采样器的公开 SDK PSI total/avg10 接口，故不加 APK/JNI 服务或隐藏 API。
SDK 公共签名清单、上述官方参考页面的快照与哈希已保存在 research/，只作本地证据。
传感器 PRESSURE 指气压，不是 Linux PSI。

- [Perfetto Android 使用说明](https://perfetto.dev/docs/quickstart/android-tracing) 提供 shell 命令采集路径。
  adb shell 能否连接 traced/probes、系统支持哪些字段和 SELinux 允许哪些 PSI，仍需由 Carson 实测；SDK 数字不替代能力验证。
- 对比 AOSP 首发标签 android-12/13/14.0.0_r1，其 `SysStatsConfig` 无 psi_period_ms；
  android-15.0.0_r1、android-16.0.0_r1 均有字段 11。对应 Android API 35/36；Android 37 的 SDK 名称
  CINNAMON_BUN 不意味着所有厂商镜像必然开放此来源。这里只确认首发源码支持边界，不推断回移植设备。
- [Android 15 的配置](https://android.googlesource.com/platform/external/perfetto/+/refs/tags/android-15.0.0_r1/protos/perfetto/config/sys_stats/sys_stats_config.proto)
  与 [Android 16 的配置](https://android.googlesource.com/platform/external/perfetto/+/refs/tags/android-16.0.0_r1/protos/perfetto/config/sys_stats/sys_stats_config.proto)
  均只要求该非零周期 >10ms；本工具用 1000ms。

主要 Perfetto 实现证据固定在提交 `471fda1b2d195c8577a04de7cb68c93e0a960b56`：

- [配置](https://github.com/google/perfetto/blob/471fda1b2d195c8577a04de7cb68c93e0a960b56/protos/perfetto/config/sys_stats/sys_stats_config.proto)：仅非零 poller 会产出对应统计。
- [SysStats](https://github.com/google/perfetto/blob/471fda1b2d195c8577a04de7cb68c93e0a960b56/protos/perfetto/trace/sys_stats/sys_stats.proto)：PSI field 14，resource 1、total_ns 2；明确未采 avg10/60/300。
- [采集实现](https://github.com/google/perfetto/blob/471fda1b2d195c8577a04de7cb68c93e0a960b56/src/traced/probes/sys_stats/sys_stats_data_source.cc)：ReadPsi 将系统 total 微秒乘 1000 后保存纳秒；
  packet timestamp 和 collection_end_timestamp 均使用 BOOTTIME。该数据源构造时会打开若干系统统计 fd，
  本配置只开启 PSI 读取/输出。没有给其他 poller 配置周期，不启用其他数据源，也不保存原始 trace。
- [TracePacket](https://github.com/google/perfetto/blob/471fda1b2d195c8577a04de7cb68c93e0a960b56/protos/perfetto/trace/trace_packet.proto)：缺省时间域为 BOOTTIME；
  字段可随版本变化，因此本工具保守拒绝未知 payload，结果按 missing/null 记录。
- tracing_service_impl.cc 的内置同步标记、静态扩展 schema 和本次 buffer 来源元数据不受前四个关闭项统一控制；
  本工具明确识别为协议开销，直接丢弃。Android 15/16 的配置还没有 disable_extension_descriptors 字段，
  因此没有把此较新字段写进文本配置，避免旧版 textproto 在配置解析阶段就退出。
  没有为兼容而放开任何事件/进程/系统信息数据源。

采集只反映全机 CPU/IO/内存 PSI，未含任何其他 UID 的进程或内容信息。
身份/焦点/温控继续沿用 ready-2 的公开 package/dumpsys 数字或布尔输出；owned guest 的核哈希和存活校验是原有生命周期控制。
PSI 不能替代 app UID CPU，也不能归因于某个 guest 或单个 GPU 作业。

source 清单见 research/sources.json、sources-extra.json、sources-pinned.json；首次下载的 main 与固定提交文件哈希一致。
内置元数据、公开 prebuilt 和兼容字段证据另见 sources-transport.json、sources-builtins.json；Linux prebuilt 只在 Actions 使用。
研究资料未提交到 QA 分支，避免复制无关大文件。QA 分支只发布原创工具、测试与说明，不含设备日志或固件。
