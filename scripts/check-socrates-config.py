#!/usr/bin/env python3
"""Offline checks for the Socrates device repository. No firmware build or flash."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib

device = Path(__file__).resolve().parents[1]
core = Path(os.environ.get("UNIXNU_ROOT", device.parent / "UniXNU")).resolve()
soc = Path(os.environ.get("UNIXNU_SM8550", device.parent / "UniXNU-sm8550-common")).resolve()
python = sys.executable
profile = "ios-27.0.1-24A446"


def require(ok, reason):
    if not ok:
        raise SystemExit(reason)


def check(work):
    entry = device / "scripts/package.sh"
    template = core / "examples/device/scripts/package.sh"
    require(template.is_file(), "Set UNIXNU_ROOT to a UniXNU checkout with the packaging template")
    require(entry.read_bytes() == template.read_bytes(), "package.sh differs from the UniXNU template")
    require((core / "profiles/os" / profile / "profile.toml").is_file(), f"Missing OS profile {profile}")
    require((soc / "dts/sm8550.dtsi").is_file(), "Set UNIXNU_SM8550 to the shared SoC checkout")
    lock = tomllib.loads((device / "unixnu.lock").read_text())["source"]["sm8550"]["commit"]
    feeds = tomllib.loads((device / "feeds.toml").read_text())["source"]
    pin = subprocess.check_output(["git", "-C", soc, "rev-parse", "HEAD"], text=True).strip()
    require(pin == lock and any(f["name"] == "sm8550" and f["kind"] == "soc"
                                and f["commit"] == pin for f in feeds), "SM8550 revision mismatch")
    sys.path.insert(0, str(core / "scripts"))
    from unixnu.devicetree import generate, read_fdt
    from unixnu.payload import check_args

    env = dict(os.environ, UNIXNU_DEVICE=str(device), UNIXNU_ROOT=str(core))
    opts = ["--out", str(work), "--local-module", f"soc:sm8550={soc}"]
    subprocess.run([python, core / "scripts/porting-record.py", "check", "--device", device], check=True)
    status = subprocess.check_output([python, core / "unixnu", "status", "-D", device, "--json", *opts], env=env)
    board = json.loads(status)["board"]
    require(board["board"]["name"] == "socrates" and board["board"]["os_profile"] == profile
            and board["arch"]["page_size"] == 16384, "Unexpected device, profile or CPU page size")
    require(board["device_tree"]["source"] == "device:dts/socrates.dts", "Unexpected device tree")
    args = check_args(board["payload"]["kernel_args"])
    require([arg for arg in args.split() if arg.startswith("usb=")] == ["usb=1"],
            "Socrates requires a single usb=1 boot argument")
    require((device / "package/QcomDwc3.cpp").is_file(), "Missing Socrates USB source")
    dtb = work / "hardware.dtb"
    subprocess.run(["dtc", "-I", "dts", "-O", "dtb", "-i", soc / "dts", "-o", dtb,
                    device / "dts/socrates.dts"], check=True)
    nodes = [n for n in read_fdt(dtb.read_bytes()).walk() if n.enabled()]
    require(sum(n.strings("device_type") == ["cpu"] for n in nodes) == 8, "Expected 8 enabled CPUs")
    reserved = {n.name.split("@")[0] for n in nodes if n.parent and n.parent.name == "reserved-memory"
                and "no-map" in n.properties}
    require({"modem", "modem-dtb", "ipa-firmware", "ipa-gsi", "modem-dsm", "framebuffer"} <= reserved,
            "Missing a Socrates reserved-memory node")
    adt = generate(dtb, board, unique_chip_id="00000001")
    for token in (b"xiaomi,socrates", b"wlan", b"bluetooth", b"closed-loop"):
        require(token + b"\0" in adt, f"Missing ADT entry: {token!r}")
    print(f"ADT {len(adt)} bytes, kernel arguments {len(args)} bytes", flush=True)
    if env.get("UNIXNU_UEFI"):
        env["UNIXNU_UEFI"] = str(Path(env["UNIXNU_UEFI"]).resolve())
        subprocess.run([python, device / "scripts/stage-socrates-dtb.py"], env=env, cwd=work, check=True)
    else:
        print("UNIXNU_UEFI unset, skipping ABL DTB verification", flush=True)
    subprocess.run([entry, "--no-deps", "--skip-extract", "--check", *opts], env=env, check=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="socrates-check-") as tmp:
        check(Path(tmp))
