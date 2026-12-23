# E16G 音频移植源码

保留 E16G 的扬声器、WCD938x 麦克风及并行 DMA 回包处理，以及启动时的 VirtualAudio 配置。E16F 实机验证了扬声器，E16G 实机确认扬声器和麦克风可用。正式接入前保持这套源码和测试在一起。

`build.py` 是原试验构建阶段的配方。它依赖已配置的 UniXNU 构建树、XNU 编译配方和设备归档，并通过 `TREE` 和 `DEVELOPER_DIR` 接收本地路径。测试源码用于包格式对照、DMA 回包处理和播放回归。标准仓库中仍需接入打包入口，并把配方对 XNU 的源码改动整理为可重放补丁。

参考文件来自 WoA-socrates，许可证见 [ref/LICENSE](ref/LICENSE)。录音参考固定于 [c1216e8c](https://github.com/Huajidows/WoA-socrates/tree/c1216e8cff8b4f78c22af1edaad7efb0efee3231)，播放对照来自 [9fc17c87](https://github.com/Huajidows/WoA-socrates/tree/9fc17c8776a884a604aeec1cdcdbe30083df8741)。
