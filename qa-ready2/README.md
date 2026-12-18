# Feynman ready-2：可运行采样器（仅 Carson 使用设备）

本目录补全 next-live 的可执行采样/分析/恢复层，复用已核验的六个 ARM64 内核和 Lead/tasks 的
正式 app UID 开发入口。没有重编内核、修改旧产物或其他组文件。源码为 GPL-3.0-or-later，
入口参考 Lead/tasks/trial.py（FengQiuFQ），保留既有来源与原始 DCO。

## 程序与输入

`sampler.py` 提供 `collect / recover / abort`；`analyze.py` 只读本地结果。
仅 `collect/recover` 有 ADB 功能，并显式要求 `--operator Carson --execute --serial`。
本工作者未运行任何设备命令；后续由 Carson 独占设备窗口。

保持目录关系：`Feynman/ready-2/` 与 `Feynman/next-live/kernels/` 同级。
六个输入 SHA 固定写入 sampler.py，并与既有 manifest、文件内容和 ELF 头核对，未读取固件内容。
依赖 Python 3.10+、已有 ADB；无需本地编译器、安装/卸载 APK、root 或新 guest 组件。

## Carson 的实际入口

以下是未来由 Carson 在已有测量授权和空闲窗口执行的命令，本次交付不执行：

```powershell
$tool = 'D:/Maple_Workflow/Droid/next-fixes/upstream-handoff-1217/paced-1217/finish54/Feynman/ready-2'
# 先用已有观察核确认本轮抽样覆盖；这四轮不计为性能证据。
py -3.12 -B "$tool/sampler.py" collect --operator Carson --execute --serial SERIAL `
  --session fok-cover-01 --out "$tool/results/fok-cover-01" --topic 3047 --mode coverage

# 无探针：每个会话两轮 A/A 控制，再独立 ABBA 或反序。
py -3.12 -B "$tool/sampler.py" collect --operator Carson --execute --serial SERIAL `
  --session fok-raw-01 --out "$tool/results/fok-raw-01" --topic 3047 --mode raw --order ABBA
py -3.12 -B "$tool/sampler.py" collect --operator Carson --execute --serial SERIAL `
  --session fok-raw-02 --out "$tool/results/fok-raw-02" --topic 3047 --mode raw --order BAAB

py -3.12 -B "$tool/analyze.py" "$tool/results/fok-cover-01" `
  "$tool/results/fok-raw-01" "$tool/results/fok-raw-02" --out "$tool/results/fok-summary.json"
```

若 #3047 抽样不足或没有可重复 CPU 信号，对 IPC 分别用 `--topic 3054`、`--topic 3055` 的 raw
ABBA/BAAB。每项以同一个 A 为基线，不把两个补丁堆在一起。IPC 原核没有分支探针，
`--mode coverage` 对 IPC 会直接拒绝；分析标为覆盖率未知，不假造命中次数。

`--official-apk-sha` 默认沿用 Lead 当时确认的
`fe09ed677e39ade857a7fcdc4a50fac3e3dc64bb1caf2463c54512341d35998c`。
若设备已经换包，需由 Carson 明确确认新正式包及其 host/relay 相容性后提供新 SHA；
程序不会为了通过检查自行改期望值。原 APK 和 root/data 均不写。

## 启动、工作量和真实 CPU

预检要求官方 app UID 唯一且空闲、Android launcher 在前台、已初始化 root、system GPU 与
1170×2574@3；保持原画质和 120Hz 请求。上传仅进入新建的 token 所有权 stage：
`files/dev/engfeyn-ready2-SESSION/`，按臂保存为 `bin/ARM/libikernel.so`。

每轮单独启动并核对 host/kernel 的 PID 启动代际与 exe 路径，接入正式 MainActivity，使用相同
系统环境参数。每轮新 scratch/共享 arena；Mesa cache 在本会话内保留并随顺序演进，不清系统缓存。
包内 libgpuhost/libidroidrelay 的 SHA 每轮一致，内核 SHA 在执行前再次检查。

默认 CPU 窗口 **60 秒**，固定 **5 秒**一次，共 **12 个完整监测帧**；不会因 A/B 启动快慢改成
不同的观察总时长或不同监测调用次数。要求在窗口末端之前已经观察到 fresh Home 并稳定至少 8 秒。
这些数值可在 30–90 秒范围内明确调整，整个对照必须相同。它测量“同一次 launchd 冷进程启动
加固定窗口”，不是设置导航或特定帧时；不注入额外点按，不读页面内容。

窗口内只做一遍 ps/awk 的 guest COMM 计数，完整逐 PID exe/UID 盘点在 CPU 终点后进行；
盘点不一致或发现外来内核就拒收。CPU 两端由 ADB shell 域读取精确 app UID 根 cgroup 的累计 usage；捕获已退出子进程 CPU，
不把 target UID 的 per-call 时钟加进热路径。不把 cutime/cstime 到处求和，也不以全机 CPU 替代。
计入的是**官方 app UID 的整体 CPU**，含 host/render 与固定频率 run-as 监测开销；不是纯 IPC CPU。
两端带 boottime 夹读、source/inode、压力信息。缺权限、换 cgroup、倒退计数或缺字段不补零。

分析要求相同包/host/relay/配置摘要、最终 kernel 进程数、固定监测次数、稳定温控档；
CPU 窗口时长差不超过 1 秒，起止 PSI full avg10 跨轮差各不超过 3 个百分点，缺失也不接收。
最终进程数相同是控制项，不证明所有 guest 内部工作逐条相同。A/A 差量给出本轮噪声参考；
双向 ABBA 都超过该噪声才标记 UID CPU 信号，仍不自动将原帖标为可回帖。

## 覆盖率口径

旧 A-observe/3047-observe 的 numeric log 先在设备端按整行字段白名单筛选，再传至主机；
其他日志、路径、参数、页面、通知与账号内容不传出。最多 4,096 行，畸形或截断一律拒收。
覆盖记录检查 v1、序号 1 mod 64、boolean 关系、控制臂不 shortcut、B 的 eligible 必须 shortcut。

每轮至少 16 个被采样 F_OK 且有 eligible/shortcut（控制臂为 eligible/fallback）才记
`confirmed_sampled`。此最小数只防少量样本误判，**不是精确总覆盖率**；每线程 1/64 抽样，
跨 fork 可继承序号。样本 0 或不足是 `insufficient_sampled_evidence`，不是证明真实路径从未使用。
精确调用总数始终 `null`。观察核的 CPU 不参与 raw 性能比较；日志读取在计时窗口后。

## 中止、失败和恢复

```powershell
# 只写本地停止标记，最长等当前有界命令结束后开始清理。
py -3.12 -B "$tool/sampler.py" abort --out "$tool/results/fok-raw-01"
# 进程被强制关闭或清理失败后，由 Carson 用同设备和 state.json 恢复。
py -3.12 -B "$tool/sampler.py" recover --operator Carson --execute --serial SERIAL `
  --out "$tool/results/fok-raw-01"
```

任何启动失败、失焦、温控变档、过晚采样、marker 陈旧、主指标缺失、硬截止或本地 STOP 都中止
后续轮次。完整帧逐条 flush；失败附 gap，首帧也没完成会显式记 `no_complete_frame=true`。
ADB 交互主线程有总截止，即使静默、半行或子进程持管道也不隐式 join；单个远端操作另有 timeout。
清理预算独立于测量截止，仍有限时。

只向 token 所有权 stage 的匹配 kernel exe 和已登记的 host/app PID+starttime 发信号；
不使用 killall/pkill、UID 盲杀或 `am force-stop`。每轮停止确认 UID 空闲才继续。
出现不属于本轮的 UID 进程就保留 stage、记录 cleanup_pending，不终止那一进程。
stage 的绝对路径、owner、非 symlink 和 UID 空闲都通过才删除自己的目录；绝不删 root/data。
清理后核对正式 APK SHA/UID 未变，回到运行前的空闲环境。没有自动重新启动日用 guest。

`state.json` 含恢复 token、运行时 UID 及官方安装路径，仅供本机恢复，勿当投稿材料发布。
`trial-*.json`、`frames-*.jsonl`、summary 和分析输出只保留匿名数字/固定分类；未保存 serial。
不会覆盖已有输出目录或分析文件。

## 验证边界

云验仅运行合成数字帧、fake ADB 的实际主机管道、模拟生命周期及 shell 语法。
不连接设备、不运行内核、不重编 GPU/guest/内核。不把这些通过写成手机可用或性能验收。
实际同头 Actions 回执和限制另见 `evidence/` 及交付状态文件。
