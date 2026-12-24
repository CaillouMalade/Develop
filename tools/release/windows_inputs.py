# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate UCRT64 input versions and materialize pinned Windows build tools."""

import hashlib
import json
from pathlib import Path
import re
import shutil
import sys
import zipfile

from develop import sha


def check_lock(lock, packages):
    tag = lock["evidenceTag"]
    if not re.fullmatch(r"develop-evidence-[0-9]{8}", tag):
        raise ValueError("unexpected evidence tag")
    base = f"https://github.com/CaillouMalade/Develop/releases/download/{tag}/"
    versions = {}
    for line in packages.read_text().splitlines():
        package, version, digest, signature = line.split()
        if package in versions or not all(re.fullmatch("[a-f0-9]{64}", h) for h in (digest, signature)):
            raise ValueError(f"invalid UCRT64 lock entry {package}")
        versions[package] = (package + "-" + version, digest)
    pinned = dict(versions.values())
    if len(pinned) != 136:
        raise ValueError("incomplete UCRT64 package set")
    urls = set()
    for name, record in lock["components"].items():
        filename = "windows-x64-" + name.replace("+", "plus") + "-" + record["sha256"] + ".zip"
        if record["url"] != base + filename or filename in urls:
            raise ValueError(f"unexpected evidence URL for {name}")
        urls.add(filename)
        if "package" in record:
            for package, digest in zip(record["package"], record["binaryPackageSha256"], strict=True):
                if pinned.get(package) != digest:
                    raise ValueError(f"UCRT64 version or digest mismatch for {package}")


def materialize(root, work, records):
    for name in ("inno-setup", "onnxruntime"):
        record = records[name]
        pack = root / (name + ".zip")
        if sha(pack) != record["sha256"]:
            raise ValueError(f"changed input pack for {name}")
        with zipfile.ZipFile(pack) as bundle:
            if name == "inno-setup":
                target = work / "compiler"
                target.mkdir()
                expected = record["compilerFiles"]
                if expected["ISCC.exe"] != record["compilerSha256"]:
                    raise ValueError("compiler pin mismatch")
                inputs = {"source/compiler/" + n: (n, h) for n, h in expected.items()}
                if {n for n in bundle.namelist() if n.startswith("source/compiler/")} != set(inputs):
                    raise ValueError("unexpected compiler files")
                algorithm = "sha256"
            else:
                target = work / "build/_deps"
                target.mkdir(parents=True)
                package = record["nuget"]
                inputs = {"source/" + package: (package, record["nugetSha512"])}
                algorithm = "sha512"
            for member, (filename, digest) in inputs.items():
                if not re.fullmatch("[a-zA-Z0-9_.-]+", filename) or filename in (".", ".."):
                    raise ValueError("unexpected input filename")
                path = target / filename
                with bundle.open(member) as src, path.open("xb") as dst:
                    shutil.copyfileobj(src, dst)
                with path.open("rb") as src:
                    if hashlib.file_digest(src, algorithm).hexdigest() != digest:
                        raise ValueError(f"changed build input {filename}")


if __name__ == "__main__":
    if sys.argv[1:] == ["--preflight"]:
        lock = json.loads(Path(__file__).with_name("windows-x64.json").read_bytes())
        check_lock(lock, Path(__file__).with_name("ucrt64.lock"))
        if lock.get("approved") is not True or not lock["components"] or any(
                record["compatible"] is not True or not record["review"].strip()
                for record in lock["components"].values()):
            raise SystemExit("Windows release inputs require independent review")
        sys.exit(0)
    work = Path(sys.argv[1])
    root = work / "evidence"
    lock = json.loads((root / "lock.json").read_bytes())
    check_lock(lock, Path(__file__).with_name("ucrt64.lock"))
    materialize(root, work, lock["components"])
