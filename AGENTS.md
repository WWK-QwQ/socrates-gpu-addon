# Socrates device repository

This repository owns the Redmi K60 Pro board configuration and board-specific integration. Use UniXNU for shared tooling and UniXNU-sm8550-common for shared SoC support.

Read the [device repository guide](https://unixnu.com/porting/device-repository), [component catalog](https://unixnu.com/reference/components), and [migration guide](https://unixnu.com/porting/migration) before integration changes. Target iOS 27.0.1 (24A446) on arm64e with 16 KiB pages and record the active device and dependency pins. Keep machine-specific configuration, firmware inputs, test logs and images local. Record validation only for the source and hardware actually tested.

The components and scripts inherited from sheng may still refer to upstream filenames and symbols. Review their implementation and callers before changing names. The E16G porting sources and their reference provenance are in development/e16g.
