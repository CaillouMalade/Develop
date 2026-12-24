# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify a downloaded Develop release with an independently obtained public key."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile


def verify(folder, version, key):
    if not re.fullmatch(r"(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}", version):
        raise ValueError("expected X.Y.Z")
    if not re.fullmatch("[0-9a-f]{64}", key) or not int(key, 16):
        raise ValueError("invalid public key")
    with tempfile.TemporaryDirectory() as directory:
        public = Path(directory) / "public.der"
        public.write_bytes(bytes.fromhex("302a300506032b6570032100" + key))
        for name in ("latest.json", "SHA256SUMS"):
            signature = folder / (name + ".sig")
            if signature.stat().st_size != 64:
                raise ValueError("invalid signature length")
            subprocess.run(["openssl", "pkeyutl", "-verify", "-pubin", "-keyform", "DER",
                            "-inkey", public, "-rawin", "-in", folder / name,
                            "-sigfile", signature], check=True)

    prefix = f"Develop-{version}-"
    expected = {prefix + "windows-x64-setup.exe"}
    assets = []
    for platform, ext in (("macos-arm64", "dmg"), ("windows-x64", "zip")):
        base = prefix + platform
        name = base + "." + ext
        expected.update((name, base + "-source.tar.gz", base + "-inventory.json"))
        assets.append((platform, name))
    hashes = {}
    for line in (folder / "SHA256SUMS").read_text("ascii").splitlines():
        digest, name = line.split("  ", 1)
        if name not in expected or name in hashes or not re.fullmatch("[a-f0-9]{64}", digest):
            raise ValueError("unexpected checksum entry")
        hashes[name] = digest
    if hashes.keys() != expected:
        raise ValueError("incomplete checksums")
    for name, digest in hashes.items():
        path = folder / name
        if path.is_symlink() or not path.is_file() or not 0 < path.stat().st_size < 2**31:
            raise ValueError(name)
        with path.open("rb") as stream:
            if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
                raise ValueError(name)
    obj = dict(schema=1, version=version, assets={
        platform: dict(name=name, size=(folder / name).stat().st_size, sha256=hashes[name])
        for platform, name in assets})
    if (folder / "latest.json").read_bytes() != (json.dumps(obj, separators=(",", ":")) + "\n").encode():
        raise ValueError("manifest does not match signed downloads")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("version")
    parser.add_argument("public_key")
    args = parser.parse_args()
    verify(args.directory, args.version, args.public_key)
    print("Verified both signatures and all seven release assets")
