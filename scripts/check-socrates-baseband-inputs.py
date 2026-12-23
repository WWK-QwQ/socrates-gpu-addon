#!/usr/bin/env python3
"""Check pinned X70 source and Socrates memory inputs without opening a device."""
import argparse
import re
from pathlib import Path
import subprocess
import sys

DEVICE = Path(__file__).resolve().parents[1]
REVISION = "d9af5fa67daa0610aaed5bac454368c83d170ce0"
OWNER = "owner/XiguaMpssBoot.cpp"


def mpss_ranges():
    source = (DEVICE / "dts/socrates-mpss-reserved.dtsi").read_text()
    for name, base, size in re.findall(
        r"([a-z0-9_-]+)@[a-f0-9]+\s*\{\s*reg\s*=\s*<0\s+(0x[0-9a-f]+)\s+0\s+(0x[0-9a-f]+)>;\s*no-map;",
        source,
    ):
        start = int(base, 16)
        yield name, start, start + int(size, 16)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path, help="Local QcomSdx70Baseband checkout")
    parser.add_argument("--headers", type=Path, action="append", default=[],
                        help="Additional board or core source directory supplying quoted headers")
    args = parser.parse_args()
    driver = args.driver.resolve()
    revision = subprocess.check_output(["git", "-C", driver, "rev-parse", "HEAD"], text=True).strip()
    if revision != REVISION:
        sys.exit(f"Unexpected X70 revision {revision}. Expected {REVISION}")
    ranges = sorted(mpss_ranges(), key=lambda entry: entry[1])
    if len(ranges) != 5 or any(a[2] > b[1] for a, b in zip(ranges, ranges[1:])):
        sys.exit("Expected five nonoverlapping modem carveouts")
    pool = (DEVICE / "package/GpuMemoryPool.cpp").read_text().split("kStockReserved[] = {", 1)[1].split("};", 1)[0]
    excluded = [(int(lo, 16), int(hi, 16)) for lo, hi in re.findall(
        r"\{0x([a-f0-9]+)ull, 0x([a-f0-9]+)ull\}", pool)]
    for name, start, end in ranges:
        if not any(lo <= start < end <= hi for lo, hi in excluded):
            sys.exit(f"GPU pool can overlap {name}")
        print(f"{name:16s} {start:08x}–{end:08x} excluded from GPU pool")
    available = {p.name for root in [driver, DEVICE / "package", *args.headers]
                 for p in root.rglob("*") if p.is_file()}
    owner = (driver / OWNER).read_text()
    direct = set(re.findall(r'^\s*#include\s+"([^"]+)"', owner, re.MULTILINE))
    missing = sorted(direct - available)
    if missing:
        print("MPSS owner direct headers missing:")
        for filename in missing:
            print(f"  {filename}")
        return 1
    print("MPSS owner direct headers present. Kernel build and device checks are separate.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
