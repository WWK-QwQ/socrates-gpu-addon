"""Read pinned device firmware and restore the signed split ELF layout offline."""
import hashlib
import os
from pathlib import Path
import struct


def images(directory):
    device_root = Path(os.environ.get("UNIXNU_DEVICE", "")) if os.environ.get("UNIXNU_DEVICE") else None
    manifest = (device_root / "proprietary-files.txt") if device_root and (device_root / "proprietary-files.txt").is_file() else (Path(__file__).resolve().parents[1] / "proprietary-files.txt")
    pins = dict(line.lstrip("-").split("|") for line in manifest.read_text().splitlines()
                if line.lstrip("-").startswith("vendor/firmware/"))

    def read(name):
        data = (directory / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != pins["vendor/firmware/" + name]:
            raise ValueError(f"Device firmware hash mismatch: {name}")
        return data

    segments = [read(f"a740_zap.b0{i}") for i in range(3)]
    hdr, load, signature = segments
    if read("a740_zap.mdt") != hdr + signature or read("a740_zap.elf")[4096:] != load:
        raise ValueError("Inconsistent ZAP segments")
    if hdr[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<I", hdr, 28)[0] != 52:
        raise ValueError("Invalid ELF32 header")
    if struct.unpack_from("<HH", hdr, 42) != (32, 3):
        raise ValueError("Invalid program header table")
    image = bytearray()
    for i, part in enumerate(segments):
        kind, offset, _, _, size = struct.unpack_from("<5I", hdr, 52 + i * 32)
        if (kind, offset, size) != (int(i == 1), i * 4096, len(part)) or offset < len(image):
            raise ValueError("Inconsistent ZAP layout")
        image.extend(bytes(offset - len(image)))
        image.extend(part)
    return {"gmu_gen70200.bin": read("gmu_gen70200.bin"),
            "a740_sqe.fw": read("a740_sqe.fw"), "a740_zap.mbn": bytes(image)}
