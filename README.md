# UniXNU-socrates

Redmi K60 Pro（socrates，SM8550）设备仓库。目标是 iPhone 版 iOS 27.0.1（24A446）、arm64e、16 KiB CPU 页和 4 KiB GPU 页。基于 UniXNU-sheng，保留原许可证与源码版权声明。

## 当前状态

已完成配置和打包计划检查，尚未从本仓库完整构建或刷机。历史实机结论见 [porting.toml](porting.toml)。此发布分支是独立的源码快照，开发环境和历史实机结果仅供对照。发布配置关闭 AppSync 和 Apple 账户认证兼容层。

- [board.toml](board.toml) 选择唯一的 iOS 目标和 [内核配置](configs/socrates_ios27_defconfig)。使用默认值或完整的 `ios-27.0.1-24A446`。通用脚本会把 `--os 27` 解析成 iPadOS。
- [板级 DTS](dts/socrates.dts) 引入共享 SM8550 描述，为 XNU 生成 ADT。ABL 另用本机 UEFI 的 `Resources/DTBs/socrates.dtb`，由 [预检脚本](scripts/stage-socrates-dtb.py) 校验并暂存。
- [package/](package/) 存放板级实现。[补丁序列](patches/xnu-12377/series) 只列当前设备层补丁。共享的 `kits/sheng`、ShengUfs 和 GMU 构建输入仍被引用。
- 保留 USB、蓝牙和 120 Hz 配置，显示使用 `socrates-canvas=1 dpu-scanout=0 dpu-ubwc=2`。音频使用 `adsp=2 adsp-fw=modem: audio=1`。这些是配置值，实际效果仍需验证。
- USB 使用 [Socrates 板级驱动](package/QcomDwc3.cpp) 和 `drivers/QcomDwc3`（`7c13943a757cd5e0234b51e13b159c858de6b57b`）的共享头文件。构建后核对 `build/native-legacy-display/build-report.json` 中的 `source_sha256`，应包含 `package/QcomDwc3.cpp` 及两份 `-d94ap.json` USB 描述文件。
- [E16G 音频参考](development/e16g/README.md)、[基带记录](development/baseband/README.md)、触感实验和 `development/local-patches/` 供对照。

## UFS 驱动

标准构建调用 [Socrates UFS 构建脚本](scripts/prepare-socrates-ufs.py)，从 ShengUfs 子模块的固定提交 `d9cdb02c` 导出源码，在构建目录应用 [Socrates 补丁](patches/ShengUfs/socrates.patch)。存储归档与驱动编译检查共用这份源码，子模块保留上游内容。

补丁包含 SMMU 接管修复和根卷并行读取优化。**并行读取尚未实机测试，默认关闭。** `ufs-rp=1` 可在专项测试时开启。届时可对比同一镜像的读取耗时、UFS 超时计数和日志中的 `rp=` 计数。主机模型测试仅覆盖读取拆分、回退和边界条件，实际吞吐仍待测量。

## 离线预检

使用 Python 3.11 以上版本、Git 和 dtc。在仓库根目录执行以下命令，按实际检出位置设置三个变量。

```sh
export UNIXNU_ROOT="$(cd ../UniXNU && pwd)"
export UNIXNU_SM8550="$(cd ../UniXNU-sm8550-common && pwd)"
export UNIXNU_UEFI="$(cd ../uefi-socrates && pwd)"
scripts/package.sh --dry-run
python3 -B scripts/check-socrates-config.py
python3 -B scripts/extract-files.py --check
```

预检在临时目录核对通用脚本、SoC 版本、移植记录、设备树、启动参数和 `release --check` 计划。未设置 `UNIXNU_UEFI` 时跳过 ABL DTB 校验。预检不下载依赖、不编译内核、不接触手机。手动 [package 工作流](.github/workflows/package.yml) 需要预置以上依赖并带有 `socrates` 标签的 macOS 自托管 runner，仅做预检，不上传产物。

## 完整构建前

1. 用 `git submodule update --init --recursive` 初始化 8 个驱动子模块。主仓库中的 iOS profile 和 Socrates UEFI 板级源码目前仍依赖本地修改，单独检出下表基准提交无法复现。构建时通过 `--uefi /path/to/uefi-socrates` 或 `UNIXNU_UEFI` 指向独立的 Socrates 固件源码。
2. 依照 [固件清单](proprietary-files.txt) 从本地来源执行 `python3 scripts/extract-files.py <目录>`。缓存位于 `.cache/firmware/`。清单中的可选项允许预检缺失，实际构建阶段仍可能需要。共用源码驱动构建脚本仍读取 Novatek 文件，Socrates 触控使用 Goodix。ABL DTB 直接读取 UEFI 目录。
3. 准备本机 iOS 策略输入 `scripts/policies/ios-27.0.1-24A446/`、系统镜像、Data 种子和 Wi-Fi、蓝牙固件。VPU 暂缺 Socrates 固件和校验值，未启用 sheng 的视频固件打包步骤。私有文件、构建输出、测试镜像及日志均留在 Git 之外。
4. 通过 [scripts/package.sh](scripts/package.sh) 调用主仓库的 release 流程。设备差异写在 `board.toml`，保持入口脚本与主仓库模板一致。完整打包后再核对音频、USB 和显示。

## 本次核对的版本

| 来源 | 检出基准或锁定提交 |
| --- | --- |
| 设备整理前 HEAD | `a91d8aafe845f0c153df8efb9189a2ad6e716cf0` |
| UniXNU（含本地修改和 iOS profile） | `f6d2ecbb5efb16acddbdfba6dba3b93abda0a144` |
| SM8550 common（feeds.toml 和 unixnu.lock） | `507be685956d29a7e0f256f44547b732618c5375` |
| Socrates UEFI（含本地板级修改） | `20ac23d5e0937106c2129303dfc931b3390ae660` |
| UEFI Binaries | `a1501e0c2e642d6ac0d8f52c85af2a67b75a7799` |
| NativeIOA2Audio | `b96ef3d69b65cd8a63dbb682481dc4711539c235` |
| NativeMetal（含本地修改） | `7b8620cbd28a257d87d67d1ce3298dd4ad7f8911` |
| GopFramebuffer（含本地修改） | `53f49cd506aa8e07adcfda22a620a2c70671e5b6` |
| DarwinBoot（含本地修改） | `28bf7aead2e1aa5db8433c58db5d3c9bad8bc71d` |

参考 [设备仓库规范](https://unixnu.com/zh/porting/device-repository)、[设备打包脚本](https://unixnu.com/zh/porting/packaging)、[迁移指南](https://unixnu.com/zh/porting/migration)和[移植记录](https://unixnu.com/zh/porting/records)。
