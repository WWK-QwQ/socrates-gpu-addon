#!/usr/bin/env python3
"""Build with a patched copy of the pinned Socrates ShengUfs component."""

import argparse
import errno
import hashlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import tomllib

BASE_REVISION = "d9cdb02ce0f9a601224612cbbc791dc71c101801"
BUILDERS = {
    "storage": "build-sheng-source-storage.py",
    "source-drivers": "build-sheng-source-drivers.py",
}


def prepare(tree, device):
    upstream = device / "drivers/ShengUfs"
    if not (upstream / "NativeUfs.cpp").is_file():
        raise SystemExit("Initialize the device's drivers/ShengUfs submodule first.")
    revision = subprocess.check_output(
        ["git", "-C", upstream, "rev-parse", "HEAD"], text=True
    ).strip()
    if revision != BASE_REVISION:
        raise SystemExit(f"ShengUfs is at {revision}, but the Socrates patch requires {BASE_REVISION}.")
    selected = tree / "drivers/ShengUfs"
    if selected.exists() and selected.resolve() != upstream.resolve():
        raise SystemExit(f"The resolved ShengUfs source differs from the pinned device submodule: {selected}")

    patch = (device / "patches/ShengUfs/socrates.patch").read_bytes()
    digest = hashlib.sha256(patch).hexdigest()
    cache = tree / "build/socrates-ufs"
    cache.mkdir(parents=True, exist_ok=True)
    device_id = hashlib.sha256(os.fsencode(device)).hexdigest()[:12]
    staged = cache / f"{revision[:12]}-{digest}-{device_id}"
    if not staged.is_dir():
        with tempfile.TemporaryDirectory(prefix="stage-", dir=cache) as work:
            overlay = Path(work) / "device"
            source = overlay / "drivers/ShengUfs"
            source.mkdir(parents=True)
            # Export the pinned Git objects so local edits to the checkout cannot leak into the build.
            archive = subprocess.check_output(["git", "-C", upstream, "archive", revision])
            with tarfile.open(fileobj=io.BytesIO(archive)) as files:
                files.extractall(source, filter="data")
            # Apply from the exported tree, even when the build directory is inside a Git checkout.
            git_env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(source.parent))
            subprocess.run(
                ["git", "apply", "--whitespace=nowarn", "-"], input=patch, cwd=source, env=git_env, check=True
            )
            for name in ("ShengHidInput", "ShengNovatekTouch"):
                (overlay / "drivers" / name).symlink_to(device / "drivers" / name, target_is_directory=True)
            for name in ("package", ".cache"):
                (overlay / name).symlink_to(device / name, target_is_directory=True)
            try:
                overlay.rename(staged)
            except OSError as error:
                # Another invocation published the same revision and patch.
                if error.errno not in (errno.EEXIST, errno.ENOTEMPTY) or not staged.is_dir():
                    raise
    print(f"Socrates ShengUfs {revision}, patch SHA-256 {digest}: {staged}", flush=True)
    return staged


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("step", choices=("stage", *BUILDERS))
    parser.add_argument("--tree", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--device", type=Path, default=os.environ.get("UNIXNU_DEVICE"))
    args = parser.parse_args()
    if args.device is None:
        parser.error("Set UNIXNU_DEVICE or pass --device.")
    tree, device = args.tree.resolve(), args.device.resolve()
    staged = prepare(tree, device)
    if args.step == "stage":
        return
    command = [sys.executable, tree / "scripts" / BUILDERS[args.step], "--tree", tree, "--device", staged]
    if args.step == "source-drivers":
        profile = os.environ.get("UNIXNU_OS_PROFILE")
        if not profile:
            with (device / "board.toml").open("rb") as source:
                board = tomllib.load(source)
            core = Path(os.environ.get("UNIXNU_ROOT") or device / board["package"]["unixnu"])
            profile = core / "profiles/os" / board["board"]["os_profile"] / "profile.toml"
        command += ["--profile", Path(profile).resolve()]
    subprocess.run(command, check=True)


if __name__ == "__main__":
    main()
