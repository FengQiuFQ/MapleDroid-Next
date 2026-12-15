<h1 align="center">MapleDroid-Next</h1>

<p align="center"><strong>打开 Next，进入 iOS。切回桌面，还是你的 Android。</strong></p>

<p align="center">
  <b>无需 Root · 无需刷机 · 不替换 Android 系统</b><br>
  Run iOS locally on your Android phone. No root. No flashing.
</p>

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

在兼容的 ARM64 Android 手机上，像打开普通应用一样启动 **MapleDroid-Next**，就能进入 iOS。主屏幕、设置和应用都来自 iOS 本身，在手机上本地运行，无需云端串流。

## Next 的目标：像用 iPhone 一样自然

我们希望你在 Android 手机上也能这样使用 iOS：

> 在「设置」里连上 Wi-Fi，从 **App Store** 下载一款剪辑应用。用「相机」拍一段视频，剪好后在「照片」里轻点「分享」，通过 **隔空投送（AirDrop）** 发给身边的 iPhone 或 Mac。

**从拍摄到分享，全程留在熟悉的 iOS 界面里。** 这就是 Next 衡量兼容性的标准。

**流畅要经得起每一次滑动。** 我们追求的是轻点图标就有响应，松手后列表自然减速，反向滑动时画面立刻跟手。我们在 120 Hz 屏幕上以原画质测试，逐帧检查滚动和应用切换时的停顿与跳步，也测量从轻点图标到内容真正可用的时间。

## 今天能体验什么？

| 功能 | 当前进度 |
| --- | --- |
| **Wi-Fi** | 已在实测手机上验证 iOS 设置中的真实网络扫描和状态显示。网络连接仍由 Android 管理。 |
| **相机与照片** | 已验证取景、录像、保存和相册回放。正在降低[录像时的取景延迟](https://github.com/FengQiuFQ/MapleDroid-Next/issues/11)。 |
| **蜂窝数据** | 关闭 Wi-Fi 后，iOS 已能通过手机流量解析域名、访问 HTTPS 网站。[原生状态栏、控制中心和设置中的蜂窝状态](https://github.com/FengQiuFQ/MapleDroid-Next/issues/9)仍在开发。 |
| **定位与蓝牙** | 已接入 Android 前台定位，低功耗蓝牙仍在测试。正在验证 iOS 应用能否获得定位、发现和连接外设。 |
| **App Store 与音乐** | 正在排查[商店内容加载与音乐联网问题](https://github.com/FengQiuFQ/MapleDroid-Next/issues/10)。商店浏览、登录、下载和首次打开应用将逐项验证。 |
| **隔空投送与隔空播放** | [路线图](docs/maple-next/feature-matrix.md#sharing-and-hardware)：通过原生分享菜单与 iPhone、Mac 双向传文件，通过 AirPlay 把画面和声音投到电视。两项尚未实现。 |

以上体验以 vivo V2505A 的实测为主，其他机型的表现取决于硬件、驱动和系统版本。查看[设备要求](KNOWN-ISSUES.md)与[完整功能进度](docs/maple-next/feature-matrix.md)。

<details>
<summary><b>Next 如何提升流畅度与兼容性？查看实现与真机数据</b></summary>

iOS 用户态代码直接在手机 CPU 上运行，无需模拟 CPU 指令。`ikernel` 提供系统调用、Mach IPC 和 IOKit，Metal 通过 Vulkan 调用设备 GPU。下列性能数据来自搭载骁龙 SM8850 和 Adreno 840 的 vivo V2505A。

| 方向 | 我们改了什么 | 如何验证 |
| --- | --- | --- |
| **高刷与触控** | 显式 120 Hz 上限、连续手势交接、按批读取已到达的输入事件 | 看列表实际位移、大跳步和反向首动，而非只看刷新率 |
| **Adreno 图形** | 复用重复的片元插值，按需启用附件读取顺序；GPU 回复精确唤醒，IOSurface 按队列回收写入记录 | 通知中心、应用启动、后台切换的 P99 和最长停顿 |
| **相机与视频** | ARM64 NEON 色彩转换与 2× 缩放，减少多余的图像复制和预览缓冲等待 | 取景帧龄、录像、保存、相册播放分别验收 |
| **应用与网络兼容** | Wi-Fi 扫描、蜂窝网络路径与 DNS 修复、位置桥接、IPv4 组播和本地 IPA 诊断 | 分开验证联网、原生状态、服务发现和应用首次启动 |

- **Android 共享文件夹（实验）**：在设置中授予单个文件夹的读取权限，在 iOS 助手中连接或刷新，再在「文件」的浏览位置启用 iDroid。升级后需更新助手。停止共享会阻止新读取，已下载的副本仍保留。

### 真机成绩

- **滑动节奏** · 同一台 120 Hz 面板、同一 APK，客体从 Auto（144 Hz）切到 120 Hz 后，设置列表惯性段的大跳步从 **119/600 降到 1/600**。这里的分母是有效位移采样点。[复现方法与数据](docs/maple-next/README.md#settings-scroll)
- **相机转色** · 1170 × 2532 NV12 → BGRA，V2505A 四轮交叉测试的单次中位耗时为 **20.83 → 1.82 → 2.68 → 20.95 ms**，输出摘要一致。[转换代码与测试记录](https://github.com/FengQiuFQ/MapleDroid-Next/commit/772a0e1)
- **兼容性** · Wi-Fi 关闭时，客体已经通过蜂窝网络完成 DNS 解析和 HTTPS 访问。[原生蜂窝显示](https://github.com/FengQiuFQ/MapleDroid-Next/issues/9)、[商店下载及首次启动](https://github.com/FengQiuFQ/MapleDroid-Next/issues/10)、[录制时取景延迟](https://github.com/FengQiuFQ/MapleDroid-Next/issues/11) 分别跟踪。

**目标是原画质持续流畅。** 在 120 Hz 面板上，桌面和设置以每秒 118–120 个有效新画面为目标，触控首动 ≤40 ms，连续运动 P99 ≤16.67 ms。我们同时记录超 50 ms 的画面停顿和 30 分钟持续使用表现。[完整目标](AGENTS.md#maple-idroid-next-maintenance) · [已测结果与复测条件](docs/maple-next/README.md#merged-build-comparison)

</details>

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
