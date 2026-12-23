#!/usr/bin/env python3
"""Stage the board's ABL device tree under the UniXNU build tree."""
import hashlib
import os
from pathlib import Path
import tomllib


def main():
    device = Path(os.environ["UNIXNU_DEVICE"])
    uefi = Path(os.environ["UNIXNU_UEFI"])
    board = tomllib.loads((device / "board.toml").read_text())
    relative = "Resources/DTBs/socrates.dtb"
    for name in (board["firmware"]["dsc"], "Resources/Configs/socrates.toml", relative):
        if not (uefi / name).is_file():
            raise SystemExit(f"Missing Socrates UEFI input: {uefi / name}")
    data = (uefi / relative).read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    pins = (device / "proprietary-files.txt").read_text().splitlines()
    if f"-{relative}|{digest}" not in pins:
        raise SystemExit(f"Unexpected Socrates boot DTB SHA-256: {digest}")
    target = Path(board["bootimg"]["dtb"])
    if target != Path("build/socrates/socrates.dtb"):
        raise SystemExit(f"Unexpected boot DTB path: {target}")
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)
    print(f"{target} SHA-256 {digest}")


if __name__ == "__main__":
    main()
