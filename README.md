<h1 align="center">MapleDroid-Next</h1>

<p align="center"><b>让 iOS 应用在 Android 上跑得更快，用得更顺。</b><br>
High-performance iOS on ARM64 Android · Adreno graphics · Low-latency input · App compatibility</p>

<p align="center">
  <a href="https://github.com/FengQiuFQ/MapleDroid-Next/actions/workflows/next-gate.yml"><img alt="Next checks" src="https://github.com/FengQiuFQ/MapleDroid-Next/actions/workflows/next-gate.yml/badge.svg?branch=Maple-iDroid-Next"></a>
  <a href="LICENSE"><img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/license-GPL--3.0%2B-286452"></a>
</p>

<p align="center">
  <a href="https://github.com/FengQiuFQ/MapleDroid-Next/releases"><b>Next 发布</b></a> ·
  <a href="docs/maple-next/README.md">真机实测</a> ·
  <a href="docs/maple-next/feature-matrix.md">兼容性</a> ·
  <a href="https://github.com/FengQiuFQ/MapleDroid-Next/issues/4">开发队列</a> ·
  <a href="https://github.com/FengQiuFQ/MapleDroid-Next/issues/new/choose">问题反馈</a> ·
  <a href="https://github.com/FengQiuFQ/MapleDroid-Next/discussions">讨论</a>
</p>

**MapleDroid-Next** 是面向 ARM64 Android 的高性能 iOS 运行环境。iOS 用户态代码直接在手机 CPU 上运行，`ikernel` 提供系统调用、Mach IPC 和 IOKit，Metal 通过 Vulkan 使用设备 GPU。日常以普通 Android 应用运行，无需刷机或 Root。

我们围绕三个实际体验做优化：**点开应用多久能用、滑动时每帧是否连贯、应用能否真正接入手机硬件**。首要验证平台是 vivo V2505A，搭载骁龙 SM8850 和 Adreno 840。

## Next 的重点

| 方向 | 我们改了什么 | 如何验证 |
| --- | --- | --- |
| **高刷与触控** | 显式 120 Hz 上限、连续手势交接、按批读取已到达的输入事件 | 看列表实际位移、大跳步和反向首动，而非只看刷新率 |
| **Adreno 图形** | 复用重复的片元插值，按需启用附件读取顺序；GPU 回复精确唤醒，IOSurface 按队列回收写入记录 | 通知中心、应用启动、后台切换的 P99 和最长停顿 |
| **相机与视频** | ARM64 NEON 色彩转换与 2× 缩放，减少多余的图像复制和预览缓冲等待 | 取景帧龄、录像、保存、相册播放分别验收 |
| **应用与网络兼容** | Wi-Fi 扫描、蜂窝网络路径与 DNS 修复、位置桥接、IPv4 组播和本地 IPA 诊断 | 分开验证联网、原生状态、服务发现和应用首次启动 |

### 真机成绩

- **滑动节奏** · 同一台 120 Hz 面板、同一 APK，客体从 Auto（144 Hz）切到 120 Hz 后，设置列表惯性段的大跳步从 **119/600 降到 1/600**。这里的分母是有效位移采样点。[复现方法与数据](docs/maple-next/README.md#settings-scroll)
- **相机转色** · 1170 × 2532 NV12 → BGRA，V2505A 四轮交叉测试的单次中位耗时为 **20.83 → 1.82 → 2.68 → 20.95 ms**，输出摘要一致。[转换代码与测试记录](https://github.com/FengQiuFQ/MapleDroid-Next/commit/772a0e1)
- **兼容性** · Wi-Fi 关闭时，客体已经通过蜂窝网络完成 DNS 解析和 HTTPS 访问。[原生蜂窝显示](https://github.com/FengQiuFQ/MapleDroid-Next/issues/9)、[商店下载及首次启动](https://github.com/FengQiuFQ/MapleDroid-Next/issues/10)、[录制时取景延迟](https://github.com/FengQiuFQ/MapleDroid-Next/issues/11) 分别跟踪。

**目标是原画质持续流畅。** 在 120 Hz 面板上，桌面和设置以每秒 118–120 个有效新画面为目标，触控首动 ≤40 ms，连续运动 P99 ≤16.67 ms。我们同时记录超 50 ms 的画面停顿和 30 分钟持续使用表现。[完整目标](AGENTS.md#maple-idroid-next-maintenance) · [已测结果与复测条件](docs/maple-next/README.md#merged-build-comparison)

## 使用与开发

1. 获取安装包时认准本仓库的 [Releases](https://github.com/FengQiuFQ/MapleDroid-Next/releases)。尚未发布的代码可按[构建文档](docs/building.md)自行构建。上游的正式版和 beta 与 Next 分开维护。
2. 准备支持 LSE 的 ARM64 Android 设备、建议 8 GB 以上内存、约 50 GB 可用空间。硬件渲染需要 Android 11 或更高版本以及兼容的 Vulkan 驱动。[设备要求与已知问题](KNOWN-ISSUES.md)
3. 首次启动按向导准备系统。仓库不包含 Apple 固件。使用自己的固件和应用时，请保留原始数据备份。
4. 遇到问题请提供机型、构建号、复现动作和脱敏证据。性能问题请补充显示分辨率、实际刷新率、GPU 驱动和热状态。

```sh
git clone --branch Maple-iDroid-Next https://github.com/FengQiuFQ/MapleDroid-Next.git
cd MapleDroid-Next
```

## 参与维护

开发和 PR 的目标分支是 **`Maple-iDroid-Next`**。`main` 保持上游镜像。请从[维护队列](https://github.com/FengQiuFQ/MapleDroid-Next/issues/4)认领具体任务，提交可独立回退的改动、回归测试和对照结果。

[维护与审批流程](docs/maple-next/maintenance.md) · [贡献规范](CONTRIBUTING.md) · [架构](docs/architecture.md) · [开发工具](docs/development.md) · [GPU 构建与测试](gpu/README.md)

MapleDroid-Next is an independently maintained fork of [tiann/iDroid](https://github.com/tiann/iDroid). We maintain our own development branch, compatibility tests, performance measurements and release channel. We credit the upstream project and its contributors and send portable improvements upstream.

## Legal

iDroid is an independent project, not affiliated with or endorsed by Apple or Google.
iOS and iPhone are trademarks of Apple Inc.; Android is a trademark of Google LLC.

This repository contains no firmware and no code of Apple's. `kernel/gen/` holds names of
system calls and MIG routines taken from the tables in Apple's open-source XNU;
`gpu/bundle/compat/` declares a few calls and records as those sources give them, and names
one class of the firmware's IOGPU framework, for the link.

The Android robot in the app's icon and boot picture is reproduced or modified from work
created and shared by Google and used according to terms described in the
[Creative Commons 3.0 Attribution License](https://creativecommons.org/licenses/by/3.0/).
The apple is the project's own drawing.

## License

Copyright (C) 2026 the iDroid authors (each commit's author, in the git history).

iDroid is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation, either version 3
of the License, or (at your option) any later version ([LICENSE](LICENSE)). It is
distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. Each source file
names its license on its first line (`SPDX-License-Identifier`).

As section 7(e) of the GPL allows, the license grants no rights under trademark law to the
name "iDroid" or to the project's picture: a changed version takes a name and an icon of its
own ([TRADEMARKS.md](TRADEMARKS.md)).

Other people's work in the repository and in the app stays under its own license:

- `gpu/patches/` holds changes to `reims-vgpu` and `metal2vulkan`, which are their authors'
  under the GNU GPL (version 2 or later) or LGPL (version 3 or later); the patches, and
  `gpu/bundle/compat/` that the bundle's build uses, carry those licenses
  (`GPL-2.0-or-later OR LGPL-3.0-or-later`). The app carries the two built from their
  sources at the commits `gpu/sources.lock` pins, with these patches.
- `tools/fwprep/aea/` is blacktop's, under the MIT license
  ([its LICENSE](tools/fwprep/aea/LICENSE)).

Contributions are under the license of the files they change, signed off under the
Developer Certificate of Origin: [CONTRIBUTING.md](CONTRIBUTING.md).
