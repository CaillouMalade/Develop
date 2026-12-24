# SPDX-License-Identifier: GPL-3.0-or-later
"""Reconstruct the four distributed ONNX Runtime files from pinned evidence."""

import hashlib
import io
import json
from pathlib import Path
import sys
import zipfile


def reconstruct(pack, destination):
    record = json.loads(Path(__file__).with_name("windows-x64.json").read_bytes())["components"]["onnxruntime"]
    with pack.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != record["sha256"]:
            raise ValueError("wrong ONNX Runtime source pack")
        with zipfile.ZipFile(stream) as archive:
            package = archive.read("source/" + record["nuget"])
    if hashlib.sha512(package).hexdigest() != record["nugetSha512"]:
        raise ValueError("wrong Microsoft NuGet package")
    paths = {"bin/" + name: "runtimes/win-x64/native/" + name
             for name in ("onnxruntime.dll", "onnxruntime_providers_shared.dll")}
    paths.update({"Notices/ONNXRuntime/" + name: name for name in ("LICENSE", "ThirdPartyNotices.txt")})
    if paths.keys() != record["files"].keys():
        raise ValueError("unexpected ONNX Runtime file set")
    with zipfile.ZipFile(io.BytesIO(package)) as archive:
        files = {name: archive.read(source) for name, source in paths.items()}
    for name, data in files.items():
        if hashlib.sha256(data).hexdigest() != record["files"][name]:
            raise ValueError(f"wrong ONNX Runtime file {name}")
    destination.mkdir()
    for name, data in files.items():
        target = destination / name
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("xb") as stream:
            stream.write(data)


if __name__ == "__main__":
    reconstruct(*map(Path, sys.argv[1:]))
