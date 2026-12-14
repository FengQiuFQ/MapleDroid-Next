# MapleDroid-Next 维护与审批

[维护总单 #4](https://github.com/FengQiuFQ/MapleDroid-Next/issues/4) · [日用验收里程碑](https://github.com/FengQiuFQ/MapleDroid-Next/milestone/1) · [待审 PR](https://github.com/FengQiuFQ/MapleDroid-Next/pulls) · [检查记录](https://github.com/FengQiuFQ/MapleDroid-Next/actions)

## 从报告到验收

所有改动以 `Maple-iDroid-Next` 为目标。`main` 仅快进同步上游。请勿在镜像分支上开发、改写历史或发布 Next 安装包。

| 队列 | 进入条件 | 下一步 |
| --- | --- | --- |
| [待复现](https://github.com/FengQiuFQ/MapleDroid-Next/issues?q=is%3Aopen+is%3Aissue+label%3Aqueue%3Atriage) | 新报告 | 查重，记录机型、版本和最短复现路径 |
| [可认领](https://github.com/FengQiuFQ/MapleDroid-Next/issues?q=is%3Aopen+is%3Aissue+label%3Aqueue%3Aready) | 已明确问题和验收标准 | 自荐或分配负责人，标注基线 SHA |
| [开发中](https://github.com/FengQiuFQ/MapleDroid-Next/issues?q=is%3Aopen+is%3Aissue+label%3Aqueue%3Aactive) | 有明确负责人 | 复现、测试、提交单一改动并说明回退方式 |
| [待审查](https://github.com/FengQiuFQ/MapleDroid-Next/issues?q=is%3Aopen+label%3Aqueue%3Areview) | PR 就绪 | 检查差异、归属和回归，复核最新一轮 CI |
| [待上机](https://github.com/FengQiuFQ/MapleDroid-Next/issues?q=is%3Aopen+is%3Aissue+label%3Aqueue%3Adevice) | 有可安装构建 | 执行原画质对照，记录实测和残留问题 |
| [受阻](https://github.com/FengQiuFQ/MapleDroid-Next/issues?q=is%3Aopen+is%3Aissue+label%3Aqueue%3Ablocked) | 缺外部条件 | 写清缺项及恢复条件 |

维护者为每项任务保留一个 `queue:*` 状态。优先解决 P0 的关键卡顿和日用阻断，再处理 P1。用 `Refs #编号` 关联 PR，不因代码合并自动关闭需要真机验证的任务。通过后记录构建、结果和回退点，关闭子单；复现则重新打开。新设备建议和开放讨论走 [Discussions](https://github.com/FengQiuFQ/MapleDroid-Next/discussions)。

## 合并前

- 每次提交使用 `git commit -s`，保留原作者、来源、许可证和测试。参见 [CONTRIBUTING.md](../../CONTRIBUTING.md)。
- 同步上游后，检查本地变更是否已被等价实现。GPU 补丁编号、缓存版本和依赖顺序要连同源码一起验证。
- [Next review gate](../../.github/workflows/next-gate.yml) 面向 Next PR 和分支提交。PR 新增的非合并提交检查签署行及差异空白；通用检查覆盖翻译、帧指标、IOSurface 和队列同步。签署行检查不替代来源审查。
- 代码 PR 还要检查对应的 Test、APK、Docker 或 GPU patches 工作流。条件未触发、等待授权、失败和成功分开记录。涉及客体组件时核实打包内容，不用旧产物替代新构建。
- 由非作者维护者审查最后一版，解决未关闭的评论。更新后按新提交复核。维护者紧急回退需说明原因、风险与复验计划。自动化结果不等同于人工批准。

## 上机与发布

- 性能对照采用同设备、同画质、同显示模式和相近热状态，优先 ABBA。分开记录冷、热启动和界面真正可用的时间；上屏次数、有效画面、帧间隔尾部和输入延迟分开报告。[测试目标](../../AGENTS.md#maple-idroid-next-maintenance)
- 兼容性对照覆盖成功、权限关闭、断连和恢复，区分 Android 与 iOS 的行为。涉及网络时分别测 Wi-Fi 和蜂窝，不记录账号、设备标识或精确位置。
- 发布前复核独立应用名称、包名、图标、更新源和[商标说明](../../TRADEMARKS.md)。验证签名、校验和、数据保留和恢复方案。发布说明列出构建 SHA、测试设备、已通过范围和已知问题。禁止提交密钥、固件和私人媒体。
