# ready-2 普通 shell 兼容层

此目录提供 #3047 的 **覆盖率专用**入口；原 ready-2、next-live 和六份 ARM64 内核保持原样。
不安装 APK、不换签名、不改 Android 全局设置。运行设备命令的人员仍仅为 Carson。
工具导入无设备动作。本轮 Feynman 的设备操作次数为 0。

1. `transport.py` 将文本脚本统一经 `adb shell -T` 输送；文本输出才做 CRLF 规范化。
   Perfetto 二进制输出独立保留字节，限 256 KiB，不落盘原 trace，不导出 stderr。
   ELF 沿用 Carson 验证的 push → run-as 复制路径，使用本轮随机 token 独立桥接目录，
   原目标 stage 的 owner/UID/exe/哈希校验保留，桥接目录单独有 owner 门槛和限时清理。
2. `psi.py` 只启用 `linux.sys_stats` 的 `psi_period_ms: 1000`，12 秒自动结束、64 KiB 缓冲。
   禁用系统信息、配置回显、时钟快照和服务事件；无 ftrace、进程、日志、meminfo、vmstat 等来源。
   上游该开关会输出 CPU/IO/内存的 SOME/FULL，全部是全机累计 PSI，不能细选仅内存。
   解析器拒绝非 PSI 事件/统计，丢弃传输 UID/PID、服务统计、随机 UUID、同步标记及静态 schema/本次 buffer 来源元数据，只保存 PSI 数值。
3. 用 BOOTTIME 样本起点选出相差 9.75–10.25 秒、最接近 10 秒的一对，计算
   `delta_ns = end.total_ns - start.total_ns` 与 `stall_percent = 100 * delta_ns / elapsed_ns`。
   保存真实 `actual_elapsed_ms` 及两端采集跨度。不把主机命令耗时当 PSI 时长；不把增量叫 avg10。
   `avg10` 始终为 null，说明 `not_sampled_by_source`。完整计数相同才报告真实的零增量。
   丢弃 producer 初始带 lost-prefix 标记的样本，此后重新要求至少 11 个完整样本；已开始的区间再见丢包即缺失。
4. 空输出、权限/版本不支持、截断、少于 11 个样本、间断、计数倒退、未知时钟和其他数据源，
   均报告 missing/null。默认在启动前停止。显式 `--allow-missing-psi-for-coverage` 只允许继续覆盖观察，
   不豁免身份、焦点、过热、总截止、主样本与清理门槛。有效 PSI 的内存 FULL 区间占比 >=3% 仍停止；
   这是新测量窗口的保护阈值，**不是旧 avg10 阈值的等价实现**。PSI 仅为启动前预检，不覆盖运行全程。

普通模式下尚无本工具获准的完整 app UID CPU 来源，故新入口所有输出都带
`evidence_class=coverage_only`、`formal_performance_evidence=false`、`cpu_ms=null`。
即使 PSI 测到有效数据，也不能据此形成 #3047/#3054/#3055 的 CPU 或流畅度收益结论。
#3054/#3055 原无探针 A/B 不在此入口启用；保留现成云产物，等待获准的整段 UID CPU 主指标。

本目录与 `../ready-2`、`../next-live/kernels` 保持当前相对布局。Carson 确认设备和官方 APK 后才执行：

```powershell
py -3.12 -B Feynman/compat-psi-1218/collect.py collect --operator Carson --execute --adb D:/platform-tools/adb.exe --serial SERIAL --session fypsi-1218-a --out Feynman/compat-psi-1218/runs/coverage-a --order ABBA --deadline 900 --allow-missing-psi-for-coverage
```

固定 60 秒窗口，每 5 秒 1 帧、12 个完整帧，fresh Home 至少提前 8 秒可见；温控不高于 2 且轮内不变，
失焦立即停止。每轮只启动已核哈希的观察内核；在计时窗后核实全部 guest 的 exe 与目标 UID，
只导出原 `engfeyn.fok` 数字白名单。采样 F_OK 少于 16 条立即以主样本不足中止；
eligible=0 仅表明本批抽样未证实命中，不能宣称正式默认路径必不使用。观察核的逐次时长不作收益证据。
官方身份要求 shell UID 2000、独立 app UID、唯一原包及固定 SHA，root shell 不通过。

```powershell
# 此命令仅写本地 STOP 标记，正在运行的命令会有界退出，然后执行独立清理。
py -3.12 -B Feynman/compat-psi-1218/collect.py abort --out Feynman/compat-psi-1218/runs/coverage-a
# 中断后只恢复该 selector、包哈希、token、UID、exe/starttime 对应的 owned stage。
py -3.12 -B Feynman/compat-psi-1218/collect.py recover --operator Carson --execute --adb D:/platform-tools/adb.exe --serial SERIAL --out Feynman/compat-psi-1218/runs/coverage-a --deadline 90
```

主程序总硬截止独立于完整行/EOF；stdout 静默、半包、继承管道均有界，已完成帧保留，标记 gap/no_complete_frame。
Perfetto 自身 12 秒自动终止，远端 timeout 16 秒，主机每命令不超过 18 秒并服从总截止/STOP；
读取阻塞不加入主线程。清理使用独立预算且忽略 STOP，未知进程和 owner 不符保留并标 cleanup_pending，
不会按名字/UID 盲杀，不影响其他组 stage。删除范围仅本轮已核 owner 的目录和确切桥接文件。

只用 GitHub Actions 执行 `test_compat.py` 与原 ready-2 测试；另用固定哈希的公开 Linux tracebox 59.1
核验真实配置/PSI 流，只存数值回执。这不是 Android 权限验证。无 Android/GPU/kernel/APK 新构建。
版本与接口证据见 RESEARCH.md，实际同头回执见 REPORT.md/completion.json。
